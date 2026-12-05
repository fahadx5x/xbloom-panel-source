// B3 (N6): local schedules and the last results. Portable (host-tested with a test clock).
//
// Rules (Rev 3's D43, kept):
//   - an occurrence is handled only while the wall clock is trusted, from its moment to kGraceS after it; nothing
//     missed is run later: occurrences in a gap (power cut, restart, lost clock, time change) are recorded as Missed;
//   - each schedule remembers the last occurrence it handled, saved before anything happens, so a clock set back, a
//     restart or a repeated tick never handles it twice;
//   - paused schedules let their occurrences pass without a record; un-pausing or editing starts counting afresh.
// Automatic start (ADR-030, the owner, 2026-11-27): a schedule set to start by itself (autorun) starts the brew only
// for the one occurrence its latest setup confirmation armed (armed_target), and only through sched_auto.hpp's gates.
// Every other due occurrence shows "coffee time" and waits for the usual explicit taps, as before.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "xbp/recipe.hpp"

namespace xbp::sched {

// Local time: seconds since 1970-01-01 00:00 in the panel's zone (no daylight saving in the default zone).
int64_t days_from_civil(int y, int m, int d);
int64_t day_of(int64_t local_s);
int weekday_sat0(int64_t day);  // 0 Saturday, 1 Sunday ... 6 Friday (D37: the week starts on Saturday)

struct Schedule {
  uint32_t id = 0;         // never reused
  lib::Id recipe;
  uint8_t hh = 7, mm = 0;  // the set time
  uint8_t days = 0;        // bit 0 Saturday ... bit 6 Friday; 0 = once
  bool ready = false;      // the set time is when the coffee is ready: it fires earlier by dur_s
  bool paused = false;
  bool skip_next = false;  // the next occurrence is passed over (recorded as Skipped)
  int32_t once_day = -1;   // a one-time schedule: the local day it falls on
  uint32_t dur_s = 0;      // the brew's length, for "ready by"
  std::string name;        // optional label (D24); the recipe decides what is brewed. One line, at most 64 bytes
  // The setup confirmation, «أكدت التجهيز، فعّل الموعد» (D11): what the owner confirmed. A schedule runs only while
  // the recipe is still that revision with that coffee weight; otherwise it is Blocked until confirmed again.
  bool acked = false;
  uint32_t ack_rev = 0;
  uint16_t ack_dose_dg = 0;
  // B5 (D47): grows by one with every change of what the schedule is (screen or the engine using up a
  // skip); saved. A change from outside the screen names the revision it changes, so an older change is a conflict.
  uint32_t rev = 0;
  bool autorun = false;  // ADR-030: starts by itself when armed; false for every schedule made before it (alert only)
  // engine state, saved with the schedule
  int64_t armed_target = -1;  // ADR-030: the occurrence (target, local minutes) the setup confirmation armed; -1 none
  uint8_t last_why = 0;       // ADR-030: how its last automatic occurrence went (sched::AutoWhy), for the page
  int64_t last_target = -1;  // the last occurrence handled (its target, in local minutes)
  int64_t first_s = 0;       // occurrences before this moment do not count (made, edited or un-paused)
};

// What a schedule is (not the engine's state): its revision grows when this changes.
uint32_t content_hash(const Schedule &s);
// Before a save: each schedule whose content changed since `seen` (id, hash) gets rev + 1; a new one starts at 1.
// `seen` is brought up to date. At load, call it once with an empty `seen` (revisions kept, at least 1).
void bump_revs(std::vector<Schedule> &items, std::vector<std::pair<uint32_t, uint32_t>> &seen);

enum class Out : uint8_t { Due, Missed, Skipped, Blocked };
struct Fired {
  uint32_t sid = 0;
  lib::Id recipe;
  int64_t target_min = 0;
  Out out = Out::Due;
  uint16_t count = 1;  // Missed: occurrences in the gap
  bool autorun = false;        // ADR-030: the schedule's own fields when it fired (a one-time schedule is removed)
  int64_t armed_target = -1;
};
struct Next {
  bool valid = false;
  int64_t fire_s = 0, target_min = 0;
  bool skipped = false;
};

int64_t fire_s(const Schedule &s, int64_t target_min);
bool occurs_on(const Schedule &s, int64_t day);
Next next_of(const Schedule &s, int64_t now_s);
// Places a one-time schedule on the next day its time comes (today if still ahead).
void place_once(Schedule &s, int64_t now_s);
// After a schedule is made, edited or un-paused: nothing before now counts. Without a trusted clock (now_s < 0)
// the moment is taken at the first trusted tick (and a one-time schedule is placed then).
void restart_counting(Schedule &s, int64_t now_s);

class Engine {
 public:
  static constexpr int kGraceS = 120;  // an occurrence may begin up to 2 minutes after its moment, never later
  static constexpr int kJumpS = 90;    // the wall clock moving this much against the monotonic one: a time change
  static constexpr int kMaxGapDays = 62;
  // now_s: local seconds, or -1 when the clock is not trusted (nothing is handled then; the gap is recorded as
  // Missed once the clock is back). At most one Due per call. `changed`: the schedules changed (a handled
  // occurrence, a skip used, a one-time schedule done): save them before acting on `out`.
  // runnable: the recipe still exists and the setup confirmation is current; otherwise the occurrence is Blocked.
  void tick(std::vector<Schedule> &s, int64_t now_s, bool (*runnable)(const Schedule &), std::vector<Fired> &out,
            bool &changed);
  bool armed() const { return armed_; }

 private:
  bool armed_ = false;
};

// The panel's schedules: at most kMax, ids never reused.
class Plan {
 public:
  static constexpr size_t kMax = 16;
  std::vector<Schedule> items;
  uint32_t next_id = 1;
  // A new schedule (id 0) gets an id. A change of what or when, or an un-pause, starts counting afresh; a one-time
  // schedule is placed again. false: no room (kMax).
  bool upsert(Schedule &s, int64_t now_s);
  bool remove(uint32_t id);
  const Schedule *find(uint32_t id) const;
};

// The schedules file: one line per schedule, then a CRC line. decode() refuses a damaged file and reads version 1
// files (no name, no confirmation: such schedules wait for a confirmation).
std::string encode(const std::vector<Schedule> &s, uint32_t next_id);
bool decode(const std::string &text, std::vector<Schedule> &s, uint32_t &next_id);

// ---- run results: observed runs only, newest last, at most kMax entries
enum class HOut : uint8_t { Done, Stopped, Failed, Unknown, Missed, Skipped, Blocked };
struct Entry {
  int64_t at_s = 0;      // local seconds (0: the clock was not trusted)
  lib::Id recipe;
  std::string name;      // the recipe's name then (one line, at most 96 bytes)
  HOut out = HOut::Done;
  bool scheduled = false;
  bool simulated = false;
  uint16_t count = 1;
};
class History {
 public:
  static constexpr size_t kMax = 200;
  void add(Entry e);
  const std::vector<Entry> &entries() const { return e_; }
  std::string encode() const;
  bool decode(const std::string &text);

 private:
  std::vector<Entry> e_;
};

// For the "last" results the panel keeps at most 3 entries in RAM: the last brew's result, the last scheduled
// outcome and the last missed schedule. Returns `h` with `e` added and every entry dropped that is no longer the
// latest of one of those.
History last_results(const History &h, Entry e);

}  // namespace xbp::sched
