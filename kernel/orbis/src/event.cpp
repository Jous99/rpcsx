#include "event.hpp"

#include "thread/Process.hpp"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>

bool orbis::traceGcEvents() {
  static const bool enabled = std::getenv("RPCSX_TRACE_GC_EVENTS") != nullptr;
  return enabled;
}

double orbis::gcEventNowMs() {
  return std::chrono::duration<double, std::milli>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

orbis::KNote::~KNote() {
  while (!emitters.empty()) {
    emitters.back()->unsubscribe(this);
  }

  if (linked == nullptr) {
    return;
  }

  if (event.filter == kEvFiltProc) {
    auto proc = static_cast<Process *>(linked);

    std::lock_guard lock(proc->event.mutex);
    proc->event.notes.erase(this);
  }
}

void orbis::EventEmitter::emit(sshort filter, uint fflags, intptr_t data,
                               uintptr_t ident) {
  std::lock_guard lock(mutex);

  for (auto note : notes) {
    if (note->event.filter != filter) {
      continue;
    }
    if (fflags != 0) {
      if ((note->event.fflags & fflags) == 0) {
        continue;
      }

      note->event.fflags = fflags;
    }

    if (ident != std::numeric_limits<uintptr_t>::max() &&
        note->event.ident != ident) {
      continue;
    }

    std::lock_guard lock(note->mutex);

    if (note->triggered) {
      continue;
    }

    note->triggered = true;
    note->event.data = data;
    note->queue->cv.notify_all(note->queue->mtx);
  }
}

void orbis::EventEmitter::emit(
    sshort filter, void *userData,
    std::optional<intptr_t> (*filterFn)(void *userData, KNote *note)) {
  std::lock_guard lock(mutex);
  int matched = 0;

  for (auto note : notes) {
    if (note->event.filter != filter) {
      continue;
    }

    std::lock_guard lock(note->mutex);

    if (note->triggered) {
      continue;
    }

    if (auto data = filterFn(userData, note)) {
      note->event.data = *data;
      note->triggered = true;
      note->queue->cv.notify_all(note->queue->mtx);
      ++matched;
      if (traceGcEvents() && filter == kEvFiltGraphicsCore) {
        std::fprintf(stderr, "[gcev] %.3f emit-hit ident %#llx queue %p\n",
                     gcEventNowMs(), (unsigned long long)note->event.ident,
                     static_cast<void *>(note->queue));
      }
    }
  }

  if (traceGcEvents() && filter == kEvFiltGraphicsCore && matched == 0) {
    std::fprintf(stderr, "[gcev] %.3f emit-miss (no waiting note)\n",
                 gcEventNowMs());
  }
}

void orbis::EventEmitter::subscribe(KNote *note) {
  std::lock_guard lock(mutex);
  notes.insert(note);
  note->emitters.emplace_back(this);
}

void orbis::EventEmitter::unsubscribe(KNote *note) {
  std::lock_guard lock(mutex);
  notes.erase(note);

  auto it = std::ranges::find(note->emitters, this);
  if (it == note->emitters.end()) {
    return;
  }

  std::size_t index = it - note->emitters.begin();
  auto lastEmitter = note->emitters.size() - 1;

  if (index != lastEmitter) {
    std::swap(note->emitters[index], note->emitters[lastEmitter]);
  }

  note->emitters.pop_back();
}