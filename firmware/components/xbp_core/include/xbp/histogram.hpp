// Fixed-memory latency histogram: 1 ms bins up to 250 ms, one overflow bin, exact maximum.
// Used for frame times, drawing times and touch-to-visual latency. Performance is judged on percentiles and the worst
// case, never on the mean alone (PERFORMANCE_BUDGET.md §2).
#pragma once
#include <cstdint>

namespace xbp {

class Histogram {
 public:
  static constexpr int kBins = 251;  // 0..249 ms, 250 = 250 ms or more

  void add_us(uint32_t us) {
    uint32_t ms = us / 1000;
    bins_[ms >= kBins - 1 ? kBins - 1 : ms]++;
    ++n_;
    sum_us_ += us;
    if (us > max_us_) max_us_ = us;
  }
  void reset() {  // in place: no 1 KB temporary on a small task stack
    for (uint32_t &b : bins_) b = 0;
    n_ = max_us_ = 0;
    sum_us_ = 0;
  }

  uint32_t count() const { return n_; }
  uint32_t max_us() const { return max_us_; }
  uint32_t mean_us() const { return n_ ? (uint32_t)(sum_us_ / n_) : 0; }
  // Upper edge of the bin holding percentile p (0..100), in ms. 0 when empty.
  uint32_t percentile_ms(uint32_t p) const {
    if (!n_) return 0;
    const uint64_t want = ((uint64_t)n_ * p + 99) / 100;
    uint64_t seen = 0;
    for (int i = 0; i < kBins; ++i) {
      seen += bins_[i];
      if (seen >= want && seen > 0) return (uint32_t)(i + 1);
    }
    return kBins;
  }

 private:
  uint32_t bins_[kBins] = {};
  uint32_t n_ = 0, max_us_ = 0;
  uint64_t sum_us_ = 0;
};

}  // namespace xbp
