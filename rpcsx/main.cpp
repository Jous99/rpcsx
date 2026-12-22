#include "audio/AudioDevice.hpp"
#include <cstdio>
#include <cstdlib>
#include <string_view>
#include "backtrace.hpp"
#include "gpu/DeviceCtl.hpp"
#include "io-device.hpp"
#include "io-devices.hpp"
#include "iodev/mbus.hpp"
#include "iodev/mbus_av.hpp"
#include "ipmi.hpp"
#include "linker.hpp"
#include "ops.hpp"
#include "spawn.hpp"
#include "orbis/ucontext.hpp"
#include "orbis/utils/Logs.hpp"
#include "rx/Config.hpp"
#include "rx/mem.hpp"
#include "rx/print.hpp"
#include "rx/watchdog.hpp"
#include "thread.hpp"
#include "vfs.hpp"
#include "vm.hpp"
#include "xbyak/xbyak.h"
#include <chrono>
#include <cstdlib>
#include <map>
#include <mutex>
#include <thread>
#include <optional>
#include <rx/Rc.hpp>
#include <rx/Version.hpp>
#include <rx/align.hpp>
#include <rx/hexdump.hpp>

#include "elf.hpp"
#include "rpcsx/host/Context.hpp"
#include "rpcsx/host/File.hpp"
#include "rpcsx/host/Thread.hpp"

#include <orbis/KernelAllocator.hpp>
#include <orbis/KernelContext.hpp>
#include <orbis/sys/syscall.hpp>
#include <orbis/KernelObject.hpp>
#include <orbis/module.hpp>
#include <orbis/module/Module.hpp>
#include <orbis/sys/sysentry.hpp>
#include <orbis/sys/sysproto.hpp>
#include <orbis/thread/Process.hpp>
#include <orbis/thread/ProcessOps.hpp>
#include <orbis/thread/Thread.hpp>


#include <atomic>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <filesystem>

#ifdef _WIN32
#include <windows.h>
#include <timeapi.h>
#endif

#include "fault.hpp"

struct StackWriter {
  std::uint64_t address;

  template <typename T> std::uint64_t push(T value) {
    address -= sizeof(value);
    address &= ~(alignof(T) - 1);
    *reinterpret_cast<T *>(address) = value;
    return address;
  }

  void align(std::uint64_t alignment) { address &= ~(alignment - 1); }

  std::uint64_t pushString(const char *value) {
    auto len = std::strlen(value);
    address -= len + 1;
    std::memcpy(reinterpret_cast<void *>(address), value, len + 1);
    return address;
  }

  std::uint64_t alloc(std::uint64_t size, std::uint64_t alignment) {
    address -= size;
    address &= ~(alignment - 1);
    return address;
  }
};

// Host directory given with --fw (the console's root), or empty.
static std::string gFwHostPath;
static bool g_traceSyscalls = false;
static const char *getSyscallName(orbis::Thread *thread, int sysno) {
  auto sysvec = thread->tproc->sysent;

  if (sysno >= sysvec->size) {
    return nullptr;
  }

  return orbis::getSysentName(sysvec->table[sysno].call);
}
// Keeps one syscall trace line together when several guest threads trace.
static void lockStderr() {
#ifdef _WIN32
  _lock_file(stderr);
#else
  flockfile(stderr);
#endif
}

static void unlockStderr() {
#ifdef _WIN32
  _unlock_file(stderr);
#else
  funlockfile(stderr);
#endif
}

// RPCSX_DUMP_THREADS=<seconds>: every <seconds>, list the guest threads of
// this process that have been inside one syscall for longer than that, with
// their guest backtraces. Finds what a stuck process waits for.
namespace {
struct PendingSyscall {
  orbis::Thread *thread;
  int id;
  std::uint64_t args[4];
  std::chrono::steady_clock::time_point since;
};

std::mutex g_pendingSyscallsMtx;
std::map<orbis::lwpid_t, PendingSyscall> g_pendingSyscalls;
// Every guest thread of this process seen making a syscall, until it exits.
std::map<orbis::lwpid_t, orbis::Thread *> g_knownThreads;

int threadDumpInterval() {
  static int interval = [] {
    auto value = std::getenv("RPCSX_DUMP_THREADS");
    return value != nullptr ? std::atoi(value) : 0;
  }();
  return interval;
}

void runThreadDumper(int interval) {
  while (true) {
    std::this_thread::sleep_for(std::chrono::seconds(interval));
    auto now = std::chrono::steady_clock::now();
    std::lock_guard lock(g_pendingSyscallsMtx);
    lockStderr();
    std::fprintf(stderr, "==== blocked guest threads ====\n");
    for (auto &[tid, pending] : g_pendingSyscalls) {
      auto seconds = std::chrono::duration_cast<std::chrono::seconds>(
                         now - pending.since)
                         .count();
      auto name = getSyscallName(pending.thread, pending.id);
      if (seconds < interval) {
        std::fprintf(stderr, "[%u] %s: in %s\n", static_cast<unsigned>(tid),
                     pending.thread->name.c_str(),
                     name != nullptr ? name : "?");
        continue;
      }
      std::fprintf(stderr, "[%u] %s: %s(%#llx, %#llx, %#llx, %#llx) for %llds\n",
                   static_cast<unsigned>(tid), pending.thread->name.c_str(),
                   name != nullptr ? name : "?",
                   static_cast<unsigned long long>(pending.args[0]),
                   static_cast<unsigned long long>(pending.args[1]),
                   static_cast<unsigned long long>(pending.args[2]),
                   static_cast<unsigned long long>(pending.args[3]),
                   static_cast<long long>(seconds));
      pending.thread->tproc->ops->where(pending.thread);

      // Frame pointers are often missing in guest code: list the stack words
      // that point into loaded modules, the likely return addresses.
      if (pending.thread->context != nullptr) {
        auto rsp = rpcsx::host::readRegister(pending.thread->context,
                                             orbis::RegisterId::rsp);
        auto end = reinterpret_cast<std::uint64_t>(
            pending.thread->stackEnd);
        auto start = reinterpret_cast<std::uint64_t>(
            pending.thread->stackStart);
        if (rsp >= start && rsp < end) {
          int found = 0;
          for (auto p = rsp & ~7ull; p + 8 <= end && p < rsp + 0x4000 &&
                                     found < 40;
               p += 8) {
            auto value = *reinterpret_cast<const std::uint64_t *>(p);
            char text[512];
            if (rx::printAddressLocation(text, sizeof(text), pending.thread,
                                         value) != 0) {
              std::fprintf(stderr, "    stack+%#llx: %s\n",
                           static_cast<unsigned long long>(p - rsp), text);
              ++found;
            }
          }
        }
      }
    }
#ifdef _WIN32
    // Threads running guest code: sample where they are. Each is suspended
    // only long enough to read its registers, so no suspended thread holds a
    // lock the printing needs.
    for (auto &[tid, thread] : g_knownThreads) {
      if (g_pendingSyscalls.contains(tid) || thread->nativeHandle == nullptr) {
        continue;
      }
      auto handle = static_cast<HANDLE>(thread->nativeHandle);
      rpcsx::host::NativeContext context;
      context.cpu.ContextFlags = CONTEXT_FULL;
      if (SuspendThread(handle) == static_cast<DWORD>(-1)) {
        continue;
      }
      bool ok = GetThreadContext(handle, &context.cpu);
      ResumeThread(handle);
      if (!ok) {
        continue;
      }
      std::fprintf(stderr, "[%u] %s: running, rip=%#llx\n",
                   static_cast<unsigned>(tid), thread->name.c_str(),
                   static_cast<unsigned long long>(context.cpu.Rip));
      rx::printStackTrace(&context, thread, 2);
    }
#endif
    std::fprintf(stderr, "===============================\n");
    unlockStderr();
  }
}

void trackSyscallEnter(orbis::Thread *thread, int id, uint64_t *args,
                       int argsCount) {
  static std::once_flag started;
  std::call_once(started, [] {
    std::thread(runThreadDumper, threadDumpInterval()).detach();
  });

  PendingSyscall pending{thread, id, {}, std::chrono::steady_clock::now()};
  for (int i = 0; i < argsCount && i < 4; ++i) {
    pending.args[i] = args[i];
  }
  std::lock_guard lock(g_pendingSyscallsMtx);
  if (id == orbis::kSYS_thr_exit) {
    g_knownThreads.erase(thread->tid);
    return;
  }
  g_knownThreads[thread->tid] = thread;
  g_pendingSyscalls[thread->tid] = pending;
}

void trackSyscallExit(orbis::Thread *thread) {
  std::lock_guard lock(g_pendingSyscallsMtx);
  g_pendingSyscalls.erase(thread->tid);
}
} // namespace

