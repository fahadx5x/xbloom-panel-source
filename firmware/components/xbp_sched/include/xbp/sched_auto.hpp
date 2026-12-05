// ADR-030 (the owner, 2026-11-27): a schedule may start its brew by itself. Portable, host-tested.
//
// What an automatic start needs, all at once (auto_gate), checked when the occurrence is due and again just before
// Start (the brew page at Armed):
//   - automatic schedules are on for the panel (one switch turns them all off);
//   - the schedule is set to start by itself, and its setup confirmation armed this very occurrence (one confirmation
//     arms one occurrence: a daily schedule is armed again for each day; schedules made before ADR-030 never start
//     by themselves). The confirmation is the owner's statement, not a sensor reading;
//   - the clock was set over the network since the panel started (a clock only kept over a restart is not enough);
//   - a machine is chosen; no brew, manual page, Unknown state or earlier attempt is in progress.
// The attempt is saved before the load and again before Start. Start is sent at most once, and only after the machine
// reported the recipe loaded (Armed). After a restart an open attempt is closed and never resumed. Nothing missed
// is started late (the engine's two-minute window).
#pragma once
#include <cstdint>
#include <functional>
#include <string>

#include "xbp/sched.hpp"

namespace xbp::sched {

enum class AutoWhy : uint8_t {
  None = 0,      // nothing to report (or: may go on)
  Started,       // Start was sent and accepted by the controller
  Off,           // automatic schedules are off for the panel
  NotArmed,      // no setup confirmation for this occurrence
  Clock,         // the clock was not set over the network since the start
  NoMachine,     // no machine chosen
  Busy,          // a brew or a manual page is in progress
  Unknown,       // a run's end is not known (Unknown / latch)
  Pending,       // an earlier automatic attempt is still open
  Storage,       // the attempt could not be saved: nothing sent
  LoadFailed,    // the recipe could not be loaded (Bluetooth, the machine's answer)
  NotLoaded,     // the machine never confirmed the recipe (failed, link lost, or too long)
  StartRefused,  // the controller refused Start
  Interrupted,   // a restart came before the attempt ended
  RealLocked,    // the real machine: automatic start not yet approved (a supervised test first; RAM switch)
};
const char *auto_why_name(AutoWhy w);  // stable ASCII (logs)

struct AutoCheck {
  bool global_on = false, autorun = false, armed = false, clock_synced = false, machine_chosen = false;
  bool real_allowed = true;  // false: the real machine is chosen and its automatic start is not approved
  bool busy = false, unknown = false, attempt_open = false;
};
AutoWhy auto_gate(const AutoCheck &c);  // None: may go on; else the first reason, in the order above

// The attempt record (one file), saved before anything is sent.
struct Attempt {
  uint32_t sid = 0;
  int64_t target_min = -1;
  uint8_t phase = 0;  // 0 none, 1 loading, 2 Start about to be sent (or sent), 3 closed
  AutoWhy why = AutoWhy::None;
  lib::Id recipe;
};
std::string encode_attempt(const Attempt &a);
bool decode_attempt(const std::string &text, Attempt &a);
// At the panel's start: an open attempt (phase 1 or 2) is closed, never resumed. `out`: what the history records
// (phase 1: Blocked, nothing was started; phase 2: Unknown, Start may have reached the machine). true: it was open.
bool close_at_boot(Attempt &a, HOut &out);

// After the setup confirmation: arms the schedule's next occurrence (needs a trusted clock, now_s >= 0).
bool arm_next(Schedule &s, int64_t now_s);
// The occurrence the schedule is armed for, if it is still ahead (or due now); otherwise the arming has lapsed.
bool armed_for_next(const Schedule &s, int64_t now_s);

class AutoDriver {
 public:
  static constexpr int64_t kLoadLimitMs = 180000;  // the machine must confirm the recipe within 3 minutes
  struct Env {
    std::function<AutoCheck(const Schedule &)> check;  // the panel's state now
    std::function<bool(const Attempt &)> save;         // the attempt file (flash); false: not saved
    std::function<const char *(const lib::Id &)> open_brew;  // the brew page opens and loads; nullptr: loading
  };
  // A due occurrence of `s` (the engine has saved it as handled). F3: the occurrence of the last attempt (the same
  // schedule and target, also as restored from the attempt file after a restart) is never attempted again: Interrupted. None: loading began; otherwise the reason it did not
  // (the caller saves the schedule, shows "coffee time" with the reason). The arming is used up either way.
  AutoWhy due(Schedule &s, int64_t target_min, int64_t now_ms, const Env &e);
  // The brew page reached Armed: true once, after the attempt is saved as Start-sent (re-checks `gate`).
  bool before_start(const AutoCheck &gate, const Env &e, AutoWhy &why);
  // The attempt's end (Started, StartRefused, NotLoaded): saved; the attempt closes.
  void finished(AutoWhy why, const Env &e);
  bool overdue(int64_t now_ms) const { return a_.phase == 1 && now_ms - t0_ > kLoadLimitMs; }
  bool loading() const { return a_.phase == 1; }
  bool open() const { return a_.phase == 1 || a_.phase == 2; }
  const Attempt &attempt() const { return a_; }
  void restore(const Attempt &a) { a_ = a; }  // the closed record from the file (for the console)

 private:
  Attempt a_;
  int64_t t0_ = 0;
};

// F4 (priority 2): the global switch from sched_auto_on.txt. A panel with no such file (new, or never switched) starts
// with automatic start off; a saved choice is kept as it is.
bool auto_switch_from_file(bool read_ok, const std::string &text);

}  // namespace xbp::sched
