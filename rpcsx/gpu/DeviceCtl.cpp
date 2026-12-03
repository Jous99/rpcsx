#include "DeviceCtl.hpp"
#include "Device.hpp"
#include "gnm/pm4.hpp"
#include "orbis/error/ErrorCode.hpp"
#include "rx/bits.hpp"
#include "rx/die.hpp"
#include "rx/format.hpp"
#include "shader/dialect.hpp"
#include <vector>

using namespace amdgpu;

DeviceCtl::DeviceCtl() noexcept = default;
DeviceCtl::DeviceCtl(rx::Ref<rx::RcBase> device) noexcept
    : mDevice(device.rawStaticCast<Device>()) {}
DeviceCtl::DeviceCtl(DeviceCtl &&) noexcept = default;
DeviceCtl::DeviceCtl(const DeviceCtl &) = default;
DeviceCtl &DeviceCtl::operator=(DeviceCtl &&) noexcept = default;
DeviceCtl &DeviceCtl::operator=(const DeviceCtl &) = default;

DeviceCtl::~DeviceCtl() = default;

DeviceCtl DeviceCtl::createDevice() {
  DeviceCtl result;
  result.mDevice = orbis::knew<Device>();
  return result;
}

DeviceContext &DeviceCtl::getContext() { return *mDevice.get(); }
rx::Ref<rx::RcBase> DeviceCtl::getOpaque() { return mDevice; }

void DeviceCtl::submitGfxCommand(int gfxPipe, int vmId,
                                 std::span<const std::uint32_t> command) {
  if (!mDevice) {
    // No GPU process (not ported to Windows yet): the work is dropped.
    return;
  }
  auto op = rx::getBits(command[0], 15, 8);
  auto type = rx::getBits(command[0], 31, 30);
  auto len = rx::getBits(command[0], 29, 16) + 2;

  if ((op != gnm::IT_INDIRECT_BUFFER && op != gnm::IT_INDIRECT_BUFFER_CNST &&
       op != gnm::IT_CONTEXT_CONTROL) ||
      type != 3 || command.size() != len) {
    rx::die("unexpected gfx command for main ring: {}, {}, {}",
            gnm::Pm4Opcode(op), type, len);
  }

  std::vector<std::uint32_t> patchedCommand{command.data(),
                                            command.data() + command.size()};

  if (op == gnm::IT_INDIRECT_BUFFER || op == gnm::IT_INDIRECT_BUFFER_CNST) {
    patchedCommand[3] &= ~(~0 << 24);
    patchedCommand[3] |= vmId << 24;
  }

  mDevice->submitGfxCommand(gfxPipe, patchedCommand);
}

void DeviceCtl::submitSwitchBuffer(int gfxPipe) {
  if (!mDevice) {
    // No GPU process (not ported to Windows yet): the work is dropped.
    return;
  }
  mDevice->submitGfxCommand(gfxPipe, createPm4Packet(gnm::IT_SWITCH_BUFFER, 0));
}

orbis::ErrorCode DeviceCtl::submitWriteEop(int gfxPipe, std::uint32_t waitMode,
                                           std::uint64_t eopValue) {
  if (!mDevice) {
    // No GPU process (not ported to Windows yet): the work is dropped.
    return {};
  }
  std::uint64_t address = 0;
  std::uint32_t eventType = 0;
  // FIXME: event type currently not used

  std::uint32_t eventCntl = (eventType << 0);
  auto addressLo = static_cast<std::uint32_t>(address);
  std::uint32_t dataCntl = 0           //
                           | (2 << 24) // int sel
                           | (2 << 29) // data sel
                           | static_cast<std::uint16_t>(address >> 32);

  auto dataLo = static_cast<std::uint32_t>(eopValue);
  auto dataHi = static_cast<std::uint32_t>(eopValue >> 32);

  mDevice->submitGfxCommand(gfxPipe, createPm4Packet(gnm::IT_EVENT_WRITE_EOP,
                                                     eventCntl, addressLo,
                                                     dataCntl, dataLo, dataHi));
  return {};
}

