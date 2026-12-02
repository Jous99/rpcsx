#pragma once

#include "orbis/error.hpp"
#include "orbis/thread/RegisterId.hpp"
#include "rpcsx/host/Context.hpp"
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <immintrin.h>
#include <type_traits>

#ifdef _WIN32
// pid_t is used outside the orbis namespace too, like the POSIX headers
// declare it. Windows has no pid_t of its own.
using pid_t = std::int32_t;
#endif

namespace orbis {
using int8_t = std::int8_t;
using int16_t = std::int16_t;
using int32_t = std::int32_t;
using int64_t = std::int64_t;

using uint8_t = std::uint8_t;
using uint16_t = std::uint16_t;
using uint32_t = std::uint32_t;
using uint64_t = std::uint64_t;

using size_t = uint64_t;
using ssize_t = int64_t;
using off_t = int64_t;

using sshort = int16_t;
using ushort = uint16_t;

using uint = uint32_t;
using sint = int32_t;

using slong = int64_t;
using ulong = uint64_t;

using uintptr_t = uint64_t;
using intptr_t = int64_t;

#ifdef _WIN32
// POSIX types that appear in syscall signatures. Linux provides them through
// its headers; on Windows they get the sizes they have on Linux x86-64. They
// live in the orbis namespace so they cannot clash with Windows' own fd_set.
using mode_t = uint32_t;
using id_t = uint32_t;
using pid_t = ::pid_t;
using dev_t = uint64_t;
using clockid_t = int32_t;
using __socklen_t = uint32_t;
struct sigset_t {
  uint64_t bits[16];
};
struct fd_set {
  uint64_t bits[16];
};
#endif

template <typename T> using ptr = T *;
template <typename T> using cptr = T *const;

using caddr_t = ptr<char>;

static constexpr auto kMinAddress = 0x400000;
static constexpr auto kMaxAddress = 0x100'0000'0000;

[[nodiscard]] inline ErrorCode
ureadRaw(void *kernelAddress, ptr<const void> userAddress, size_t size) {
  if (size != 0) {
    auto addr = reinterpret_cast<std::uintptr_t>(userAddress);
    if (addr < kMinAddress || addr + size >= kMaxAddress || addr + size < addr)
      return ErrorCode::FAULT;
    std::memcpy(kernelAddress, userAddress, size);
  }
  return {};
}

[[nodiscard]] inline ErrorCode
uwriteRaw(ptr<void> userAddress, const void *kernelAddress, size_t size) {
  if (size != 0) {
    auto addr = reinterpret_cast<std::uintptr_t>(userAddress);
    if (addr < kMinAddress || addr + size > kMaxAddress || addr + size < addr)
      return ErrorCode::FAULT;
    std::memcpy(userAddress, kernelAddress, size);
  }
  return {};
}

[[nodiscard]] inline ErrorCode ureadString(char *kernelAddress, size_t size,
                                           ptr<const char> userAddress) {
  auto addr = reinterpret_cast<std::uintptr_t>(userAddress);
  if (addr < kMinAddress || addr + size > kMaxAddress || addr + size < addr)
    return ErrorCode::FAULT;
  std::strncpy(kernelAddress, userAddress, size);
  if (kernelAddress[size - 1] != '\0') {
    kernelAddress[size - 1] = '\0';
    return ErrorCode::NAMETOOLONG;
  }

  return {};
}

template <typename T>
[[nodiscard]] ErrorCode uread(T &result, ptr<const T> pointer) {
  return ureadRaw(&result, pointer, sizeof(T));
}

template <typename T> [[nodiscard]] ErrorCode uwrite(ptr<T> pointer, T data) {
  return uwriteRaw(pointer, &data, sizeof(T));
}

template <typename T, typename U>
  requires(std::is_arithmetic_v<T> && std::is_arithmetic_v<U> &&
           sizeof(T) > sizeof(U) && !std::is_same_v<std::remove_cv_t<T>, bool>)
[[nodiscard]] ErrorCode uwrite(ptr<T> pointer, U data) {
  T converted = data;
  return uwriteRaw(pointer, &converted, sizeof(T));
}

template <typename T>
[[nodiscard]] ErrorCode uread(T *result, ptr<const T> pointer,
                              std::size_t count) {
  return ureadRaw(result, pointer, sizeof(T) * count);
}

template <typename T>
[[nodiscard]] ErrorCode uwrite(ptr<T> pointer, const T *data,
                               std::size_t count) {
  return uwriteRaw(pointer, data, sizeof(T) * count);
}

inline uint64_t readRegister(void *context, RegisterId id) {
  return rpcsx::host::readRegister(context, id);
}

inline void writeRegister(void *context, RegisterId id, uint64_t value) {
  rpcsx::host::writeRegister(context, id, value);
}

} // namespace orbis
