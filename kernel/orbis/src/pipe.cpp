#include "pipe.hpp"
#include "error/ErrorCode.hpp"
#include "file.hpp"
#include "thread/Thread.hpp"
#include "uio.hpp"
#include "utils/Logs.hpp"
#include <cstdlib>
#include <span>

static orbis::ErrorCode pipe_read(orbis::File *file, orbis::Uio *uio,
                                  orbis::Thread *thread) {
  auto pipe = static_cast<orbis::Pipe *>(file);
  std::lock_guard dataLock(pipe->dataMtx);
  while (true) {
    if (pipe->data.empty()) {
      static const bool legacyPipe = std::getenv("RPCSX_LEGACY_PIPE") != nullptr;
      if (file->noBlock() || legacyPipe) {
        return orbis::ErrorCode::WOULDBLOCK;
      }

      // Block until the other end writes. sys_read turns WOULDBLOCK into a
      // 0-byte read, so returning it here made readers spin at 100% CPU.
      // Wait in slices so pending guest signals are still delivered.
      orbis::scoped_unblock unblock;
      pipe->cv.wait(pipe->dataMtx, 10'000);
      continue;
    }

    for (auto vec : std::span(uio->iov, uio->iovcnt)) {
      auto size = std::min<std::size_t>(pipe->data.size(), vec.len);

      if (size == 0) {
        pipe->data.clear();
        continue;
      }

      if (size > pipe->data.size()) {
        size = pipe->data.size();
      }

      uio->offset += size;
      std::memcpy(vec.base, pipe->data.data(), size);

      ORBIS_LOG_ERROR(__FUNCTION__, thread->name.c_str(), thread->tid, file,
                      size, pipe->data.size(), uio->offset, file->nextOff);

      if (pipe->data.size() == size) {
        pipe->data.clear();
        break;
      }

      std::memmove(pipe->data.data(), pipe->data.data() + size,
                   pipe->data.size() - size);
      pipe->data.resize(pipe->data.size() - size);
    }

    break;
  }

  pipe->event->emit(orbis::kEvFiltWrite);
  return {};
}

static orbis::ErrorCode pipe_write(orbis::File *file, orbis::Uio *uio,
                                   orbis::Thread *thread) {
  auto pipe = static_cast<orbis::Pipe *>(file)->other;
  ORBIS_LOG_ERROR(__FUNCTION__, thread->name.c_str(), thread->tid, file);

  std::size_t cnt = 0;
  {
    std::lock_guard dataLock(pipe->dataMtx);
    for (auto vec : std::span(uio->iov, uio->iovcnt)) {
      auto offset = pipe->data.size();
      pipe->data.resize(offset + vec.len);
      ORBIS_RET_ON_ERROR(
          orbis::ureadRaw(pipe->data.data() + offset, vec.base, vec.len));
      cnt += vec.len;
    }
  }

  pipe->event->emit(orbis::kEvFiltRead);
  pipe->cv.notify_one(pipe->dataMtx);
  uio->resid -= cnt;
  uio->offset += cnt;

  ORBIS_LOG_ERROR(__FUNCTION__, thread->name.c_str(), thread->tid, file,
                  uio->resid, uio->offset, file->nextOff, cnt);
  thread->where();
  return {};
}

static orbis::FileOps pipe_ops = {
    .read = pipe_read,
    .write = pipe_write,
};

std::pair<rx::Ref<orbis::Pipe>, rx::Ref<orbis::Pipe>> orbis::createPipe() {
  auto a = knew<Pipe>();
  auto b = knew<Pipe>();
  a->event = knew<EventEmitter>();
  b->event = knew<EventEmitter>();
  a->ops = &pipe_ops;
  b->ops = &pipe_ops;
  a->other = b;
  b->other = a;
  return {a, b};
}
