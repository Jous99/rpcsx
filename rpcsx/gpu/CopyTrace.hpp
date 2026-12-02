#pragma once

#include <atomic>
#include <cinttypes>
#include <cstdint>
#include <cstdio>

// Ring of the last GPU copy commands recorded by the cache. When the GPU
// thread stalls (for example after the driver kills the channel on a copy
// engine fault), the watchdog prints it so the offending copy can be found.
namespace amdgpu::copytrace {
struct Entry {
  const char *site;
  std::uint64_t a, b, c, d, e;
};

inline constexpr unsigned kSize = 256;
inline Entry g_entries[kSize];
inline std::atomic<std::uint64_t> g_next{0};

inline void record(const char *site, std::uint64_t a, std::uint64_t b = 0,
                   std::uint64_t c = 0, std::uint64_t d = 0,
                   std::uint64_t e = 0) {
  auto index = g_next.fetch_add(1, std::memory_order::relaxed);
  g_entries[index % kSize] = {site, a, b, c, d, e};
}

inline void dump() {
  auto next = g_next.load(std::memory_order::relaxed);
  auto first = next > kSize ? next - kSize : 0;
  std::fprintf(stderr, "[copytrace] last %" PRIu64 " GPU copies (oldest first):\n",
               next - first);
  for (auto i = first; i < next; ++i) {
    auto &entry = g_entries[i % kSize];
    std::fprintf(stderr,
                 "[copytrace] #%" PRIu64 " %s %#" PRIx64 " %#" PRIx64
                 " %#" PRIx64 " %#" PRIx64 " %#" PRIx64 "\n",
                 i, entry.site ? entry.site : "?", entry.a, entry.b, entry.c,
                 entry.d, entry.e);
  }
}
} // namespace amdgpu::copytrace
