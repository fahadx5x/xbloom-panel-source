// ADR-031 (the owner, 2026-11-27): water-only recipes run on the FreeSolo Brewer, never as a coffee recipe with 0 g.
// Portable C++17, host-tested against a scripted machine.
//
// A water-only recipe (no grinder, no dose) is poured pour by pour with the Brewer frames already proven on the owner's
// machine (B02 S4, S5: 8007 then 4506, each once; 4507 the brewer's stop), through ManualSession, so every one of its
// rules holds: each frame once, its echo read, the lock saved before water, Unknown on a missing echo or a link loss
// while pouring, nothing re-sent. No recipe frame (8001, 8102, 8104, 8002) and no grinder frame is ever written.
//
// The run, as the recipe controller's states (the brew page and the schedules need no change):
//   load:   checks the recipe, opens the link; the handshake, then the machine at home: Armed (nothing on the machine)
//   start:  from Armed, once: pour 1 (8007, 4506). Starting until its echo, then Brewing.
//   pours:  after a pour's Done (36) and the machine back home (1) + 0.5 s (5 s at most), and after the recipe's pause
//           for that pour, the next pour goes, once. A refused or failed pour ends the run (Failed); none is retried.
//   end:    Done of the last pour: Completed; the link is let go. A stop: 4507 once while pouring (the machine's own
//           stop button works as always); between pours nothing needs to be written. Stopped.
//   Unknown sticks (nothing more is written, no next pour) until acknowledge_unknown().
// Values: volume 30-240 ml a pour (the Brewer takes 30 at least), temperature as the Brewer page (39 or less: room,
// 96 or more: boiling), flow 3.0-3.5, the pattern; stirring has no Brewer frame and is not done.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "xbp/machine_ctl.hpp"
#include "xbp/manual.hpp"
#include "xbp/recipe.hpp"

namespace xbp::machine {

class WaterRun {
 public:
  WaterRun(Link &link, Ledger &ledger, Latch &latch, Timeouts t = {});

  // nullptr: it can run on the Brewer; else the reason (the brew page shows it).
  static const char *check(const lib::Recipe &r);
  static BrewParams params(const lib::Pour &p);

  Result load(const lib::Recipe &r, int64_t now);
  Result start(int64_t now);  // Armed only, once per load
  Result stop(int64_t now);
  void acknowledge_unknown(int64_t now);

  void on_link(bool up, int64_t now) { s_.on_link(up, now), sync(now); }
  void on_notify(const uint8_t *d, size_t n, int64_t now) { s_.on_notify(d, n, now), sync(now); }
  void tick(int64_t now);

  State state() const { return state_; }
  const std::string &reason() const { return reason_; }
  bool active() const;  // holds or opens the link, or Unknown
  bool linked() const { return s_.linked(); }
  int pour_index() const { return started_ ? k_ : -1; }
  int pours() const { return (int)pours_.size(); }
  bool pouring() const { return s_.state() == MState::Pouring; }
  float water_ml() const;  // poured in this run (the finished pours, and the current one as the machine reports it)
  uint32_t activity() const { return s_.activity(); }
  uint32_t pours_sent() const { return s_.pours_sent(); }
  uint32_t frames_sent() const { return s_.frames_sent(); }
  const lib::Id &recipe() const { return id_; }

 private:
  void sync(int64_t now);
  void end(State s, int64_t now, const std::string &why = std::string());
  void next_pour(int64_t now);

  ManualSession s_;
  State state_ = State::Released;
  std::string reason_;
  lib::Id id_;
  std::vector<BrewParams> pours_;
  std::vector<int> pause_ms_;
  int k_ = -1;                 // the pour sent last (0-based)
  bool started_ = false, stop_asked_ = false;
  int64_t done_at_ = -1, home_at_ = -1;
  float poured_ = 0;           // ml of the pours that reached Done
};

}  // namespace xbp::machine
