// Memory budgets per capability (PERFORMANCE_BUDGET.md §3).
//
// A budget names the most a component may use of internal RAM and of PSRAM, and the floors the whole panel must keep
// (free and largest block). check() compares a measured snapshot with the floors. Budgets are monitoring limits
// measured on hardware, not guesses: a breach is logged with numbers and the requesting feature degrades (refuses or
// postpones), it never waits forever or crashes (rule: a failed allocation is a refusal, not a reboot).
#pragma once
#include <cstdint>

namespace xbp {

struct HeapSnapshot {
  uint32_t int_free = 0, int_largest = 0, int_min = 0;  // internal, 8-bit capable
  uint32_t dma_free = 0, dma_largest = 0;               // internal DMA capable
  uint32_t ps_free = 0, ps_largest = 0, ps_min = 0;     // PSRAM
};

struct Floors {
  uint32_t int_free, int_largest, ps_free, ps_largest;
};

enum class BudgetVerdict : uint8_t { Ok, LowInternal, LowInternalBlock, LowPsram, LowPsramBlock };

inline BudgetVerdict check(const HeapSnapshot &s, const Floors &f) {
  if (s.int_free < f.int_free) return BudgetVerdict::LowInternal;
  if (s.int_largest < f.int_largest) return BudgetVerdict::LowInternalBlock;
  if (s.ps_free < f.ps_free) return BudgetVerdict::LowPsram;
  if (s.ps_largest < f.ps_largest) return BudgetVerdict::LowPsramBlock;
  return BudgetVerdict::Ok;
}

// May a request for `need` bytes of PSRAM go ahead without breaking the floors? Used before large buffers.
inline bool psram_room(const HeapSnapshot &s, const Floors &f, uint32_t need) {
  return s.ps_largest >= need && s.ps_free >= need + f.ps_free;
}

}  // namespace xbp
