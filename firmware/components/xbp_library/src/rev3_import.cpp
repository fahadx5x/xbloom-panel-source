#include "xbp/rev3_import.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <utility>

#include "xbp/crc32.hpp"
#include "xbp/json_reader.hpp"
#include "xbp/psram_alloc.hpp"
#include "xbp/record_codec.hpp"

namespace xbp::lib {
namespace {

using Tok = JsonReader::Tok;

// One entry as a small tree (an entry is a few hundred bytes); the whole file is never held as a tree.
struct V {
  Tok t = Tok::Null;
  double n = 0;
  std::string s;
  std::vector<std::pair<std::string, V>> obj;
  std::vector<V> arr;
  const V *get(const char *k) const {
    for (const auto &kv : obj)
      if (kv.first == k) return &kv.second;
    return nullptr;
  }
};

bool parse(JsonReader &j, Tok first, V &v, int depth = 0) {
  if (depth > 8) return false;
  v.t = first;
  switch (first) {
    case Tok::Number: v.n = j.num(); return true;
    case Tok::String: v.s = j.str(); return true;
    case Tok::True: case Tok::False: case Tok::Null: return true;
    case Tok::ObjBegin:
      for (;;) {
        Tok t = j.next();
        if (t == Tok::ObjEnd) return true;
        if (t != Tok::Key) return false;
        v.obj.emplace_back(j.str(), V());
        if (!parse(j, j.next(), v.obj.back().second, depth + 1)) return false;
      }
    case Tok::ArrBegin:
      for (;;) {
        Tok t = j.next();
        if (t == Tok::ArrEnd) return true;
        v.arr.emplace_back();
        if (!parse(j, t, v.arr.back(), depth + 1)) return false;
      }
    default: return false;
  }
}

double num(const V *v, double def) {
  if (!v) return def;
  if (v->t == Tok::Number) return v->n;
  if (v->t == Tok::True) return 1;
  if (v->t == Tok::False) return 0;
  return def;
}
bool flag(const V *v, bool def) {
  if (!v) return def;
  if (v->t == Tok::True) return true;
  if (v->t == Tok::False) return false;
  if (v->t == Tok::Number) return v->n != 0;
  return def;
}
std::string text(const V *v) { return v && v->t == Tok::String ? v->s : std::string(); }

// Value in units of 1/scale, rounded to the nearest and clamped; counts any change.
long fixed(double v, double scale, long lo, long hi, int &changed) {
  const double x = v * scale;
  long r = std::lround(x);
  if (std::fabs(x - (double)r) > 1e-6) ++changed;
  if (r < lo) r = lo, ++changed;
  if (r > hi) r = hi, ++changed;
  return r;
}

std::string cut_utf8(std::string s, size_t max) {
  if (s.size() <= max) return s;
  size_t n = max;
  while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80) --n;
  s.resize(n);
  return s;
}

bool convert(const V &e, Recipe &r, Rev3Report &rep) {
  const V *p = e.get("r");
  if (!p || p->t != Tok::ObjBegin) return false;
  r = Recipe();
  int &rd = rep.rounded;
  r.legacy_kind = (uint8_t)fixed(num(p->get("k"), 0), 1, 0, 255, rd);
  r.legacy_uid = (uint32_t)num(p->get("uid"), 0);
  std::string name = text(p->get("fn"));
  if (name.empty()) name = text(p->get("n"));
  if (name.size() > kNameMaxBytes) ++rep.names_cut;
  r.name = cut_utf8(name, kNameMaxBytes);
  r.account_id = cut_utf8(text(p->get("id")), kAccountIdMax);
  r.color_src = cut_utf8(text(p->get("cs")), kColorSrcMax);
  r.color = (uint32_t)num(p->get("col"), 0xC9D5B8) & 0xFFFFFF;
  r.dose_dg = (uint16_t)fixed(num(p->get("dose"), 15), 10, 0, 65535, rd);
  r.grind = (uint8_t)fixed(num(p->get("gs"), 40), 1, 0, 255, rd);
  r.rpm = (uint8_t)fixed(num(p->get("rpm"), 90), 1, 0, 255, rd);
  r.cup = (uint8_t)fixed(num(p->get("cup"), 3), 1, 0, 255, rd);
  const bool grinder = flag(p->get("gon"), true) && r.grind > 0;
  r.set(kGrinderOn, flag(p->get("gon"), true));
  r.kind = grinder ? Kind::Grind : (r.dose_dg > 0 ? Kind::NoGrind : Kind::WaterOnly);
  r.created_ms = (int64_t)num(p->get("ct"), 0);
  r.subset_id = (int32_t)num(p->get("sid"), 0);
  r.subset_type = (uint8_t)fixed(num(p->get("st"), 2), 1, 0, 255, rd);
  r.is_shortcut = (uint8_t)fixed(num(p->get("sc"), 2), 1, 0, 255, rd);
  r.adapted_model = (uint8_t)fixed(num(p->get("am"), 1), 1, 0, 255, rd);
  r.set(kBypass, flag(p->get("bp"), false));
  r.bypass_temp_dc = (uint16_t)fixed(num(p->get("bpt"), 85), 10, 0, 65535, rd);
  r.bypass_volume_dml = (uint16_t)fixed(num(p->get("bpv"), 5), 10, 0, 65535, rd);
  if (const V *ps = p->get("p"); ps && ps->t == Tok::ArrBegin) {
    for (const V &q : ps->arr) {
      if ((int)r.pours.size() >= kMaxPours) {
        ++rd;
        break;
      }
      if (q.t != Tok::ArrBegin) return false;
      auto at = [&](size_t i) { return i < q.arr.size() ? &q.arr[i] : nullptr; };
      Pour o;
      o.volume_dml = (uint16_t)fixed(num(at(0), 0), 10, 0, 65535, rd);
      o.temp_dc = (uint16_t)fixed(num(at(1), 92), 10, 0, 65535, rd);
      o.pattern = (uint8_t)fixed(num(at(2), 2), 1, 0, 255, rd);
      o.flow_d = (uint8_t)fixed(num(at(3), 3.0), 10, 0, 255, rd);
      o.pause_s = (uint8_t)fixed(num(at(4), 0), 1, 0, 255, rd);
      o.flags = (flag(at(5), false) ? kAgitateBefore : 0) | (flag(at(6), false) ? kAgitateAfter : 0);
      o.name = cut_utf8(text(at(7)), kPourNameMax);
      r.pours.push_back(std::move(o));
    }
  }
  // The entry around the recipe (Rev 3 Store::Entry).
  const int src = (int)num(e.get("src"), 0);
  r.set(kFavorite, flag(e.get("fav"), false) || flag(p->get("fav"), false));
  r.revision = (uint32_t)num(e.get("rev"), 1);
  if (!r.revision) r.revision = 1;
  r.last_used = (uint32_t)num(e.get("used"), 0);
  r.set(kDirty, flag(e.get("dirty"), false) || flag(p->get("dirty"), false));
  r.set(kDeleted, flag(e.get("del"), false));
  r.base_hash = (uint32_t)num(e.get("base"), 0);
  if (e.get("conflict")) r.set(kConflict, true), ++rep.conflicts;
  if (r.has(kDeleted)) ++rep.deleted;
  if (src == 1 || r.legacy_kind == 1) r.origin = Origin::Shared;
  else if (r.legacy_kind == 2) r.origin = Origin::Starter;
  else if (!r.account_id.empty()) r.origin = Origin::Account;
  else r.origin = Origin::Created;
  char seed[64];
  const int k = std::snprintf(seed, sizeof seed, "rev3/%lu/%s", (unsigned long)r.legacy_uid, r.account_id.c_str());
  r.id = derive_id(seed, (size_t)k);
  if (r.name.compare(0, 7, "HWTEST ") == 0) ++rep.hwtest;
  return valid_utf8(r.name.data(), r.name.size());
}

}  // namespace

