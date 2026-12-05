#include "xbp/sched_auto.hpp"

#include <cinttypes>
#include <cstdio>
#include <cstring>

#include "xbp/crc32.hpp"

namespace xbp::sched {

const char *auto_why_name(AutoWhy w) {
  switch (w) {
    case AutoWhy::None: return "none";
    case AutoWhy::Started: return "started";
    case AutoWhy::Off: return "auto_off";
    case AutoWhy::NotArmed: return "not_armed";
    case AutoWhy::Clock: return "clock_not_synced";
    case AutoWhy::NoMachine: return "no_machine";
    case AutoWhy::Busy: return "busy";
    case AutoWhy::Unknown: return "unknown_state";
    case AutoWhy::Pending: return "attempt_open";
    case AutoWhy::Storage: return "storage";
    case AutoWhy::LoadFailed: return "load_failed";
    case AutoWhy::NotLoaded: return "not_loaded";
    case AutoWhy::StartRefused: return "start_refused";
    case AutoWhy::Interrupted: return "interrupted";
    case AutoWhy::RealLocked: return "real_auto_locked";
  }
  return "?";
}

AutoWhy auto_gate(const AutoCheck &c) {
  if (!c.global_on) return AutoWhy::Off;
  if (!c.autorun || !c.armed) return AutoWhy::NotArmed;
  if (!c.clock_synced) return AutoWhy::Clock;
  if (!c.machine_chosen) return AutoWhy::NoMachine;
  if (!c.real_allowed) return AutoWhy::RealLocked;
  if (c.unknown) return AutoWhy::Unknown;
  if (c.attempt_open) return AutoWhy::Pending;
  if (c.busy) return AutoWhy::Busy;
  return AutoWhy::None;
}

std::string encode_attempt(const Attempt &a) {
  char b[160];
  int n = snprintf(b, sizeof b, "xbpn-auto 1 %u %lld %u %u ", (unsigned)a.sid, (long long)a.target_min, (unsigned)a.phase,
                   (unsigned)a.why);
  for (uint8_t x : a.recipe.b) n += snprintf(b + n, sizeof b - (size_t)n, "%02x", x);
  b[n++] = '\n';
  b[n] = 0;
  std::string body(b);
  char t[24];
  snprintf(t, sizeof t, "#crc %08" PRIx32 "\n", crc32(body.data(), body.size()));
  return body + t;
}
bool decode_attempt(const std::string &text, Attempt &a) {
  const size_t at = text.rfind("#crc ");
  if (at == std::string::npos) return false;
  unsigned long want = 0;
  if (sscanf(text.c_str() + at + 5, "%8lx", &want) != 1) return false;
  const std::string body = text.substr(0, at);
  if (crc32(body.data(), body.size()) != (uint32_t)want) return false;
  unsigned ver, sid, phase, why;
  long long target;
  char h[40] = {};
  if (sscanf(body.c_str(), "xbpn-auto %u %u %lld %u %u %39s", &ver, &sid, &target, &phase, &why, h) != 6 || ver != 1 ||
      phase > 3 || why > (unsigned)AutoWhy::RealLocked || strlen(h) != 32)
    return false;
  Attempt x;
  for (int i = 0; i < 16; ++i) {
    unsigned v;
    if (sscanf(h + 2 * i, "%2x", &v) != 1) return false;
    x.recipe.b[(size_t)i] = (uint8_t)v;
  }
  x.sid = sid, x.target_min = target, x.phase = (uint8_t)phase, x.why = (AutoWhy)why;
  a = x;
  return true;
}
bool close_at_boot(Attempt &a, HOut &out) {
  if (a.phase != 1 && a.phase != 2) return false;
  out = a.phase == 1 ? HOut::Blocked : HOut::Unknown;
  a.phase = 3;
  a.why = AutoWhy::Interrupted;
  return true;
}

bool arm_next(Schedule &s, int64_t now_s) {
  if (now_s < 0 || !s.autorun || s.paused) return s.armed_target = -1, false;
  const Next n = next_of(s, now_s);
  s.armed_target = n.valid && !n.skipped ? n.target_min : -1;
  s.last_why = 0;
  return s.armed_target >= 0;
}
bool armed_for_next(const Schedule &s, int64_t now_s) {
  if (!s.autorun || s.armed_target < 0 || s.paused || now_s < 0) return false;
  const Next n = next_of(s, now_s);
  return n.valid && !n.skipped && n.target_min == s.armed_target;
}

AutoWhy AutoDriver::due(Schedule &s, int64_t target_min, int64_t now_ms, const Env &e) {
  AutoCheck c = e.check ? e.check(s) : AutoCheck();
  c.autorun = s.autorun;
  c.armed = s.armed_target >= 0 && s.armed_target == target_min;
  c.attempt_open = c.attempt_open || open();
  s.armed_target = -1;  // one confirmation, one occurrence: used up whatever happens now
  AutoWhy w = auto_gate(c);
  if (w == AutoWhy::None && a_.phase != 0 && a_.sid == s.id && a_.target_min == target_min) w = AutoWhy::Interrupted;
  if (w == AutoWhy::None) {
    Attempt a;
    a.sid = s.id, a.target_min = target_min, a.phase = 1, a.recipe = s.recipe;
    if (!e.save || !e.save(a)) {
      w = AutoWhy::Storage;  // not saved: nothing is sent
    } else {
      a_ = a, t0_ = now_ms;
      const char *why = e.open_brew ? e.open_brew(s.recipe) : "no brew page";
      if (why) {
        w = AutoWhy::LoadFailed;
        finished(w, e);
      }
    }
  }
  s.last_why = (uint8_t)(w == AutoWhy::None ? AutoWhy::None : w);
  return w;
}
bool AutoDriver::before_start(const AutoCheck &gate, const Env &e, AutoWhy &why) {
  why = AutoWhy::None;
  if (a_.phase != 1) return why = AutoWhy::Pending, false;  // Start at most once per attempt
  AutoCheck c = gate;
  c.autorun = c.armed = true, c.attempt_open = false, c.busy = false;  // the attempt itself holds the machine now
  why = auto_gate(c);
  if (why != AutoWhy::None) return finished(why, e), false;
  Attempt a = a_;
  a.phase = 2;
  if (!e.save || !e.save(a)) return why = AutoWhy::Storage, finished(why, e), false;
  a_ = a;
  return true;
}
void AutoDriver::finished(AutoWhy why, const Env &e) {
  if (a_.phase == 0 || a_.phase == 3) return;
  a_.phase = 3;
  a_.why = why;
  if (e.save) e.save(a_);
}

bool auto_switch_from_file(bool read_ok, const std::string &text) { return read_ok && !text.empty() && text[0] == '1'; }

}  // namespace xbp::sched
