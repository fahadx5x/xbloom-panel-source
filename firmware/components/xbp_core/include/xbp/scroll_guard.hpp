// Tap versus scroll (ARCHITECTURE.md §6, legacy issue "recipes opened while dragging").
//
// A press becomes a tap only if, from press to release, the finger stayed within `slop_px` of where it went down,
// the press lasted no longer than `max_tap_ms`, no scroll was in progress, and the last scroll ended at least
// `settle_ms` before the press. Anything else is not a tap, so a list row cannot open while the list moves or right
// after a fling. Pure logic, tested on the host; the UI feeds it LVGL's press, move, scroll and release events.
#pragma once
#include <cstdint>
#include <cstdlib>

namespace xbp {

struct ScrollGuardConfig {
  int slop_px = 12;
  uint32_t max_tap_ms = 600;
  uint32_t settle_ms = 200;
};

class ScrollGuard {
 public:
  explicit ScrollGuard(ScrollGuardConfig c = {}) : c_(c) {}

  void press(int x, int y, uint32_t t_ms) {
    down_ = true;
    x0_ = x;
    y0_ = y;
    t0_ = t_ms;
    moved_ = false;
    blocked_ = scrolling_ || (have_scroll_end_ && t_ms - scroll_end_ < c_.settle_ms);
  }
  void move(int x, int y) {
    if (down_ && (std::abs(x - x0_) > c_.slop_px || std::abs(y - y0_) > c_.slop_px)) moved_ = true;
  }
  void scroll_begin() {
    scrolling_ = true;
    if (down_) blocked_ = true;
  }
  void scroll_end(uint32_t t_ms) {
    scrolling_ = false;
    have_scroll_end_ = true;
    scroll_end_ = t_ms;
  }
  // True if this release is a tap that may act (open a recipe, press a button).
  bool release(uint32_t t_ms) {
    if (!down_) return false;
    down_ = false;
    const bool tap = !blocked_ && !moved_ && !scrolling_ && t_ms - t0_ <= c_.max_tap_ms;
    tap ? ++taps_ : ++rejected_;
    return tap;
  }
  uint32_t taps() const { return taps_; }
  uint32_t rejected() const { return rejected_; }

 private:
  ScrollGuardConfig c_;
  bool down_ = false, moved_ = false, blocked_ = false, scrolling_ = false, have_scroll_end_ = false;
  int x0_ = 0, y0_ = 0;
  uint32_t t0_ = 0, scroll_end_ = 0, taps_ = 0, rejected_ = 0;
};

}  // namespace xbp
