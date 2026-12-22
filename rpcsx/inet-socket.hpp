#pragma once

#include "orbis/KernelAllocator.hpp"
#include "orbis/error/ErrorCode.hpp"
#include "orbis/file.hpp"
#include "rpcsx/host/File.hpp"
#include "rx/Rc.hpp"
#include <cstddef>
#include <cstdint>

struct SocketFile : orbis::File {
  orbis::kstring name;
  int dom = -1;
  int type = -1;
  int prot = -1;

  orbis::kmap<int, orbis::kvector<std::byte>> options;

  ~SocketFile() {
    if (hostFd > 0) {
      rpcsx::host::closeFile(hostFd);
    }
  }
};

orbis::ErrorCode socketIoctl(orbis::File *file, std::uint64_t request,
                             void *argp, orbis::Thread *thread);

// IPv4 TCP (`type` 1) and UDP (`type` 2) sockets, backed by host sockets.
orbis::ErrorCode createInetSocket(rx::Ref<orbis::File> *file,
                                  orbis::kstring name, int type, int prot);
