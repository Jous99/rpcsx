#pragma once

#include "KernelAllocator.hpp"
#include "file.hpp"
#include "rx/Rc.hpp"
#include "rx/SharedCV.hpp"
#include "rx/SharedMutex.hpp"
#include <utility>

namespace orbis {
struct Pipe : File {
  // Guards `data` and pairs with `cv`. Always taken last (after any File::mtx),
  // so a writer can lock the reader's end without lock-order cycles.
  rx::shared_mutex dataMtx;
  rx::shared_cv cv;
  kvector<std::byte> data;
  rx::Ref<Pipe> other;
};

std::pair<rx::Ref<Pipe>, rx::Ref<Pipe>> createPipe();
} // namespace orbis
