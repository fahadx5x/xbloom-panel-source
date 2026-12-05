// The internet check's rule (the owner, 2026-11-26): an IP address is not the internet. Portable, host-tested.
//
// A round tries a few independent public endpoints (any one answering is enough), so one service being down is not
// read as the internet being down. The internet is called down only after two rounds in a row where none answered;
// a single failed round keeps the last state. Disconnecting from Wi-Fi resets it to "checking".
#pragma once
#include <cstdint>

namespace xbp::cfg {

enum class Internet : uint8_t { Checking, Ok, Down };

class InternetCheck {
 public:
  static constexpr int64_t kOkEveryMs = 120000;    // while it works: one round every 2 minutes
  static constexpr int64_t kRetryMs = 15000;       // after a failed round, before calling it down
  static constexpr int64_t kDownEveryMs = 30000;   // while down: every 30 s, to see it come back
  static constexpr int kFailsForDown = 2;

  void disconnected() { state_ = Internet::Checking, fails_ = 0, next_ = 0; }
  bool due(int64_t now_ms) const { return now_ms >= next_; }
  void round(bool any_answered, int64_t now_ms) {
    if (any_answered) {
      state_ = Internet::Ok, fails_ = 0, next_ = now_ms + kOkEveryMs;
      return;
    }
    if (++fails_ >= kFailsForDown) state_ = Internet::Down;
    next_ = now_ms + (state_ == Internet::Down ? kDownEveryMs : kRetryMs);
  }
  void later(int64_t now_ms, int64_t ms) { next_ = now_ms + ms; }  // skipped (no room now): try again soon
  Internet state() const { return state_; }

 private:
  Internet state_ = Internet::Checking;
  int fails_ = 0;
  int64_t next_ = 0;
};

}  // namespace xbp::cfg