orbis::ErrorCode DeviceCtl::submitFlipOnEop(int gfxPipe, std::uint32_t pid,
                                            int bufferIndex,
                                            std::uint64_t flipArg,
                                            std::uint64_t eopValue) {
  if (!mDevice) {
    // No GPU process (not ported to Windows yet): the work is dropped.
    return {};
  }
  int index;
  auto &pipe = mDevice->graphicsPipes[gfxPipe];
  {
    std::lock_guard lock(pipe.eopFlipMtx);
    if (pipe.eopFlipRequestCount >= GraphicsPipe::kEopFlipRequestMax) {
      return orbis::ErrorCode::AGAIN;
    }

    index = pipe.eopFlipRequestCount++;

    pipe.eopFlipRequests[index] = {
        .pid = pid,
        .bufferIndex = bufferIndex,
        .arg = flipArg,
        .eopValue = eopValue,
    };
  }

  return {};
}
void DeviceCtl::submitFlip(std::uint32_t pid, int bufferIndex,
                           std::uint64_t flipArg) {
  if (!mDevice) {
    // No GPU process (not ported to Windows yet): the work is dropped.
    return;
  }
  mDevice->submitCommand(mDevice->commandPipe.ring,
                         createPm4Packet(IT_FLIP, bufferIndex,
                                         flipArg & 0xffff'ffff, flipArg >> 32,
                                         pid));
}

