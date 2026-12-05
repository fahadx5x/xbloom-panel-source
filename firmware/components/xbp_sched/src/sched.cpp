#include "xbp/sched.hpp"

#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "xbp/crc32.hpp"

namespace xbp::sched {

int64_t days_from_civil(int y, int m, int d) {  // proleptic Gregorian (H. Hinnant's algorithm)
  y -= m <= 2;
  const int64_t era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = (unsigned)(y - era * 400);
  const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + (int64_t)doe - 719468;
}
int64_t day_of(int64_t s) { return s >= 0 ? s / 86400 : -((-s + 86399) / 86400); }
int weekday_sat0(int64_t day) { return (int)(((day % 7) + 7 + 5) % 7); }  // 1970-01-01 was a Thursday

namespace {
int64_t target_of(const Schedule &s, int64_t day) { return day * 1440 + s.hh * 60 + s.mm; }
}  // namespace

int64_t fire_s(const Schedule &s, int64_t target_min) { return target_min * 60 - (s.ready ? (int64_t)s.dur_s : 0); }
bool occurs_on(const Schedule &s, int64_t day) {
  return s.days == 0 ? day == s.once_day : ((s.days >> weekday_sat0(day)) & 1) != 0;
}
Next next_of(const Schedule &s, int64_t now_s) {
  Next n;
  if (s.paused || now_s < 0) return n;
  if (s.first_s < 0 || (s.days == 0 && s.once_day < 0)) {  // not placed yet: as it will be at the first trusted tick
    Schedule t = s;
    if (t.first_s < 0) t.first_s = now_s;
    if (t.days == 0 && t.once_day < 0) place_once(t, now_s);
    return next_of(t, now_s);
  }
  const int64_t today = day_of(now_s);
  for (int64_t d = today - 1; d <= today + 8; ++d) {
    if (!occurs_on(s, d)) continue;
    const int64_t t = target_of(s, d), f = fire_s(s, t);
    if (t <= s.last_target || f < s.first_s || f + Engine::kGraceS < now_s) continue;
    n.valid = true;
    n.fire_s = f;
    n.target_min = t;
    n.skipped = s.skip_next;
    return n;
  }
  return n;
}
void place_once(Schedule &s, int64_t now_s) {
  int64_t d = day_of(now_s);
  if (fire_s(s, target_of(s, d)) <= now_s) ++d;
  s.once_day = (int32_t)d;
}
void restart_counting(Schedule &s, int64_t now_s) {
  s.first_s = now_s < 0 ? -1 : now_s;
  if (s.days == 0) s.once_day = -1;
  if (s.days == 0 && now_s >= 0) place_once(s, now_s);
}

uint32_t content_hash(const Schedule &s) {
  uint32_t h = 2166136261u;
  auto mix = [&](const void *p, size_t n) {
    for (size_t i = 0; i < n; ++i) h = (h ^ ((const uint8_t *)p)[i]) * 16777619u;
  };
  const uint8_t f[] = {s.hh, s.mm, s.days, s.ready, s.paused, s.skip_next, s.acked, s.autorun};
  mix(f, sizeof f);
  mix(s.recipe.b.data(), s.recipe.b.size());
  mix(&s.once_day, sizeof s.once_day);
  mix(&s.ack_rev, sizeof s.ack_rev);
  mix(&s.ack_dose_dg, sizeof s.ack_dose_dg);
  mix(s.name.data(), s.name.size());
  return h;
}
void bump_revs(std::vector<Schedule> &items, std::vector<std::pair<uint32_t, uint32_t>> &seen) {
  std::vector<std::pair<uint32_t, uint32_t>> now;
  now.reserve(items.size());
  for (Schedule &s : items) {
    const uint32_t h = content_hash(s);
    auto it = std::find_if(seen.begin(), seen.end(), [&](const auto &p) { return p.first == s.id; });
    if (it == seen.end()) {
      if (s.rev == 0) s.rev = 1;  // new (or from a file before revisions)
    } else if (it->second != h) {
      ++s.rev;
    }
    now.push_back({s.id, h});
  }
  seen.swap(now);
}

bool Plan::upsert(Schedule &s, int64_t now_s) {
  if (s.id == 0) {
    if (items.size() >= kMax) return false;
    s.id = next_id++;
    s.last_target = -1;
    s.armed_target = -1, s.last_why = 0;  // armed only by arm_next() after the save
    restart_counting(s, now_s);
    items.push_back(s);
    return true;
  }
  for (Schedule &x : items) {
    if (x.id != s.id) continue;
    const bool when = x.recipe != s.recipe || x.hh != s.hh || x.mm != s.mm || x.days != s.days || x.ready != s.ready ||
                      (x.paused && !s.paused);
    x.recipe = s.recipe, x.hh = s.hh, x.mm = s.mm, x.days = s.days, x.ready = s.ready, x.paused = s.paused;
    x.skip_next = s.skip_next, x.dur_s = s.dur_s, x.name = s.name;
    x.acked = s.acked, x.ack_rev = s.ack_rev, x.ack_dose_dg = s.ack_dose_dg;
    if (when || x.autorun != s.autorun || x.paused) x.armed_target = -1;  // ADR-030: a change disarms; arm again
    x.autorun = s.autorun;
    if (when) restart_counting(x, now_s);
    s = x;
    return true;
  }
  return false;
}
bool Plan::remove(uint32_t id) {
  for (auto it = items.begin(); it != items.end(); ++it)
    if (it->id == id) {
      items.erase(it);
      return true;
    }
  return false;
}
const Schedule *Plan::find(uint32_t id) const {
  for (const Schedule &x : items)
    if (x.id == id) return &x;
  return nullptr;
}

void Engine::tick(std::vector<Schedule> &s, int64_t now_s, bool (*runnable)(const Schedule &), std::vector<Fired> &out,
                  bool &changed) {
  changed = false;
  armed_ = now_s >= 0;
  if (!armed_) return;
  const int64_t today = day_of(now_s);
  bool due_given = false;
  for (auto it = s.begin(); it != s.end();) {
    Schedule &x = *it;
    bool done = false;
    if (x.first_s < 0 || (x.days == 0 && x.once_day < 0)) {  // made without a trusted clock: counts from now
      if (x.first_s < 0) x.first_s = now_s;
      if (x.days == 0 && x.once_day < 0) place_once(x, now_s);
      changed = true;
    }
    if (!x.paused) {
      int64_t from = std::max(day_of(x.first_s) - 1, today - kMaxGapDays);
      if (x.last_target >= 0) from = std::max(from, x.last_target / 1440 - 1);
      uint16_t missed = 0;
      int64_t last_missed = -1, cur = -1;
      for (int64_t d = from; d <= today + 1; ++d) {
        if (!occurs_on(x, d)) continue;
        const int64_t t = target_of(x, d), f = fire_s(x, t);
        if (t <= x.last_target || f < x.first_s) continue;
        if (f > now_s) break;  // still ahead (occurrences come in order)
        if (now_s - f > kGraceS) {  // its window has passed unhandled: never run late
          if (missed < 0xFFFF) ++missed;
          last_missed = t;
          continue;
        }
        cur = t;
        break;
      }
      if (missed) {
        Fired f;
        f.sid = x.id, f.recipe = x.recipe, f.target_min = last_missed, f.out = Out::Missed, f.count = missed;
        out.push_back(f);
        x.last_target = last_missed;
        changed = true;
        if (x.days == 0) done = true;
      }
      if (cur >= 0 && !done && !due_given) {
        Fired f;
        f.sid = x.id, f.recipe = x.recipe, f.target_min = cur;
        f.autorun = x.autorun, f.armed_target = x.armed_target;
        f.out = x.skip_next ? Out::Skipped : (runnable && !runnable(x)) ? Out::Blocked : Out::Due;
        x.skip_next = false;
        x.last_target = cur;
        changed = true;
        if (f.out == Out::Due) due_given = true;
        out.push_back(f);
        if (x.days == 0) done = true;
      }
    }
    if (done) it = s.erase(it);
    else ++it;
  }
}

// ---- files
namespace {
void hex_id(const lib::Id &id, char *b) {
  for (int i = 0; i < 16; ++i) snprintf(b + 2 * i, 3, "%02x", id.b[(size_t)i]);
}
bool parse_id(const char *h, lib::Id &id) {
  if (strlen(h) != 32) return false;
  for (int i = 0; i < 16; ++i) {
    unsigned v;
    if (sscanf(h + 2 * i, "%2x", &v) != 1) return false;
    id.b[(size_t)i] = (uint8_t)v;
  }
  return true;
}
std::string with_crc(const std::string &body) {
  char t[24];
  snprintf(t, sizeof t, "#crc %08" PRIx32 "\n", crc32(body.data(), body.size()));
  return body + t;
}
bool split_crc(const std::string &file, std::string &body) {
  const size_t at = file.rfind("#crc ");
  if (at == std::string::npos) return false;
  unsigned long want = 0;
  if (sscanf(file.c_str() + at + 5, "%8lx", &want) != 1) return false;
  body = file.substr(0, at);
  return crc32(body.data(), body.size()) == (uint32_t)want;
}
std::vector<std::string> lines_of(const std::string &body) {
  std::vector<std::string> v;
  size_t at = 0;
  while (at < body.size()) {
    size_t e = body.find('\n', at);
    if (e == std::string::npos) e = body.size();
    v.push_back(body.substr(at, e - at));
    at = e + 1;
  }
  return v;
}
}  // namespace

std::string encode(const std::vector<Schedule> &s, uint32_t next_id) {
  char b[256];
  snprintf(b, sizeof b, "xbpn-sched 4 %u\n", (unsigned)next_id);
  std::string body = b;
  for (const Schedule &x : s) {
    char id[33];
    hex_id(x.recipe, id);
    snprintf(b, sizeof b, "s %u %s %u %u %u %d %d %d %d %u %lld %lld %d %u %u %u %d %lld %u|", (unsigned)x.id, id, x.hh,
             x.mm, x.days, x.ready, x.paused, x.skip_next, (int)x.once_day, (unsigned)x.dur_s, (long long)x.last_target,
             (long long)x.first_s, x.acked, (unsigned)x.ack_rev, (unsigned)x.ack_dose_dg, (unsigned)x.rev, x.autorun,
             (long long)x.armed_target, (unsigned)x.last_why);
    body += b;
    body += x.name;
    body += '\n';
  }
  return with_crc(body);
}
bool decode(const std::string &text, std::vector<Schedule> &s, uint32_t &next_id) {
  std::string body;
  if (!split_crc(text, body)) return false;
  const auto ls = lines_of(body);
  unsigned nid = 0, ver = 0;
  if (ls.empty() || sscanf(ls[0].c_str(), "xbpn-sched %u %u", &ver, &nid) != 2 || ver < 1 || ver > 4) return false;
  std::vector<Schedule> v;
  for (size_t i = 1; i < ls.size(); ++i) {
    Schedule x;
    unsigned id, hh, mm, days, dur;
    int ready, paused, skip, once;
    long long last, first;
    char h[40];
    if (sscanf(ls[i].c_str(), "s %u %39s %u %u %u %d %d %d %d %u %lld %lld", &id, h, &hh, &mm, &days, &ready, &paused,
               &skip, &once, &dur, &last, &first) != 12)
      return false;
    if (!parse_id(h, x.recipe) || hh > 23 || mm > 59 || days > 127) return false;
    if (ver >= 2) {  // the confirmation, then the name after "|"
      const size_t bar = ls[i].find('|');
      int acked = 0;
      unsigned rev = 0, dose = 0;
      if (bar == std::string::npos) return false;
      const std::string head = ls[i].substr(0, bar);
      int n = 0;
      for (size_t k = 0, f = 0; k < head.size(); ++k)
        if (head[k] == ' ' && ++f == 13) n = (int)k + 1;
      unsigned srev = 0, why = 0;
      int autorun = 0;
      long long armed = -1;
      const int want = ver >= 4 ? 7 : ver >= 3 ? 4 : 3;  // files before version 4: alert only, never armed
      if (!n || sscanf(head.c_str() + n, "%d %u %u %u %d %lld %u", &acked, &rev, &dose, &srev, &autorun, &armed, &why) !=
                    want)
        return false;
      x.acked = acked, x.ack_rev = rev, x.ack_dose_dg = (uint16_t)dose, x.rev = srev;
      x.autorun = ver >= 4 && autorun, x.armed_target = ver >= 4 ? armed : -1, x.last_why = (uint8_t)why;
      x.name = ls[i].substr(bar + 1);
    }
    x.id = id, x.hh = (uint8_t)hh, x.mm = (uint8_t)mm, x.days = (uint8_t)days, x.ready = ready, x.paused = paused;
    x.skip_next = skip, x.once_day = once, x.dur_s = dur, x.last_target = last, x.first_s = first;
    v.push_back(x);
  }
  s.swap(v);
  next_id = nid;
  return true;
}

// ---- history
void History::add(Entry e) {
  std::string &n = e.name;
  for (char &c : n)
    if (c == '\n' || c == '\r' || c == '|') c = ' ';
  if (n.size() > 96) {  // cut on a UTF-8 boundary
    size_t k = 96;
    while (k > 0 && ((uint8_t)n[k] & 0xC0) == 0x80) --k;
    n.resize(k);
  }
  e_.push_back(std::move(e));
  if (e_.size() > kMax) e_.erase(e_.begin(), e_.begin() + (long)(e_.size() - kMax));
}
std::string History::encode() const {
  std::string body = "xbpn-history 1\n";
  for (const Entry &x : e_) {
    char id[33], b[96];
    hex_id(x.recipe, id);
    snprintf(b, sizeof b, "%lld|%u|%d|%d|%u|%s|", (long long)x.at_s, (unsigned)x.out, x.scheduled, x.simulated,
             (unsigned)x.count, id);
    body += b;
    body += x.name;
    body += '\n';
  }
  return with_crc(body);
}
bool History::decode(const std::string &text) {
  std::string body;
  if (!split_crc(text, body)) return false;
  const auto ls = lines_of(body);
  if (ls.empty() || ls[0] != "xbpn-history 1") return false;
  std::vector<Entry> v;
  for (size_t i = 1; i < ls.size(); ++i) {
    Entry e;
    long long at;
    unsigned out, count;
    int sch, sim;
    char h[40];
    int used = 0;
    if (sscanf(ls[i].c_str(), "%lld|%u|%d|%d|%u|%32[0-9a-f]|%n", &at, &out, &sch, &sim, &count, h, &used) != 6 || !used ||
        out > (unsigned)HOut::Blocked || !parse_id(h, e.recipe))
      return false;
    e.at_s = at, e.out = (HOut)out, e.scheduled = sch, e.simulated = sim, e.count = (uint16_t)count;
    e.name = ls[i].substr((size_t)used);
    v.push_back(std::move(e));
  }
  e_.swap(v);
  return true;
}
namespace {
unsigned result_roles(const Entry &e) {
  const bool brew = e.out == HOut::Done || e.out == HOut::Stopped || e.out == HOut::Failed || e.out == HOut::Unknown;
  return (brew ? 1u : 0u) | (e.scheduled && e.out != HOut::Missed ? 2u : 0u) | (e.out == HOut::Missed ? 4u : 0u);
}
}  // namespace
History last_results(const History &h, Entry e) {
  std::vector<Entry> keep;  // newest first: the new entry, then each older one still the latest of a role
  unsigned have = result_roles(e);
  keep.push_back(std::move(e));
  for (auto it = h.entries().rbegin(); it != h.entries().rend(); ++it) {
    const unsigned r = result_roles(*it) & ~have;
    if (r) keep.push_back(*it), have |= r;
  }
  History out;
  for (auto it = keep.rbegin(); it != keep.rend(); ++it) out.add(*it);  // oldest first
  return out;
}

}  // namespace xbp::sched
