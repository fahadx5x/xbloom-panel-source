// Allocator for containers that must live in PSRAM (the library index and its text; PERFORMANCE_BUDGET.md:
// "Library cache ≤ 8 KB internal, ≤ 256 KB PSRAM"). On the host it is plain malloc. Exceptions are off in the
// firmware, so a failed allocation aborts, exactly like a failed std::string allocation would.
#pragma once
#include <cstddef>
#include <cstdlib>

#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#endif

namespace xbp {

inline void *psram_malloc(size_t n) {
#ifdef ESP_PLATFORM
  if (void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)) return p;
#endif
  return std::malloc(n);
}

template <class T>
struct PsramAlloc {
  using value_type = T;
  PsramAlloc() = default;
  template <class U>
  PsramAlloc(const PsramAlloc<U> &) {}
  T *allocate(size_t n) {
    void *p = psram_malloc(n * sizeof(T));
    if (!p) std::abort();
    return static_cast<T *>(p);
  }
  void deallocate(T *p, size_t) { std::free(p); }  // free() releases heap_caps_malloc memory too (ESP-IDF)
};
template <class T, class U>
bool operator==(const PsramAlloc<T> &, const PsramAlloc<U> &) { return true; }
template <class T, class U>
bool operator!=(const PsramAlloc<T> &, const PsramAlloc<U> &) { return false; }

}  // namespace xbp