// RPCSX_TRACE_PID=<guest pid>: trace every syscall of that guest process,
// even after execve (which turns --trace off).
static bool isTracedProcess(orbis::Thread *thread) {
  static int pid = [] {
    auto value = std::getenv("RPCSX_TRACE_PID");
    return value != nullptr ? std::atoi(value) : 0;
  }();
  return pid != 0 && thread->tproc != nullptr && thread->tproc->pid == pid;
}

static void onSysEnter(orbis::Thread *thread, int id, uint64_t *args,
                       int argsCount) {
  if (threadDumpInterval() > 0 && args != nullptr) {
    trackSyscallEnter(thread, id, args, argsCount);
  }

  if (!g_traceSyscalls && !isTracedProcess(thread)) {
    return;
  }
  lockStderr();
  std::fprintf(stderr, "   [%u] ", thread->tid);

  if (auto name = getSyscallName(thread, id)) {
    std::fprintf(stderr, "%s(", name);
  } else {
    std::fprintf(stderr, "sys_%u(", id);
  }

  for (int i = 0; i < argsCount; ++i) {
    if (i != 0) {
      std::fprintf(stderr, ", ");
    }

    std::fprintf(stderr, "%#lx", args[i]);
  }

  std::fprintf(stderr, ")\n");
  unlockStderr();
}

static void onSysExit(orbis::Thread *thread, int id, uint64_t *args,
                      int argsCount, orbis::SysResult result) {
  if (threadDumpInterval() > 0) {
    trackSyscallExit(thread);
  }

  if (!g_traceSyscalls && !isTracedProcess(thread) &&
      (!result.isError() ||
       // Failed syscalls are normal (a stat of a missing file) and printing
       // them with a stack trace cost whole cores while the UI ran.
       orbis::logs_level.load(std::memory_order::relaxed) <
           orbis::LogLevel::Notice)) {
    return;
  }

  lockStderr();
  std::fprintf(stderr, "%c: [%u] ", result.isError() ? 'E' : 'S', thread->tid);

  if (auto name = getSyscallName(thread, id)) {
    std::fprintf(stderr, "%s(", name);
  } else {
    std::fprintf(stderr, "sys_%u(", id);
  }

  for (int i = 0; i < argsCount; ++i) {
    if (i != 0) {
      std::fprintf(stderr, ", ");
    }

    std::fprintf(stderr, "%#lx", args[i]);
  }

  std::fprintf(stderr, ") -> Status %d, Value %lx:%lx\n", result.value(),
               thread->retval[0], thread->retval[1]);

  if (result.isError()) {
    thread->where();
  }
  unlockStderr();
}

