// SPDX-License-Identifier: Apache-2.0
// Changed in my-stack-chan: raw_alloc() leaves internal RAM for Wi-Fi and the speaker.
#include "optimize.h"
#include "port.h"
#include <stdlib.h>

#if defined(ESP_PLATFORM)
#include "esp_heap_caps.h"
#include "esp_timer.h"
#else
#include <chrono>
#endif

namespace mame {
namespace {
constexpr size_t kHeader = 16;  // keeps the size, and keeps the alignment

#if defined(ESP_PLATFORM)
/// Internal RAM that stays free for the rest of the firmware.
constexpr size_t kInternalReserve = 48 * 1024;

/// Whether a buffer may go to internal RAM: it takes at most a quarter of what is there beyond
/// the reserve, so that the small buffers of the innermost loops find room after the big ones.
bool spare_internal(size_t bytes) {
  const size_t free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  return free > kInternalReserve && bytes <= (free - kInternalReserve) / 4;
}
#endif

void *raw_alloc(size_t bytes, Mem kind, bool internal_only) {
#if defined(ESP_PLATFORM)
  const uint32_t in = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT, ext = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
  if (!internal_only) {
    // Without PSRAM left the call fails, rather than taking the internal RAM of the others.
    void *p = kind == Mem::Fast && spare_internal(bytes) ? heap_caps_aligned_alloc(16, bytes, in) : nullptr;
    return p ? p : heap_caps_aligned_alloc(16, bytes, ext);
  }
  void *p = heap_caps_aligned_alloc(16, bytes, in);
  return p ? p : heap_caps_aligned_alloc(16, bytes, MALLOC_CAP_8BIT);
#else
  (void)kind; (void)internal_only;
  void *p = nullptr;
  return posix_memalign(&p, 16, bytes) ? nullptr : p;
#endif
}
}  // namespace

void *Heap::get(size_t bytes, Mem kind) {
  if (bytes > SIZE_MAX - kHeader || (limit && now + bytes + kHeader > limit)) { failed = true; return nullptr; }
  char *p = (char *)raw_alloc(bytes + kHeader, kind, prefer_internal);
  if (!p) { failed = true; return nullptr; }
  memset(p, 0, bytes + kHeader);
  *(size_t *)p = bytes + kHeader;
  now += bytes + kHeader;
  if (now > peak) peak = now;
  return p + kHeader;
}

void Heap::put(void *q) {
  if (!q) return;
  char *p = (char *)q - kHeader;
  now -= *(size_t *)p;
#if defined(ESP_PLATFORM)
  heap_caps_free(p);
#else
  ::free(p);
#endif
}

int64_t now_us() {
#if defined(ESP_PLATFORM)
  return esp_timer_get_time();
#else
  using namespace std::chrono;
  return duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count();
#endif
}
}  // namespace mame