bool import_rev3(const uint8_t *file, size_t n, std::vector<Recipe> &out, Rev3Report &rep) {
  out.clear();
  return import_rev3(file, n, [&out](Recipe &r) { return out.push_back(std::move(r)), true; }, rep);
}

bool import_rev3(const uint8_t *file, size_t n, const std::function<bool(Recipe &)> &sink, Rev3Report &rep) {
  rep = Rev3Report();
  // The CRC line: the last "\n#crc " in the file, 8 hex digits.
  size_t at = std::string::npos;
  for (size_t i = n >= 6 ? n - 6 + 1 : 0; i-- > 0;)
    if (std::memcmp(file + i, "\n#crc ", 6) == 0) {
      at = i;
      break;
    }
  unsigned long want = 0;
  char hex[9] = {};
  if (at == std::string::npos || n - at < 14) return rep.error = "no CRC line", false;
  std::memcpy(hex, file + at + 6, 8);
  char *end = nullptr;
  want = std::strtoul(hex, &end, 16);
  if (end != hex + 8) return rep.error = "unreadable CRC line", false;
  if (crc32(file, at) != (uint32_t)want) return rep.error = "CRC mismatch", false;
  rep.crc_ok = true;

  JsonReader j(reinterpret_cast<const char *>(file), at);
  if (j.next() != Tok::ObjBegin) return rep.error = "not a JSON object", false;
  bool saw_entries = false;
  std::vector<uint32_t, PsramAlloc<uint32_t>> uids;  // a duplicate uid is skipped (none expected)
  for (;;) {
    const Tok t = j.next();
    if (t == Tok::ObjEnd) break;
    if (t != Tok::Key) return rep.error = "bad JSON", false;
    const std::string key = j.str();
    if (key == "schema" || key == "next_uid") {
      if (j.next() != Tok::Number) return rep.error = "bad " + key, false;
      if (key == "schema") rep.schema = (int)j.num();
      else rep.next_uid = (uint32_t)j.num();
      continue;
    }
    if (key != "entries") {
      if (!j.skip_value()) return rep.error = "bad JSON", false;
      continue;
    }
    // Rev 3 writes "schema" first; it is checked before any recipe reaches the sink.
    if (rep.schema != 1) return rep.error = "schema " + std::to_string(rep.schema) + " (expected 1)", false;
    if (j.next() != Tok::ArrBegin) return rep.error = "entries is not a list", false;
    saw_entries = true;
    for (;;) {
      const Tok e = j.next();
      if (e == Tok::ArrEnd) break;
      V v;
      if (!parse(j, e, v)) return rep.error = "bad JSON in entry " + std::to_string(rep.entries + 1), false;
      ++rep.entries;
      Recipe r;
      bool dup = false;
      if (v.t == Tok::ObjBegin && convert(v, r, rep))
        for (uint32_t u : uids) dup = dup || u == r.legacy_uid;
      else dup = true;
      if (dup) {
        ++rep.skipped;
        continue;
      }
      uids.push_back(r.legacy_uid);
      if (!sink(r)) return rep.error = "the store refused recipe " + std::to_string(rep.entries), false;
      ++rep.imported;
    }
  }
  if (j.next() != Tok::End) return rep.error = "data after the JSON", false;
  if (!saw_entries) return rep.error = "no entries", false;
  return true;
}

}  // namespace xbp::lib