static void guestInitDev() {
  auto dmem1 = createDmemCharacterDevice(1);
  orbis::g_context->dmemDevice = dmem1;

  auto dce = createDceCharacterDevice();
  orbis::g_context->dceDevice = dce;

  auto ttyFd = rpcsx::host::openFile("tty.txt",
                                     rpcsx::host::kOpenWriteOnly |
                                         rpcsx::host::kOpenCreate |
                                         rpcsx::host::kOpenTruncate,
                                     0666);
  auto consoleDev = createConsoleCharacterDevice(0 /* stdin */, ttyFd);
  auto mbus = static_cast<MBusDevice *>(createMBusCharacterDevice());
  auto mbusAv = static_cast<MBusAVDevice *>(createMBusAVCharacterDevice());

  // FIXME: make it configurable
  auto defaultAudioDevice = createHostAudioDevice();
  auto nullAudioDevice = orbis::knew<AudioDevice>();

  auto hdmiAudioDevice = defaultAudioDevice;
  auto analogAudioDevice = nullAudioDevice;
  auto spdifAudioDevice = nullAudioDevice;

  vfs::addDevice("dmem0", createDmemCharacterDevice(0));
  vfs::addDevice("npdrm", createNpdrmCharacterDevice());
  vfs::addDevice("icc_configuration", createIccConfigurationCharacterDevice());
  vfs::addDevice("console", consoleDev);
  vfs::addDevice("camera", createCameraCharacterDevice());
  vfs::addDevice("dmem1", dmem1);
  vfs::addDevice("dmem2", createDmemCharacterDevice(2));
  vfs::addDevice("stdout", consoleDev);
  vfs::addDevice("stderr", consoleDev);
  vfs::addDevice("deci_stdin", consoleDev);
  vfs::addDevice("deci_stdout", consoleDev);
  vfs::addDevice("deci_stderr", consoleDev);
  vfs::addDevice("deci_tty1", consoleDev);
  vfs::addDevice("deci_tty2", consoleDev);
  vfs::addDevice("deci_tty3", consoleDev);
  vfs::addDevice("deci_tty4", consoleDev);
  vfs::addDevice("deci_tty5", consoleDev);
  vfs::addDevice("deci_tty6", consoleDev);
  vfs::addDevice("deci_tty7", consoleDev);
  vfs::addDevice("stdin", consoleDev);
  vfs::addDevice("zero", createZeroCharacterDevice());
  vfs::addDevice("null", createNullCharacterDevice());
  vfs::addDevice("dipsw", createDipswCharacterDevice());
  vfs::addDevice("dce", dce);
  vfs::addDevice("hmd_cmd", createHmdCmdCharacterDevice());
  vfs::addDevice("hmd_snsr", createHmdSnsrCharacterDevice());
  vfs::addDevice("hmd_3da", createHmd3daCharacterDevice());
  vfs::addDevice("hmd_dist", createHmdMmapCharacterDevice());
  vfs::addDevice("hid", createHidCharacterDevice());
  vfs::addDevice("gc", createGcCharacterDevice());
  vfs::addDevice("rng", createRngCharacterDevice());
  vfs::addDevice("sbl_srv", createSblSrvCharacterDevice());
  vfs::addDevice("ajm", createAjmCharacterDevice());
  vfs::addDevice("urandom", createUrandomCharacterDevice());
  vfs::addDevice("mbus", mbus);
  vfs::addDevice("metadbg", createMetaDbgCharacterDevice());
  vfs::addDevice("bt", createBtCharacterDevice());
  vfs::addDevice("xpt0", createXptCharacterDevice());
  vfs::addDevice("cd0", createCdCharacterDevice());
  vfs::addDevice("da0", createHddCharacterDevice(250ull * 1024 * 1024 * 1024));
  vfs::addDevice("da0x0.crypt", createHddCharacterDevice(0x20000000));
  vfs::addDevice("da0x1.crypt", createHddCharacterDevice(0x40000000));
  vfs::addDevice("da0x2", createHddCharacterDevice(0x1000000));
  vfs::addDevice("da0x2.crypt", createHddCharacterDevice(0x1000000));
  vfs::addDevice("da0x3.crypt", createHddCharacterDevice(0x8000000));
  vfs::addDevice("da0x4.crypt", createHddCharacterDevice(0x40000000));
  vfs::addDevice("da0x4b.crypt", createHddCharacterDevice(0x40000000));
  vfs::addDevice("da0x5.crypt", createHddCharacterDevice(0x40000000));
  vfs::addDevice("da0x5b.crypt", createHddCharacterDevice(0x40000000));
  // vfs::addDevice("da0x6x0", createHddCharacterDevice()); // boot log
  vfs::addDevice("da0x6", createHddCharacterDevice(0x200000000));
  vfs::addDevice("da0x6x2.crypt", createHddCharacterDevice(0x200000000));
  vfs::addDevice("da0x8", createHddCharacterDevice(0x40000000));
  vfs::addDevice("da0x8.crypt", createHddCharacterDevice(0x40000000));
  vfs::addDevice("da0x9.crypt", createHddCharacterDevice(0x200000000));
  vfs::addDevice("da0x12.crypt", createHddCharacterDevice(0x180000000));
  vfs::addDevice("da0x13.crypt", createHddCharacterDevice(0));
  vfs::addDevice("da0x14.crypt", createHddCharacterDevice(0x40000000));
  vfs::addDevice("da0x15", createHddCharacterDevice(0));
  vfs::addDevice("da0x15.crypt", createHddCharacterDevice(0x400000000));
  vfs::addDevice("notification0", createNotificationCharacterDevice(0));
  vfs::addDevice("notification1", createNotificationCharacterDevice(1));
  vfs::addDevice("notification2", createNotificationCharacterDevice(2));
  vfs::addDevice("notification3", createNotificationCharacterDevice(3));
  vfs::addDevice("notification4", createNotificationCharacterDevice(4));
  vfs::addDevice("notification5", createNotificationCharacterDevice(5));
  vfs::addDevice("aout0", createAoutCharacterDevice(0, hdmiAudioDevice));
  vfs::addDevice("aout1", createAoutCharacterDevice(1, analogAudioDevice));
  vfs::addDevice("aout2", createAoutCharacterDevice(2, spdifAudioDevice));
  vfs::addDevice("av_control", createAVControlCharacterDevice());
  vfs::addDevice("hdmi", createHDMICharacterDevice());
  vfs::addDevice("mbus_av", mbusAv);
  vfs::addDevice("scanin", createScaninCharacterDevice());
  vfs::addDevice("s3da", createS3DACharacterDevice());
  vfs::addDevice("gbase", createGbaseCharacterDevice());
  vfs::addDevice("devstat", createDevStatCharacterDevice());
  vfs::addDevice("devact", createDevActCharacterDevice());
  vfs::addDevice("devctl", createDevCtlCharacterDevice());
  vfs::addDevice("uvd", createUVDCharacterDevice());
  vfs::addDevice("vce", createVCECharacterDevice());
  vfs::addDevice("evlg1", createEvlgCharacterDevice(ttyFd));
  vfs::addDevice("srtc", createSrtcCharacterDevice());
  vfs::addDevice("sshot", createScreenShotCharacterDevice());
  vfs::addDevice("lvdctl", createLvdCtlCharacterDevice());
  vfs::addDevice("lvd0", createHddCharacterDevice(0x100000000));
  vfs::addDevice("icc_power", createIccPowerCharacterDevice());
  vfs::addDevice("icc_fan", createIccFanCharacterDevice());
  vfs::addDevice("cayman/reg", createCaymanRegCharacterDevice());
  vfs::addDevice("hctrl", createHidCharacterDevice());

  if (orbis::g_context->fwType == orbis::FwType::Ps5) {
    vfs::addDevice("iccnvs4", createIccPowerCharacterDevice());
    vfs::addDevice("ajmi", createAjmCharacterDevice());
    vfs::addDevice("ssd0", createHddCharacterDevice(0x100000000));
    vfs::addDevice("nsid1.ctl", createNsidCtlCharacterDevice());
    vfs::addDevice("ssd0.swapx2", createHddCharacterDevice(0x100000000));
    vfs::addDevice("ssd0.bd_rvlist", createHddCharacterDevice(1048576));
    vfs::addDevice("ssd0.system", createHddCharacterDevice(671088640));
    vfs::addDevice("ssd0.system_ex", createHddCharacterDevice(1610612736));
    vfs::addDevice("ssd0.system_b", createHddCharacterDevice(671088640));
    vfs::addDevice("ssd0.system_ex_b", createHddCharacterDevice(1610612736));
    vfs::addDevice("ssd0.preinst", createHddCharacterDevice(155189248));
    vfs::addDevice("ssd0.app_temp0", createHddCharacterDevice(1073741824));
    // vfs::addDevice("ssd0.app_temp1", createHddCharacterDevice(1073741824));
    vfs::addDevice("ssd0.system_data", createHddCharacterDevice(8589934592));
    vfs::addDevice("ssd0.update", createHddCharacterDevice(4294967296));
    vfs::addDevice("ssd0.swap", createHddCharacterDevice(8589934592));
    vfs::addDevice("ssd0.app_swap", createHddCharacterDevice(15032385536));
    vfs::addDevice("ssd0.hibernation", createHddCharacterDevice(3623878656));
    vfs::addDevice("ssd0.user",
                   createHddCharacterDevice(-41630302208)); /// ?????
    vfs::addDevice("ssd0.user_bfs", createHddCharacterDevice(0x100000000));
    vfs::addDevice("bfs/ctl", createHddCharacterDevice(0x100000000));
    vfs::addDevice("md2", createHddCharacterDevice(0x100000000));
    vfs::addDevice("a53io", createA53IoCharacterDevice());

    vfs::addDevice("hmd2_cmd", createHmd2CmdCharacterDevice());
    vfs::addDevice("hmd2_imu", createHmd2ImuCharacterDevice());
    vfs::addDevice("hmd2_gaze", createHmd2GazeCharacterDevice());
    vfs::addDevice("hmd2_gen_data", createHmd2GenDataCharacterDevice());
  }

  // mbus->emitEvent({
  //     .system = 2,
  //     .eventId = 1,
  //     .deviceId = 0,
  // });

  // mbus->emitEvent({
  //     .system = 9,
  //     .eventId = 1,
  //     .deviceId = 100,
  // });

  mbusAv->emitEvent({
      .system = 9,
      .eventId = 1,
      .deviceId = 100,
  });

  // Announce a connected controller on /dev/mbus so SysCore registers it and
  // ShellCore/ShellUI open it (system 0 = pad; 14 would be Bluetooth HID).
  // Override with RPCSX_MBUS_PAD="system:subsystem[:deviceId]", or "off".
  {
    auto padEnv = std::getenv("RPCSX_MBUS_PAD");
    unsigned system = 0, subsystem = 0;
    unsigned long long deviceId = 0x1000;
    if (padEnv != nullptr) {
      std::sscanf(padEnv, "%u:%u:%llx", &system, &subsystem, &deviceId);
    }
    if (padEnv == nullptr || std::string_view(padEnv) != "off") {
    std::fprintf(stderr, "mbus: emitting connect system=%u subsystem=%u "
                         "deviceId=0x%llx\n",
                 system, subsystem, deviceId);
    mbus->emitEvent({
        .system = system,
        .eventId = 1,
        .deviceId = deviceId,
        .subsystem = subsystem,
    });
    }
  }

  auto shm = createShmDevice();
  orbis::g_context->shmDevice = shm;
  orbis::g_context->blockpoolDevice = createBlockPoolDevice();
}

static void guestInitFd(orbis::Thread *mainThread) {
  rx::Ref<orbis::File> stdinFile;
  rx::Ref<orbis::File> stdoutFile;
  rx::Ref<orbis::File> stderrFile;
  rx::procOpsTable.open(mainThread, "/dev/stdin", 0, 0, &stdinFile);
  rx::procOpsTable.open(mainThread, "/dev/stdout", 0, 0, &stdoutFile);
  rx::procOpsTable.open(mainThread, "/dev/stderr", 0, 0, &stderrFile);

  mainThread->tproc->fileDescriptors.insert(stdinFile);
  mainThread->tproc->fileDescriptors.insert(stdoutFile);
  mainThread->tproc->fileDescriptors.insert(stderrFile);
}

struct ExecEnv {
  std::uint64_t entryPoint;
  std::uint64_t interpBase;
};

