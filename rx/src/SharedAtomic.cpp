#include "SharedAtomic.hpp"
using namespace rx;

#ifdef __linux__
#include <linux/futex.h>
#include <sys/syscall.h>
#include <unistd.h>

std::errc shared_atomic32::wait_impl(std::uint32_t oldValue,
                                     std::chrono::microseconds usec_timeout) {
  auto usec_timeout_count = usec_timeout.count();

  struct timespec timeout{};
  bool useTimeout = usec_timeout != std::chrono::microseconds::max();
  if (useTimeout) {
    timeout.tv_nsec = (usec_timeout_count % 1000'000) * 1000;
    timeout.tv_sec = (usec_timeout_count / 1000'000);
  }

  bool unblock = (!useTimeout || usec_timeout.count() > 1000) &&
                 g_scopedUnblock != nullptr;

  if (unblock) {
    if (!g_scopedUnblock(true)) {
      return std::errc::interrupted;
    }
  }

  int result = syscall(SYS_futex, this, FUTEX_WAIT, oldValue,
                       useTimeout ? &timeout : nullptr);

  auto errorCode = result < 0 ? static_cast<std::errc>(errno) : std::errc{};

  if (unblock) {
    if (!g_scopedUnblock(false)) {
      if (result < 0) {
        return std::errc::interrupted;
      }

      return {};
    }
  }

  if (result < 0) {
    if (errorCode == std::errc::interrupted) {
      return std::errc::resource_unavailable_try_again;
    }

    return errorCode;
  }

  return {};
}

int shared_atomic32::notify_n(int count) const {
  return syscall(SYS_futex, this, FUTEX_WAKE, count);
}
#elif defined(__APPLE__)
#include <limits>

#define UL_COMPARE_AND_WAIT 1
#define UL_UNFAIR_LOCK 2
#define UL_COMPARE_AND_WAIT_SHARED 3
#define UL_UNFAIR_LOCK64_SHARED 4
#define UL_COMPARE_AND_WAIT64 5
#define UL_COMPARE_AND_WAIT64_SHARED 6

#define ULF_WAKE_ALL 0x00000100
#define ULF_WAKE_THREAD 0x00000200
#define ULF_WAKE_ALLOW_NON_OWNER 0x00000400

#define ULF_WAIT_WORKQ_DATA_CONTENTION 0x00010000
#define ULF_WAIT_CANCEL_POINT 0x00020000
#define ULF_WAIT_ADAPTIVE_SPIN 0x00040000

#define ULF_NO_ERRNO 0x01000000

#define UL_OPCODE_MASK 0x000000FF
#define UL_FLAGS_MASK 0xFFFFFF00
#define ULF_GENERIC_MASK 0xFFFF0000

extern int __ulock_wait(uint32_t operation, void *addr, uint64_t value,
                        uint32_t timeout);
extern int __ulock_wake(uint32_t operation, void *addr, uint64_t wake_value);

std::errc shared_atomic32::wait_impl(std::uint32_t oldValue,
                                     std::chrono::microseconds usec_timeout) {
  bool useTimeout = usec_timeout != std::chrono::microseconds::max();
  bool unblock = (!useTimeout || usec_timeout.count() > 1000) &&
                 g_scopedUnblock != nullptr;

  if (unblock) {
    if (!g_scopedUnblock(true)) {
      return std::errc::interrupted;
    }
  }

  int result = __ulock_wait(UL_COMPARE_AND_WAIT_SHARED, (void *)this, oldValue,
                            usec_timeout.count());

  if (unblock) {
    if (!g_scopedUnblock(false)) {
      if (result < 0) {
        return std::errc::interrupted;
      }

      return {};
    }
  }

  if (result < 0) {
    return static_cast<std::errc>(errno);
  }

  return {};
}

int shared_atomic32::notify_n(int count) const {
  int result = 0;
  uint32_t operation = UL_COMPARE_AND_WAIT_SHARED | ULF_NO_ERRNO;
  if (count == 1) {
    result = __ulock_wake(operation, (void *)this, 0);
  } else if (count == std::numeric_limits<int>::max()) {
    result = __ulock_wake(ULF_WAKE_ALL | operation, (void *)this, 0);
  } else {
    for (int i = 0; i < count; ++i) {
      auto ret = __ulock_wake(operation, (void *)this, 0);
      if (ret != 0) {
        if (result == 0) {
          result = ret;
        }

        break;
      }

      result++;
    }
  }

  return result;
}
#elif defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <algorithm>
#include <chrono>
#include <limits>
#include <windows.h>

#pragma comment(lib, "Synchronization.lib")

// WaitOnAddress only wakes threads of the same process. Guest processes share
// kernel objects across host processes, so waits on that memory wake up every
// kCrossProcessPollMs to look at the value again, and report a spurious wake
// (callers loop on those, like on FUTEX_WAIT).
// TODO(windows-port): a real cross-process wait queue.
static constexpr DWORD kCrossProcessPollMs = 2;
static std::atomic<std::uintptr_t> gCrossProcessBegin = 0;
static std::atomic<std::uintptr_t> gCrossProcessEnd = 0;

void rx::setCrossProcessRange(std::uintptr_t begin, std::uintptr_t end) {
  gCrossProcessBegin = begin;
  gCrossProcessEnd = end;
}

static bool isCrossProcess(const void *address) {
  auto value = reinterpret_cast<std::uintptr_t>(address);
  return value >= gCrossProcessBegin.load(std::memory_order::relaxed) &&
         value < gCrossProcessEnd.load(std::memory_order::relaxed);
}

static BOOL waitOnAddress(void *address, std::uint32_t *oldValue,
                          DWORD timeoutMs) {
  auto slot = rx::g_waitAddressSlot;
  if (slot != nullptr) {
    slot->store(address);
  }
  BOOL result = WaitOnAddress(address, oldValue, sizeof(std::uint32_t),
                              timeoutMs);
  DWORD error = GetLastError();
  if (slot != nullptr) {
    slot->store(nullptr);
  }
  SetLastError(error);
  return result;
}

std::errc shared_atomic32::wait_impl(std::uint32_t oldValue,
                                     std::chrono::microseconds usec_timeout) {
  bool useTimeout = usec_timeout != std::chrono::microseconds::max();

  bool unblock = (!useTimeout || usec_timeout.count() > 1000) &&
                 g_scopedUnblock != nullptr;

  if (unblock) {
    if (!g_scopedUnblock(true)) {
      return std::errc::interrupted;
    }
  }

  DWORD timeoutMs = INFINITE;
  if (useTimeout) {
    auto ms = std::chrono::ceil<std::chrono::milliseconds>(usec_timeout).count();
    timeoutMs = static_cast<DWORD>(
        std::min<long long>(ms, static_cast<long long>(INFINITE - 1)));
  }

  BOOL result;
  DWORD error;
  if (isCrossProcess(this) && timeoutMs > kCrossProcessPollMs) {
    // Poll until the value changes or the caller's own timeout passes. Each
    // poll must not look like a spurious wake: callers retry those with the
    // same timeout, so a timed wait here would never time out.
    auto deadline = std::chrono::steady_clock::now() +
                    std::chrono::milliseconds(timeoutMs);
    for (int poll = 1;; ++poll) {
      // Now and then block and unblock again: that delivers the interrupts
      // queued for this thread meanwhile (guest suspends, signals).
      if (unblock && poll % 16 == 0) {
        if (!g_scopedUnblock(false) || !g_scopedUnblock(true)) {
          return std::errc::interrupted;
        }
      }

      result = waitOnAddress(this, &oldValue, kCrossProcessPollMs);
      error = result ? ERROR_SUCCESS : GetLastError();
      if (result || error != ERROR_TIMEOUT) {
        break;
      }
      if (load(std::memory_order::relaxed) != oldValue) {
        result = TRUE;
        error = ERROR_SUCCESS;
        break;
      }
      if (timeoutMs != INFINITE &&
          std::chrono::steady_clock::now() >= deadline) {
        break;
      }
    }
  } else {
    result = waitOnAddress(this, &oldValue, timeoutMs);
    error = result ? ERROR_SUCCESS : GetLastError();
  }

  if (unblock) {
    if (!g_scopedUnblock(false)) {
      if (!result) {
        return std::errc::interrupted;
      }

      return {};
    }
  }

  if (!result) {
    return error == ERROR_TIMEOUT ? std::errc::timed_out
                                  : std::errc::resource_unavailable_try_again;
  }

  // WaitOnAddress may return spuriously, like FUTEX_WAIT.
  if (load(std::memory_order::relaxed) == oldValue) {
    return std::errc::resource_unavailable_try_again;
  }

  return {};
}

int shared_atomic32::notify_n(int count) const {
  auto address = const_cast<shared_atomic32 *>(this);

  if (count == std::numeric_limits<int>::max()) {
    WakeByAddressAll(address);
    return count;
  }

  for (int i = 0; i < count; ++i) {
    WakeByAddressSingle(address);
  }

  return count;
}
#else
#error Unimplemented atomic for this platform
#endif

#ifndef _WIN32
// Futexes on shared mappings already wake waiters of every process.
void rx::setCrossProcessRange(std::uintptr_t, std::uintptr_t) {}
#endif