void DeviceCtl::submitMapMemory(std::uint32_t pid, std::uint64_t address,
                                std::uint64_t size, int memoryType,
                                int dmemIndex, int prot, std::int64_t offset) {
  if (!mDevice) {
    // No GPU process (not ported to Windows yet): the work is dropped.
    return;
  }
  mDevice->submitCommand(
      mDevice->commandPipe.ring,
      createPm4Packet(IT_MAP_MEMORY, pid, address & 0xffff'ffff, address >> 32,
                      size & 0xffff'ffff, size >> 32, memoryType, dmemIndex,
                      prot, offset & 0xffff'ffff, offset >> 32));
}
void DeviceCtl::submitUnmapMemory(std::uint32_t pid, std::uint64_t address,
                                  std::uint64_t size) {
  if (!mDevice) {
    // No GPU process (not ported to Windows yet): the work is dropped.
    return;
  }
  mDevice->submitCommand(mDevice->commandPipe.ring,
                         createPm4Packet(IT_UNMAP_MEMORY, pid,
                                         address & 0xffff'ffff, address >> 32,
                                         size & 0xffff'ffff, size >> 32));
}

void DeviceCtl::submitMapProcess(std::uint32_t pid, int vmId) {
  if (!mDevice) {
    // No GPU process (not ported to Windows yet): the work is dropped.
    return;
  }
  mDevice->submitCommand(mDevice->commandPipe.ring,
                         createPm4Packet(gnm::IT_MAP_PROCESS, pid, vmId));
}

void DeviceCtl::submitUnmapProcess(std::uint32_t pid) {
  if (!mDevice) {
    // No GPU process (not ported to Windows yet): the work is dropped.
    return;
  }
  mDevice->submitCommand(mDevice->commandPipe.ring,
                         createPm4Packet(IT_UNMAP_PROCESS, pid));
}

void DeviceCtl::submitProtectMemory(std::uint32_t pid, std::uint64_t address,
                                    std::uint64_t size, int prot) {
  if (!mDevice) {
    // No GPU process (not ported to Windows yet): the work is dropped.
    return;
  }
  mDevice->submitCommand(mDevice->commandPipe.ring,
                         createPm4Packet(IT_PROTECT_MEMORY, pid,
                                         address & 0xffff'ffff, address >> 32,
                                         size & 0xffff'ffff, size >> 32, prot));
}

// processInfo lives in memory shared with the GPU process and is a std::map:
// mutating it from a guest process while the GPU thread walks or inserts into
// it corrupted the map. Registration therefore goes through the command ring
// like every other process-state change.
void DeviceCtl::registerBuffer(std::uint32_t pid, Buffer buffer) {
  if (!mDevice) {
    // No GPU process (not ported to Windows yet): the work is dropped.
    return;
  }
  if (buffer.attrId >= 10 || buffer.index >= 10) {
    rx::die("out of buffers {}, {}", buffer.attrId, buffer.index);
  }

  mDevice->submitCommand(
      mDevice->commandPipe.ring,
      createPm4Packet(IT_REGISTER_BUFFER, pid, buffer.index, buffer.attrId,
                      buffer.canary & 0xffff'ffff, buffer.canary >> 32,
                      buffer.address & 0xffff'ffff, buffer.address >> 32,
                      buffer.address2 & 0xffff'ffff, buffer.address2 >> 32));
}

void DeviceCtl::registerBufferAttribute(std::uint32_t pid,
                                        BufferAttribute attr) {
  if (!mDevice) {
    // No GPU process (not ported to Windows yet): the work is dropped.
    return;
  }
  if (attr.attrId >= 10) {
    rx::die("out of buffer attributes {}", attr.attrId);
  }

  mDevice->submitCommand(
      mDevice->commandPipe.ring,
      createPm4Packet(IT_REGISTER_BUFFER_ATTRIBUTE, pid, attr.attrId,
                      attr.submit, attr.canary & 0xffff'ffff, attr.canary >> 32,
                      attr.pixelFormat, attr.tilingMode, attr.pitch, attr.width,
                      attr.height));
}

void DeviceCtl::mapComputeQueue(int vmId, std::uint32_t meId,
                                std::uint32_t pipeId, std::uint32_t queueId,
                                std::uint32_t vqueueId,
                                orbis::uint64_t ringBaseAddress,
                                orbis::uint64_t readPtrAddress,
                                orbis::uint64_t doorbell,
                                orbis::uint64_t ringSize) {
  if (!mDevice) {
    // No GPU process (not ported to Windows yet): the work is dropped.
    return;
  }
  if (meId != 1 && meId != 2) {
    rx::die("unexpected ME {}", meId);
  }

  if (meId == 2) {
    pipeId += 4;
  }

  if (queueId >= ComputePipe::kQueueCount) {
    rx::die("unexpected queueId {}", queueId);
  }

  auto &pipe = mDevice->computePipes[pipeId];
  auto lock = pipe.lockQueue(queueId);
  auto memory = RemoteMemory{vmId};
  auto base = memory.getPointer<std::uint32_t>(ringBaseAddress);
  pipe.mapQueue(queueId,
                Ring{
                    .vmId = vmId,
                    .indirectLevel = 0,
                    .doorbell = memory.getPointer<std::uint32_t>(doorbell),
                    .base = base,
                    .size = ringSize,
                    .rptr = base,
                    .wptr = base,
                    .rptrReportLocation =
                        memory.getPointer<std::uint32_t>(readPtrAddress),
                },
                lock);

  auto config = std::bit_cast<amdgpu::Registers::ComputeConfig *>(doorbell);
  config->state = 1;
}

void DeviceCtl::submitComputeQueue(std::uint32_t meId, std::uint32_t pipeId,
                                   std::uint32_t queueId,
                                   std::uint64_t offset) {
  if (!mDevice) {
    // No GPU process (not ported to Windows yet): the work is dropped.
    return;
  }
  if (meId != 1 && meId != 2) {
    rx::die("unexpected ME {}", meId);
  }

  if (queueId >= ComputePipe::kQueueCount) {
    rx::die("unexpected queueId {}", queueId);
  }

  if (meId == 2) {
    pipeId += 4;
  }

  auto &pipe = mDevice->computePipes[pipeId];
  pipe.submit(queueId, offset);
}

void DeviceCtl::start() { mDevice->start(); }
void DeviceCtl::waitForIdle() { mDevice->waitForIdle(); }