int guestExec(orbis::Thread *mainThread, ExecEnv execEnv,
              rx::Ref<orbis::Module> executableModule,
              std::span<std::string> argv, std::span<std::string> envp) {
  const auto stackEndAddress = 0x7'ffff'c000ull;
  const auto stackSize = 0x40000 * 32;
  auto stackStartAddress = stackEndAddress - stackSize;
  mainThread->stackStart =
      vm::map(reinterpret_cast<void *>(stackStartAddress), stackSize,
              vm::kMapProtCpuWrite | vm::kMapProtCpuRead,
              vm::kMapFlagAnonymous | vm::kMapFlagFixed | vm::kMapFlagPrivate |
                  vm::kMapFlagStack);

  mainThread->stackEnd =
      reinterpret_cast<std::byte *>(mainThread->stackStart) + stackSize;

  std::vector<std::uint64_t> argvOffsets;
  std::vector<std::uint64_t> envpOffsets;

  StackWriter stack{reinterpret_cast<std::uint64_t>(mainThread->stackEnd)};

  for (auto &elem : argv) {
    argvOffsets.push_back(stack.pushString(elem.data()));
  }

  argvOffsets.push_back(0);

  for (auto &elem : envp) {
    envpOffsets.push_back(stack.pushString(elem.data()));
  }

  envpOffsets.push_back(0);

  if (executableModule->dynType == orbis::DynType::Ps4) {
    mainThread->tproc->type = orbis::ProcessType::Ps4;
    mainThread->tproc->sysent = &orbis::ps4_sysvec;
  } else if (executableModule->dynType == orbis::DynType::Ps5) {
    mainThread->tproc->type = orbis::ProcessType::Ps5;
    mainThread->tproc->sysent = &orbis::ps5_sysvec;
  } else {
    if (orbis::g_context->fwType == orbis::FwType::Ps4) {
      mainThread->tproc->sysent = &orbis::ps4_sysvec;
    } else {
      mainThread->tproc->sysent = &orbis::ps5_sysvec;
    }
  }

  // clang-format off
  std::uint64_t auxv[] = {
      AT_ENTRY, executableModule->entryPoint,
      AT_BASE, execEnv.interpBase,
      AT_PHDR, executableModule->phdrAddress,
      AT_PHENT, sizeof(Elf64_Phdr),
      AT_PHNUM, executableModule->phNum,
      AT_NULL, 0
  };
  // clang-format on

  std::size_t argSize =
      sizeof(std::uint64_t) + sizeof(std::uint64_t) * argvOffsets.size() +
      sizeof(std::uint64_t) * envpOffsets.size() + sizeof(auxv);

  auto sp = stack.alloc(argSize, 32);

  auto arg = reinterpret_cast<std::uint64_t *>(sp);
  *arg++ = argvOffsets.size() - 1;

  for (auto argvOffsets : argvOffsets) {
    *arg++ = argvOffsets;
  }

  for (auto envpOffset : envpOffsets) {
    *arg++ = envpOffset;
  }

  executableModule = {};

  memcpy(arg, auxv, sizeof(auxv));

  auto context = rpcsx::host::createContext();

  rpcsx::host::writeRegister(context, orbis::RegisterId::rdi, sp);
  rpcsx::host::writeRegister(context, orbis::RegisterId::rsp, sp);

  // FIXME: should be at guest user space
  rpcsx::host::writeRegister(
      context, orbis::RegisterId::rdx,
      reinterpret_cast<std::uint64_t>(+[] { std::printf("At exit\n"); }));
  rpcsx::host::writeRegister(context, orbis::RegisterId::rip,
                             execEnv.entryPoint);

  mainThread->context = context;
  rx::thread::invoke(mainThread);
  std::abort();
}

struct ProcessParam {
  orbis::size_t size;
  orbis::uint32_t magic;
  orbis::uint32_t version;
  orbis::uint32_t sdkVersion;
  orbis::uint32_t reserved;
  orbis::ptr<char> processName;
  orbis::ptr<char> userMainThreadName;
  orbis::ptr<orbis::uint> userMainThreadPriority;
  orbis::ptr<orbis::uint> userMainThreadStackSize;
  orbis::ptr<void> libcParam;
};

static void patchLibkernelExitCheck(orbis::Module *module) {
  // libkernel's thread exit aborts the whole process ("thread exits with
  // resources held!") when the thread still counts a held lock or critical
  // section. That happens when a suspend request (Mono's GC) races with the
  // thread's exit: libkernel defers the request until the thread's lock is
  // released, by which time the thread is already dead. Guest signals arrive
  // later in rpcsx than on hardware, so this killed ShellUI in about one boot
  // in three. The leaked counters belong to a thread that is going away, so
  // skip the check (RPCSX_KEEP_EXIT_CHECK=1 keeps it).
  if (std::getenv("RPCSX_KEEP_EXIT_CHECK") == nullptr) {
    // cmpl $0,0x2c(%rbx); jg panic; cmpl $0,0x30(%rbx); jle ok
    static constexpr std::uint8_t kExitCheck[] = {
        0x83, 0x7b, 0x2c, 0x00, 0x7f, 0x06, 0x83, 0x7b, 0x30, 0x00, 0x7e};
    auto begin = static_cast<std::uint8_t *>(module->base);
    auto end = begin + module->size;
    auto it = std::search(begin, end, std::begin(kExitCheck),
                          std::end(kExitCheck));
    if (it != end) {
      // Jump straight to the "ok" target of the jle (it + 10 + 2 + rel8).
      auto target = it + std::size(kExitCheck) + 1 + std::int8_t(it[11]);
      auto rel = target - (it + 2);
      rx::mem::protect((void *)rx::alignDown(std::uint64_t(it), 0x1000),
                       0x2000,
                       rx::mem::kProtRead | rx::mem::kProtWrite |
                           rx::mem::kProtExec);
      it[0] = 0xeb; // jmp rel8
      it[1] = std::uint8_t(rel);
      rx::mem::protect((void *)rx::alignDown(std::uint64_t(it), 0x1000),
                       0x2000, rx::mem::kProtRead | rx::mem::kProtExec);
      std::println("patching libkernel thread exit check at +{:#x}",
                   it - begin);
    }
  }

}

ExecEnv guestCreateExecEnv(orbis::Thread *mainThread,
                           const rx::Ref<orbis::Module> &executableModule,
                           bool isSystem) {
  std::uint64_t interpBase = 0;
  std::uint64_t entryPoint = executableModule->entryPoint;

  if (mainThread->tproc->processParam != nullptr &&
      mainThread->tproc->processParamSize >= sizeof(ProcessParam)) {
    auto processParam =
        reinterpret_cast<ProcessParam *>(mainThread->tproc->processParam);
    mainThread->tproc->sdkVersion = processParam->sdkVersion;
  }

  if (orbis::g_context->sdkVersion == 0 && mainThread->tproc->sdkVersion != 0) {
    orbis::g_context->sdkVersion = mainThread->tproc->sdkVersion;
  }
  if (mainThread->tproc->sdkVersion == 0) {
    mainThread->tproc->sdkVersion = orbis::g_context->sdkVersion;
  }

  if (executableModule->dynType == orbis::DynType::None) {
    return {.entryPoint = entryPoint, .interpBase = interpBase};
  }

  if (!executableModule->interp.empty() &&
      vfs::exists(executableModule->interp, mainThread)) {
    auto loader =
        rx::linker::loadModuleFile(executableModule->interp, mainThread);
    if (std::string_view(executableModule->interp).find("libkernel") !=
        std::string_view::npos) {
      patchLibkernelExitCheck(loader.get());
    }
    loader->id = mainThread->tproc->modulesMap.insert(loader);
    interpBase = reinterpret_cast<std::uint64_t>(loader->base);
    entryPoint = loader->entryPoint;

    return {.entryPoint = entryPoint, .interpBase = interpBase};
  }

  auto libSceLibcInternal = rx::linker::loadModuleFile(
      "/system/common/lib/libSceLibcInternal.sprx", mainThread);

  if (libSceLibcInternal == nullptr) {
    std::println(stderr, "libSceLibcInternal not found");
    std::abort();
  }

  libSceLibcInternal->id =
      mainThread->tproc->modulesMap.insert(libSceLibcInternal);

  auto libkernel = rx::linker::loadModuleFile(
      (isSystem ? "/system/common/lib/libkernel_sys.sprx"
                : "/system/common/lib/libkernel.sprx"),
      mainThread);

  if (libkernel == nullptr) {
    rx::println(stderr, "libkernel not found");
    std::abort();
  }

  if (orbis::g_context->fwType == orbis::FwType::Ps4) {
    for (auto sym : libkernel->symbols) {
      if (sym.id == 0xd2f4e7e480cc53d0) {
        auto address = (uint64_t)libkernel->base + sym.address;
        rx::mem::protect((void *)rx::alignDown(address, 0x1000),
                         rx::alignUp(sym.size + sym.address, 0x1000),
                         rx::mem::kProtWrite);
        std::println("patching sceKernelGetMainSocId");
        struct GetMainSocId : Xbyak::CodeGenerator {
          GetMainSocId(std::uint64_t address, std::uint64_t size)
              : Xbyak::CodeGenerator(size, (void *)address) {
            mov(eax, 0x710f00);
            ret();
          }
        } gen{address, sym.size};

        rx::mem::protect((void *)rx::alignDown(address, 0x1000),
                         rx::alignUp(sym.size + sym.address, 0x1000),
                         rx::mem::kProtRead | rx::mem::kProtExec);
        break;
      }
    }
  }

  patchLibkernelExitCheck(libkernel.get());

  if (orbis::g_context->fwSdkVersion == 0) {
    auto moduleParam = reinterpret_cast<std::byte *>(libkernel->moduleParam);
    auto fwSdkVersion = moduleParam         //
                        + sizeof(uint64_t)  // size
                        + sizeof(uint64_t); // magic
    orbis::g_context->fwSdkVersion = *(uint32_t *)fwSdkVersion;
    std::printf("fw sdk version: %x\n", orbis::g_context->fwSdkVersion);
  }

  if (orbis::g_context->fwType == orbis::FwType::Unknown) {
    if (libkernel->dynType == orbis::DynType::Ps4) {
      orbis::g_context->fwType = orbis::FwType::Ps4;
    } else {
      orbis::g_context->fwType = orbis::FwType::Ps5;
    }
  }

  libkernel->id = mainThread->tproc->modulesMap.insert(libkernel);
  interpBase = reinterpret_cast<std::uint64_t>(libkernel->base);
  entryPoint = libkernel->entryPoint;

  return {.entryPoint = entryPoint, .interpBase = interpBase};
}

int guestExec(orbis::Thread *mainThread,
              rx::Ref<orbis::Module> executableModule,
              std::span<std::string> argv, std::span<std::string> envp) {
  auto execEnv = guestCreateExecEnv(mainThread, executableModule, true);
  return guestExec(mainThread, execEnv, std::move(executableModule), argv,
                   envp);
}

#ifdef _WIN32
orbis::SysResult rpcsx::forkHostProcess(ForkInfo *info) {
  char address[32];
  std::snprintf(
      address, sizeof(address), "%llx",
      static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(info)));

  // Windows places some memory of a new process (heap, stack) at random
  // addresses before rpcsx runs; when that lands on the parent's guest memory
  // the child fails, and a new host process gets another layout.
  for (int attempt = 0;; ++attempt) {
    info->state.store(kForkPending);
    auto hostPid = rpcsx::host::spawnSelf({"--fork", address});
    if (hostPid < 0) {
      return orbis::ErrorCode::AGAIN;
    }

    info->process->hostPid = hostPid;

    // The kernel heap is shared with the new process, so it reports through
    // info->state.
    while (true) {
      auto state = info->state.load();
      if (state == kForkStarted) {
        return {};
      }
      if (state == kForkFailed) {
        int status = 0;
        rpcsx::host::waitProcess(hostPid, 0, status);
        if (attempt < 8) {
          std::fprintf(stderr, "rpcsx: fork: retrying in a new host process\n");
          break;
        }
        return orbis::ErrorCode::AGAIN;
      }

      int status = 0;
      if (rpcsx::host::waitProcess(hostPid, 1 /* WNOHANG */, status) ==
          hostPid) {
        std::fprintf(stderr, "rpcsx: fork: host process %lld exited (%d)\n",
                     static_cast<long long>(hostPid), status >> 8);
        return orbis::ErrorCode::AGAIN;
      }

      static_cast<void>(info->state.wait(state, std::chrono::milliseconds(50)));
    }
  }
}

// `rpcsx.exe --gpu`, started by rx::createGpuDevice(): the GPU process of
// the session, as the watchdog forks it on Linux (runGPU in watchdog.cpp).
static int runGpuProcess() {
  if (!orbis::attachAllocator()) {
    std::fprintf(stderr,
                 "rpcsx: failed to attach to the kernel heap (error %lu)\n",
                 GetLastError());
    return 1;
  }

  rpcsx::host::redirectStandardOutput("log-gpu.txt");
  rpcsx::host::setCurrentThreadName("rpcsx-gpu");

  amdgpu::DeviceCtl gpu;
  {
    std::lock_guard lock(orbis::g_context->gpuDeviceMtx);
    if (orbis::g_context->gpuDevice != nullptr) {
      return 0;
    }

    gpu = amdgpu::DeviceCtl::createDevice();
    orbis::g_context->gpuDevice = gpu.getOpaque();
  }

  std::printf("rpcsx: GPU process started\n");
  gpu.start();
  return 0;
}

int rpcsx::runForkedProcess(ForkInfo *info) {
  if (!orbis::attachAllocator()) {
    std::fprintf(stderr,
                 "rpcsx: failed to attach to the kernel heap (error %lu)\n",
                 GetLastError());
    return 1;
  }

  auto fail = [&](const char *message) {
    std::fprintf(stderr, "rpcsx: fork: %s\n", message);
    info->state.store(kForkFailed);
    info->state.notify_all();
    return 1;
  };

  auto process = info->process;
  process->hostPid = rpcsx::host::currentProcessId();

  HANDLE parent = OpenProcess(PROCESS_VM_READ | PROCESS_QUERY_INFORMATION |
                                  PROCESS_DUP_HANDLE,
                              FALSE, static_cast<DWORD>(info->parentHostPid));
  if (parent == nullptr) {
    return fail("cannot open the parent process");
  }

  // The host descriptors first, before this process opens any of its own.
  for (auto &fd : info->fds) {
    if (!rpcsx::host::adoptInheritedFd(parent, fd)) {
      std::fprintf(stderr, "rpcsx: fork: cannot inherit host descriptor %d\n",
                   fd.fd);
    }
  }

  rpcsx::host::redirectStandardOutput(
      ("log-" + std::to_string(process->pid) + ".txt").c_str());

  // The copied guest code reads the guest TLS from the parent's slot.
  if (!rx::thread::claimGuestTlsSlot(info->guestTlsSlot)) {
    return fail("the guest TLS slot of the parent is taken");
  }
  rx::thread::initialize();
  vfs::importMounts(info->mounts);
  vm::initialize(process->pid);

  // Copy the guest memory of the parent, which waits meanwhile.
  std::uint64_t copied = 0;
  for (auto &region : info->regions) {
    auto address = reinterpret_cast<void *>(region.address);
    if (vm::map(address, region.size, vm::kMapProtCpuReadWrite,
                vm::kMapFlagFixed | vm::kMapFlagPrivate |
                    vm::kMapFlagAnonymous) != address) {
      std::fprintf(stderr, "rpcsx: fork: cannot map %#llx-%#llx\n",
                   static_cast<unsigned long long>(region.address),
                   static_cast<unsigned long long>(region.address +
                                                   region.size));
      CloseHandle(parent);
      return fail("the guest memory layout of the parent is not available");
    }

    if (region.prot & vm::kMapProtCpuRead) {
      SIZE_T read = 0;
      if (!ReadProcessMemory(parent, address, address, region.size, &read) ||
          read != region.size) {
        std::fprintf(stderr, "rpcsx: fork: cannot read %#llx-%#llx: %lu\n",
                     static_cast<unsigned long long>(region.address),
                     static_cast<unsigned long long>(region.address +
                                                     region.size),
                     GetLastError());
      }
      copied += region.size;
    }

    vm::protect(address, region.size, region.prot);
  }
  CloseHandle(parent);

  // The copy has the parent's patched syscalls, but this process has to
  // recognize them.
  for (auto [id, module] : process->modulesMap) {
    for (std::uint32_t i = 0; i < module->segmentCount; ++i) {
      auto &segment = module->segments[i];
      if (segment.prot & PF_X) {
        rx::thread::registerPatchedGuestCode(segment.addr, segment.size);
      }
    }
  }

  auto thread = orbis::createThread(process, info->threadName);
  thread->fsBase = info->fsBase;
  thread->stackStart = info->stackStart;
  thread->stackEnd = info->stackEnd;
  thread->sigMask = info->sigMask;
  auto context = rpcsx::host::createContext();
  *context = info->context;
  thread->context = context;

  std::printf("rpcsx: forked guest process %d from host process %llu, "
              "%llu MiB of guest memory copied\n",
              static_cast<int>(process->pid),
              static_cast<unsigned long long>(info->parentHostPid),
              static_cast<unsigned long long>(copied >> 20));

  // The parent frees `info` once it sees this.
  info->state.store(kForkStarted);
  info->state.notify_all();

  std::thread([thread] {
    thread->hostTid = rpcsx::host::currentThreadId();
    thread->nativeHandle = rpcsx::host::currentThreadHandle();
    rx::thread::setupSignalStack();
    rx::thread::setupThisThread();
    rx::thread::resume(thread);
  }).join();
  std::abort();
}
#endif

static void usage(const char *argv0) {
  std::println("{} [<options>...] <virtual path to elf> [args...]", argv0);
  std::println("  options:");
  std::println("  --version, -v - print version");
  std::println("    -m, --mount <host path> <virtual path>");
  std::println("    -o, --override <original module name> <virtual path to "
               "overriden module>");
  std::println("    --fw <path to firmware root>");
  std::println(
      "    --gpu <index> - specify physical gpu index to use, default is 0");
  std::println("    --disable-cache - disable cache of gpu resources");
  // std::println("    --presenter <window>");
  std::println("    --trace");
}

static orbis::SysResult launchDaemon(orbis::Thread *thread, std::string path,
                                     std::vector<std::string> argv,
                                     std::vector<std::string> envv,
                                     orbis::AppInfoEx appInfo) {
  auto childPid = orbis::allocatePid();
  auto flag = orbis::knew<std::atomic<bool>>();
  *flag = false;

  auto hostPid = rpcsx::host::forkProcess();

  if (hostPid < 0) {
    orbis::kfree(flag, sizeof(*flag));
    return orbis::ErrorCode::NOSYS;
  }

  if (hostPid) {
    while (*flag == false) {
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    orbis::kfree(flag, sizeof(*flag));
    rx::attachProcess(hostPid);
    return {};
  }

  auto process = orbis::createProcess(thread->tproc, childPid);
  rpcsx::host::redirectStandardOutput(
      ("log-" + std::to_string(childPid) + ".txt").c_str());

  process->hostPid = rpcsx::host::currentProcessId();
  process->sysent = thread->tproc->sysent;
  process->onSysEnter = thread->tproc->onSysEnter;
  process->onSysExit = thread->tproc->onSysExit;
  process->ops = thread->tproc->ops;
  process->appInfo = appInfo;

  process->authInfo = {
      .unk0 = 0x380000000000000f,
      .caps =
          {
              ~0ull,
              ~0ull,
              ~0ull,
              ~0ull,
          },
      .attrs =
          {
              0x4000400040000000,
              0x4000000000000000,
              0x0080000000000002,
              0xF0000000FFFF4000,
          },
  };
  process->budgetId = 0;
  process->isInSandbox = false;

  vm::fork(childPid);
  vfs::fork();

  *flag = true;

  auto newThread = orbis::createThread(process, path);
  newThread->hostTid = rpcsx::host::currentThreadId();
  newThread->nativeHandle = rpcsx::host::currentThreadHandle();
  newThread->context = thread->context;
  newThread->fsBase = thread->fsBase;

  orbis::g_currentThread = newThread;
  thread = orbis::g_currentThread;

  setupSigHandlers();
  rx::thread::initialize();
  rx::thread::setupThisThread();

  guestInitFd(newThread);

  rx::Ref<orbis::File> socket;
  createSocket(&socket, "", 1, 1, 0);
  process->fileDescriptors.insert(socket);

  ORBIS_LOG_ERROR(__FUNCTION__, path);

  {
    rx::Ref<orbis::File> file;
    auto result = vfs::open(path, orbis::kOpenFlagReadOnly, 0, &file, thread);
    if (result.isError()) {
      return result;
    }
  }

  vm::reset();

  thread->tproc->nextTlsSlot = 1;
  auto executableModule = rx::linker::loadModuleFile(path, thread);

  executableModule->id = thread->tproc->modulesMap.insert(executableModule);
  thread->tproc->processParam = executableModule->processParam;
  thread->tproc->processParamSize = executableModule->processParamSize;

  g_traceSyscalls = false;

  thread->tproc->event.emit(orbis::kEvFiltProc, orbis::kNoteExec);

  thread->handle = std::thread([&] {
    thread->hostTid = rpcsx::host::currentThreadId();
    rx::thread::initialize();
    rx::thread::setupSignalStack();
    rx::thread::setupThisThread();
    guestExec(thread, executableModule, argv, envv);
  });

  thread->handle.join();
  std::abort();
}

// RPCSX_LOG_LEVEL=fatal|error|todo|success|warning|notice|trace selects the
// kernel log verbosity (default: notice). Lower levels make the system run
// noticeably smoother; "trace" also enables per-call backtraces.
static void applyLogLevelFromEnv() {
  auto value = std::getenv("RPCSX_LOG_LEVEL");
  if (value == nullptr) {
    return;
  }

  static constexpr std::pair<std::string_view, orbis::LogLevel> kLevels[] = {
      {"always", orbis::LogLevel::Always},
      {"fatal", orbis::LogLevel::Fatal},
      {"error", orbis::LogLevel::Error},
      {"todo", orbis::LogLevel::Todo},
      {"success", orbis::LogLevel::Success},
      {"warning", orbis::LogLevel::Warning},
      {"notice", orbis::LogLevel::Notice},
      {"trace", orbis::LogLevel::Trace},
  };

  for (auto &[name, level] : kLevels) {
    if (name == value) {
      orbis::logs_level.store(level, std::memory_order::relaxed);
      return;
    }
  }

  std::println(stderr, "RPCSX_LOG_LEVEL: unknown level '{}'", value);
}

int main(int argc, const char *argv[]) {
#ifdef _WIN32
  // The C runtime fully buffers stdout when it is not a console (line
  // buffering is not supported), so output would be lost on abort() and
  // interleave badly with stderr.
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  // Report crashes from the start; Linux installs its handlers later.
  setupSigHandlers();
  // Guest sleeps and waits of a few milliseconds (audio periods, frame
  // pacing) otherwise last a whole 15.6 ms scheduler tick. Every guest
  // process is its own host process, so each one asks.
  timeBeginPeriod(1);
#endif
  applyLogLevelFromEnv();
#ifdef _WIN32
  if (argc == 2 && argv[1] == std::string_view("--gpu")) {
    return runGpuProcess();
  }
  if (argc == 3 && argv[1] == std::string_view("--fork")) {
    return rpcsx::runForkedProcess(reinterpret_cast<rpcsx::ForkInfo *>(
        std::strtoull(argv[2], nullptr, 16)));
  }
#endif

  if (argc == 2) {
    if (std::strcmp(argv[1], "-h") == 0 ||
        std::strcmp(argv[1], "--help") == 0) {
      usage(argv[0]);
      return 1;
    }

    if (argv[1] == std::string_view("-v") ||
        argv[1] == std::string_view("--version")) {
      std::printf("v%s\n", rx::getVersion().toString().c_str());
      return 0;
    }
  }

  if (argc < 2) {
    usage(argv[0]);
    return 1;
  }

  bool enableAudioIpmi = false;
  bool asRoot = false;
  bool isSystem = false;
  bool isSafeMode = false;

  int argIndex = 1;
  orbis::initializeAllocator();

  while (argIndex < argc) {
    if (argv[argIndex] == std::string_view("--mount") ||
        argv[argIndex] == std::string_view("-m")) {
      if (argc <= argIndex + 2) {
        usage(argv[0]);
        return 1;
      }

      std::println("mounting '{}' to virtual '{}'", argv[argIndex + 1],
                   argv[argIndex + 2]);
      if (!std::filesystem::is_directory(argv[argIndex + 1])) {
        std::println(stderr, "Directory '{}' not exists", argv[argIndex + 1]);
        return 1;
      }

      vfs::mount(argv[argIndex + 2],
                 createHostIoDevice(argv[argIndex + 1], argv[argIndex + 2]));
      argIndex += 3;
      continue;
    }

    if (argv[argIndex] == std::string_view("--fw")) {
      if (argc <= argIndex + 1) {
        usage(argv[0]);
        return 1;
      }

      std::println("mounting firmware '{}'", argv[argIndex + 1]);

      {
        // /system_tmp is a tmpfs on the console, empty at every boot. Here it
        // is a host directory, so sockets left by a previous run made
        // daemons' bind() fail (SceVencProxy: EADDRINUSE -> exit -> system
        // shutdown). Start each boot with it empty.
        std::error_code ec;
        auto systemTmp =
            std::filesystem::path(argv[argIndex + 1]) / "system_tmp";
        if (std::filesystem::is_directory(systemTmp, ec)) {
          for (auto &entry :
               std::filesystem::directory_iterator(systemTmp, ec)) {
            std::filesystem::remove_all(entry.path(), ec);
          }
        }
      }

      vfs::mount("/", createHostIoDevice(argv[argIndex + 1], "/"));
      gFwHostPath = argv[argIndex + 1];

      argIndex += 2;
      continue;
    }

    if (argv[argIndex] == std::string_view("--trace")) {
      argIndex++;
      g_traceSyscalls = true;
      continue;
    }

    if (argv[argIndex] == std::string_view("--root")) {
      argIndex++;
      asRoot = true;
      continue;
    }

    if (argv[argIndex] == std::string_view("--system")) {
      argIndex++;
      isSystem = true;
      asRoot = true;
      continue;
    }

    if (argv[argIndex] == std::string_view("--safemode")) {
      argIndex++;
      isSafeMode = true;
      asRoot = true;
      continue;
    }

    if (argv[argIndex] == std::string_view("--override") ||
        argv[argIndex] == std::string_view("-o")) {
      if (argc <= argIndex + 2) {
        usage(argv[0]);
        return 1;
      }

      rx::linker::override(argv[argIndex + 1], argv[argIndex + 2]);

      argIndex += 3;
      continue;
    }

    if (argv[argIndex] == std::string_view("--enable-audio") ||
        argv[argIndex] == std::string_view("-a")) {
      argIndex++;
      enableAudioIpmi = true;
      continue;
    }

    if (argv[argIndex] == std::string_view("--disable-cache")) {
      argIndex++;
      rx::g_config.disableGpuCache = true;
      continue;
    }

    if (argv[argIndex] == std::string_view("--debug-gpu")) {
      argIndex++;
      rx::g_config.debugGpu = true;
      continue;
    }

    if (argv[argIndex] == std::string_view("--gpu")) {
      if (argc <= argIndex + 1) {
        usage(argv[0]);
        return 1;
      }

      rx::g_config.gpuIndex = std::atoi(argv[argIndex + 1]);

      argIndex += 2;
      continue;
    }

    if (argv[argIndex] == std::string_view("--validate")) {
      rx::g_config.validateGpu = true;
      argIndex++;
      continue;
    }

    break;
  }

  setupSigHandlers();
  orbis::constructAllGlobals();
  orbis::g_context->deviceEventEmitter = orbis::knew<orbis::EventEmitter>();

  rx::startWatchdog();
  rx::createGpuDevice();
  vfs::initialize();

  std::vector<std::string> guestArgv(argv + argIndex, argv + argc);
  if (guestArgv.empty()) {
    guestArgv.emplace_back("/mini-syscore.elf");
    isSystem = true;
    asRoot = true;
  }

  rx::thread::initialize();

  // vm::printHostStats();
  orbis::allocatePid();
  auto initProcess = orbis::createProcess(nullptr, asRoot ? 1 : 10);
  // pthread_setname_np(rpcsx::host::currentThreadHandle(), "10.MAINTHREAD");

  int status = 0;

  initProcess->onSysEnter = onSysEnter;
  initProcess->onSysExit = onSysExit;
  initProcess->ops = &rx::procOpsTable;
  initProcess->hostPid = rpcsx::host::currentProcessId();
  initProcess->appInfo = {{
      .unk4 = (isSystem ? orbis::slong(0x80000000'00000000) : 0),
  }};

  orbis::BudgetInfo bigAppBudgetInfo[]{
      {
          .resourceId = orbis::BudgetResource::Dmem,
          .flags = 0,
          .item =
              {
                  .total = 0x1'8000'0000,
              },
      },
      {
          .resourceId = orbis::BudgetResource::Vmem,
          .flags = 0,
          .item =
              {
                  .total = 2ull * 1024 * 1024 * 1024,
              },
      },
      {
          .resourceId = orbis::BudgetResource::Fmem,
          .flags = 0,
          .item =
              {
                  // vmem - reserved space for stack
                  .total = 2ull * 1024 * 1024 * 1024 - (64 * 1024 * 1024),
              },
      },
      {
          .resourceId = orbis::BudgetResource::CpuSet,
          .flags = 0,
          .item =
              {
                  .total = 7,
              },
      },
      {
          .resourceId = orbis::BudgetResource::File,
          .flags = 0,
          .item =
              {
                  .total = 4096,
              },
      },
      {
          .resourceId = orbis::BudgetResource::Socket,
          .flags = 0,
          .item =
              {
                  .total = 4096,
              },
      },
      {
          .resourceId = orbis::BudgetResource::Equeue,
          .flags = 0,
          .item =
              {
                  .total = 4096,
              },
      },
      {
          .resourceId = orbis::BudgetResource::Pipe,
          .flags = 0,
          .item =
              {
                  .total = 4096,
              },
      },
      {
          .resourceId = orbis::BudgetResource::Device,
          .flags = 0,
          .item =
              {
                  .total = 4096,
              },
      },
  };

  vm::initialize(initProcess->pid);

  auto bigAppBudget = orbis::g_context->createProcessTypeBudget(
      orbis::Budget::ProcessType::BigApp, "big app budget", bigAppBudgetInfo);

  // FIXME: define following budgets
  orbis::g_context->createProcessTypeBudget(
      orbis::Budget::ProcessType::MiniApp, "mini-app budget", bigAppBudgetInfo);
  orbis::g_context->createProcessTypeBudget(orbis::Budget::ProcessType::System,
                                            "system budget", bigAppBudgetInfo);
  orbis::g_context->createProcessTypeBudget(
      orbis::Budget::ProcessType::NonGameMiniApp, "non-game mini-app budget",
      bigAppBudgetInfo);

  if (isSystem) {
    orbis::g_context->safeMode = isSafeMode ? 1 : 0;
    initProcess->authInfo = {.unk0 = 0x380000000000000f,
                             .caps =
                                 {
                                     ~0ull,
                                     ~0ull,
                                     ~0ull,
                                     ~0ull,
                                 },
                             .attrs =
                                 {
                                     0x4000400040000000,
                                     0x4000000000000000,
                                     0x0080000000000002,
                                     0xF0000000FFFF4000,
                                 },
                             .ucred = {
                                 ~0ull,
                                 ~0ull,
                                 0x3800000000000022,
                                 ~0ull,
                                 (1ull << 0x3a),
                                 ~0ull,
                                 ~0ull,
                             }};
    initProcess->budgetProcessType = orbis::Budget::ProcessType::System;
    initProcess->isInSandbox = false;
  } else {
    initProcess->authInfo = {
        .unk0 = 0x3100000000000001,
        .caps =
            {
                0x2000038000000000,
                0x000000000000FF00,
                0x0000000000000000,
                0x0000000000000000,
            },
        .attrs =
            {
                0x4000400040000000,
                0x4000000000000000,
                0x0080000000000002,
                0xF0000000FFFF4000,
            },
    };

    initProcess->budgetProcessType = orbis::Budget::ProcessType::BigApp;
    initProcess->budgetId = orbis::g_context->budgets.insert(bigAppBudget);
    initProcess->isInSandbox = true;
  }

  auto mainThread = orbis::createThread(initProcess, "");
  mainThread->hostTid = rpcsx::host::currentThreadId();
  mainThread->nativeHandle = rpcsx::host::currentThreadHandle();
  orbis::g_currentThread = mainThread;

  if (!isSystem && !vfs::exists(guestArgv[0], mainThread) &&
      std::filesystem::exists(guestArgv[0])) {
    std::filesystem::path filePath(guestArgv[0]);
    if (std::filesystem::is_directory(filePath)) {
      filePath /= "eboot.bin";
    }

    vfs::mount("/app0",
               createHostIoDevice(filePath.parent_path().string().c_str(), "/app0"));
    guestArgv[0] = (std::filesystem::path("/app0") / filePath.filename())
                       .generic_string();
  }

  auto executableModule = rx::linker::loadModuleFile(guestArgv[0], mainThread);

  if (executableModule == nullptr) {
    std::println(stderr, "Failed to open '{}'", guestArgv[0]);
    std::abort();
  }

  executableModule->id = initProcess->modulesMap.insert(executableModule);
  initProcess->processParam = executableModule->processParam;
  initProcess->processParamSize = executableModule->processParamSize;

  if (!rx::thread::catchGuestSyscalls()) {
    perror("prctl failed\n");
    return 1;
  }

  if (executableModule->type != rx::linker::kElfTypeSceDynExec &&
      executableModule->type != rx::linker::kElfTypeSceExec &&
      executableModule->type != rx::linker::kElfTypeExec) {
    std::println(stderr, "Unexpected executable type");
    status = 1;
    return 1;
  }

  auto execEnv = guestCreateExecEnv(mainThread, executableModule, isSystem);

  if (isSystem && executableModule->dynType == orbis::DynType::None) {
    orbis::g_context->fwType = orbis::FwType::Ps5;
    executableModule->dynType = orbis::DynType::Ps5;
  }

  guestInitDev();
  guestInitFd(mainThread);

  // data transfer mode
  // 0 - normal
  // 1 - source
  // 2 - ?
  orbis::g_context->regMgrInt[0x2110000] = 0;

  // SCE_REGMGR_ENT_KEY_NET_COMMON_net_flag ("connect to the Internet"),
  // 1 on a real console. Left unset it read as 0, so ShellCore's SceNetCtl
  // treated networking as disabled, entered its error state (0x8041210d) at
  // boot, and the initial setup's network check never completed.
  orbis::g_context->regMgrInt[0x14190600] = 1;

  orbis::g_context->regMgrInt[0x20b0000] = 1; // prefer X
  orbis::g_context->regMgrInt[0x2020000] = 1; // region

  // orbis::g_context->regMgrInt[0x2130000] = 0x1601;
  orbis::g_context->regMgrInt[0x2130000] = 0;
  orbis::g_context->regMgrInt[0x73800200] = 1;
  orbis::g_context->regMgrInt[0x73800300] = 0;
  orbis::g_context->regMgrInt[0x73800400] = 0;
  orbis::g_context->regMgrInt[0x73800500] = 0; // enable log

  // User ID of each of the 16 user slots; -1 is a free slot, as in a new
  // console's /system_data/priv/home/user_list.dat. 0 made every slot hold
  // user 0: the initial setup could not create a user (CE-32911-0).
  orbis::g_context->regMgrInt[0x7800100] = 0xffffffff;
  orbis::g_context->regMgrInt[0x7810100] = 0xffffffff;
  orbis::g_context->regMgrInt[0x7820100] = 0xffffffff;
  orbis::g_context->regMgrInt[0x7830100] = 0xffffffff;
  orbis::g_context->regMgrInt[0x7840100] = 0xffffffff;
  orbis::g_context->regMgrInt[0x7850100] = 0xffffffff;
  orbis::g_context->regMgrInt[0x7860100] = 0xffffffff;
  orbis::g_context->regMgrInt[0x7870100] = 0xffffffff;
  orbis::g_context->regMgrInt[0x7880100] = 0xffffffff;
  orbis::g_context->regMgrInt[0x7890100] = 0xffffffff;
  orbis::g_context->regMgrInt[0x78a0100] = 0xffffffff;
  orbis::g_context->regMgrInt[0x78b0100] = 0xffffffff;
  orbis::g_context->regMgrInt[0x78c0100] = 0xffffffff;
  orbis::g_context->regMgrInt[0x78d0100] = 0xffffffff;
  orbis::g_context->regMgrInt[0x78e0100] = 0xffffffff;
  orbis::g_context->regMgrInt[0x78f0100] = 0xffffffff;

  orbis::g_context->regMgrInt[0x2040000] = 0; // do not require initial setup
  orbis::g_context->regMgrInt[0x2800600] = 0; // IDU version
  orbis::g_context->regMgrInt[0x2860100] = 0; // IDU mode
  orbis::g_context->regMgrInt[0x2860300] = 0; // Arcade mode
  orbis::g_context->regMgrInt[0x7010000] = 0; // auto login
  orbis::g_context->regMgrInt[0x9010000] = 0; // video out color effect
  // Pending user data action, -1 when there is none. SceShellCore acts on
  // any other value at boot: it requests a database rebuild, which needs safe
  // mode, so the app database never opens and ShellUI waits for it forever.
  orbis::g_context->regMgrInt[0x7410000] = 0xffffffff;

  // Values the system saved on earlier boots replace the defaults above.
  if (!gFwHostPath.empty()) {
    auto path = (std::filesystem::path(gFwHostPath) / "system_data" /
                 "settings" / "rpcsx-regmgr.bin")
                    .string();
    if (path.size() < sizeof(orbis::g_context->regMgrSavePath)) {
      std::error_code ec;
      std::filesystem::create_directories(
          std::filesystem::path(path).parent_path(), ec);
      std::strcpy(orbis::g_context->regMgrSavePath, path.c_str());
      if (auto f = std::fopen(path.c_str(), "rb")) {
        std::uint32_t pair[2];
        while (std::fread(pair, sizeof(pair), 1, f) == 1) {
          orbis::g_context->regMgrInt[pair[0]] = pair[1];
        }
        std::fclose(f);
      }
    }
  }

  if (!isSystem) {
    ipmi::createMiniSysCoreObjects(initProcess);
    ipmi::createSysAvControlObjects(initProcess);
    ipmi::createSysCoreObjects(initProcess);
    ipmi::createGnmCompositorObjects(initProcess);
    ipmi::createShellCoreObjects(initProcess);

    if (enableAudioIpmi) {
      ipmi::createAudioSystemObjects(initProcess);
    }

    // ?
    ipmi::createIpmiServer(initProcess, "SceCdlgRichProf");
    ipmi::createIpmiServer(initProcess, "SceRemoteplayIpc");
    ipmi::createIpmiServer(initProcess, "SceGlsIpc");
    ipmi::createIpmiServer(initProcess, "SceImeService");
    ipmi::createIpmiServer(initProcess, "SceErrorDlgServ");

    ipmi::createEventFlag("SceNpTusIpc_0000000a", 0x120, 0);
    ipmi::createSemaphore("SceLncSuspendBlock00000000", 0x101, 1, 1);
    ipmi::createSemaphore("SceNpPlusLogger 0", 0x101, 0, 0x7fffffff);

    initProcess->cwd = "/app0/";

    if (!enableAudioIpmi) {
      launchDaemon(mainThread, "/system/sys/orbis_audiod.elf",
                   {"/system/sys/orbis_audiod.elf"}, {},
                   {{
                       .titleId = {"NPXS20973"},
                       .unk4 = orbis::slong(0x80000000'00000000),
                   }});
      // confirmed to work and known method of initialization since 5.05
      // version
      if (orbis::g_context->fwType != orbis::FwType::Ps5 &&
          orbis::g_context->fwSdkVersion >= 0x5050000) {
        auto fakeIpmiThread =
            orbis::createThread(initProcess, "SceSysAudioSystemIpc");
        ipmi::audioIpmiClient =
            ipmi::createIpmiClient(fakeIpmiThread, "SceSysAudioSystemIpc");
        // HACK: here is a bug in audiod because we send this very early and
        // audiod has time to reset the state due to initialization so we wait
        // for a second, during this time audiod should have time to
        // initialize on most systems
        std::this_thread::sleep_for(std::chrono::seconds(1));
        struct Data1 {
          int32_t pid = 0;
          int32_t someSwitch = 0x14; // 0x14 for init, 0x19 for mute
          int32_t someFlag = 0;
        } data1;
        data1.pid = fakeIpmiThread->tproc->pid;
        struct Data2 {
          void *unk0 = 0;
          int32_t unk1 = 0x105;
          int32_t unk2 = 0x10000;
          int64_t unk3 = 0;
          int32_t unk4 = 0;
          int32_t unk5 = 0;
          int32_t unk6 = 0;
          int64_t unk7 = 0;
          int32_t unk8 = 0x2;
          char unk9[24]{0};
        } data2;
        std::uint32_t method = orbis::g_context->fwSdkVersion >= 0x8000000
                                   ? 0x1234002c
                                   : 0x1234002b;
        ipmi::audioIpmiClient.sendSyncMessage(method, data1, data2);
      }
    }
  }

  if (orbis::g_context->fwType == orbis::FwType::Ps5 && !isSystem) {
    ipmi::createIpmiServer(initProcess, "SceShareLibIpmiService");
    ipmi::createIpmiServer(initProcess, "SceSysAvControlIpc");
    ipmi::createShm("SceAvControl", 0xa02, 0x1a4, 4096);
    ipmi::createEventFlag("SceAvControlEvf", 0x121, 0);
  }

  mainThread->hostTid = rpcsx::host::currentThreadId();
  mainThread->nativeHandle = rpcsx::host::currentThreadHandle();
  orbis::g_currentThread = mainThread;
  rx::thread::setupSignalStack();
  rx::thread::setupThisThread();

  status = guestExec(mainThread, execEnv, std::move(executableModule),
                     guestArgv, {});

  vm::deinitialize();
  rx::thread::deinitialize();

  return status;
}
