#include "xbp/record_codec.hpp"

#include <cstring>

namespace xbp::lib {
namespace {

struct W {
  std::vector<uint8_t> &o;
  void u8(uint8_t v) { o.push_back(v); }
  void u16(uint16_t v) { u8(v & 0xFF), u8(v >> 8); }
  void u32(uint32_t v) { u16(v & 0xFFFF), u16(v >> 16); }
  void u64(uint64_t v) { u32((uint32_t)v), u32((uint32_t)(v >> 32)); }
  void bytes(const void *p, size_t n) {
    const uint8_t *b = static_cast<const uint8_t *>(p);
    o.insert(o.end(), b, b + n);
  }
  void str8(const std::string &s) { u8((uint8_t)s.size()), bytes(s.data(), s.size()); }
  void str16(const std::string &s) { u16((uint16_t)s.size()), bytes(s.data(), s.size()); }
};

struct R {
  const uint8_t *p;
  size_t n, i = 0;
  bool ok = true;
  bool need(size_t k) {
    if (!ok || n - i < k) ok = false;
    return ok;
  }
  uint8_t u8() { return need(1) ? p[i++] : 0; }
  uint16_t u16() {
    const uint16_t a = u8();
    return a | (uint16_t)(u8() << 8);
  }
  uint32_t u32() {
    const uint32_t a = u16();
    return a | ((uint32_t)u16() << 16);
  }
  uint64_t u64() {
    const uint64_t a = u32();
    return a | ((uint64_t)u32() << 32);
  }
  void bytes(void *d, size_t k) {
    if (need(k)) std::memcpy(d, p + i, k), i += k;
  }
  bool str(std::string &s, size_t len, size_t max) {
    if (len > max || !need(len)) return ok = false;
    s.assign(reinterpret_cast<const char *>(p + i), len);
    i += len;
    if (!valid_utf8(s.data(), s.size())) ok = false;
    return ok;
  }
  bool str8(std::string &s, size_t max) { return str(s, u8(), max); }
  bool str16(std::string &s, size_t max) { return str(s, u16(), max); }
};

}  // namespace

bool valid_utf8(const char *s, size_t n) {
  const uint8_t *p = reinterpret_cast<const uint8_t *>(s);
  for (size_t i = 0; i < n;) {
    const uint8_t c = p[i];
    size_t k;
    uint32_t cp;
    if (c < 0x80) {
      ++i;
      continue;
    } else if ((c >> 5) == 6) k = 2, cp = c & 0x1F;
    else if ((c >> 4) == 14) k = 3, cp = c & 0x0F;
    else if ((c >> 3) == 30) k = 4, cp = c & 0x07;
    else return false;
    if (n - i < k) return false;
    for (size_t j = 1; j < k; ++j) {
      if ((p[i + j] & 0xC0) != 0x80) return false;
      cp = (cp << 6) | (p[i + j] & 0x3F);
    }
    static const uint32_t kMin[] = {0, 0, 0x80, 0x800, 0x10000};
    if (cp < kMin[k] || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return false;
    i += k;
  }
  return true;
}

bool encode(const Recipe &r, std::vector<uint8_t> &out) {
  if (r.name.size() > kNameMaxBytes || r.account_id.size() > kAccountIdMax || r.color_src.size() > kColorSrcMax ||
      r.pours.size() > (size_t)kMaxPours)
    return false;
  for (const Pour &q : r.pours)
    if (q.name.size() > kPourNameMax) return false;
  W w{out};
  w.u8(kRecordVersion);
  w.bytes(r.id.b.data(), 16);
  w.u32(r.revision);
  w.u8((uint8_t)r.origin), w.u8((uint8_t)r.kind), w.u8(r.flags), w.u8(r.legacy_kind);
  w.u32(r.legacy_uid), w.u32(r.base_hash), w.u32(r.last_used), w.u16(r.use_count);
  w.u16(r.dose_dg), w.u8(r.grind), w.u8(r.rpm), w.u8(r.cup), w.u32(r.color);
  w.u64((uint64_t)r.created_ms), w.u32((uint32_t)r.subset_id);
  w.u8(r.subset_type), w.u8(r.is_shortcut), w.u8(r.adapted_model);
  w.u16(r.bypass_temp_dc), w.u16(r.bypass_volume_dml);
  w.str8(r.account_id), w.str8(r.color_src), w.str16(r.name);
  w.u8((uint8_t)r.pours.size());
  for (const Pour &q : r.pours) {
    w.u16(q.volume_dml), w.u16(q.temp_dc), w.u8(q.flow_d), w.u8(q.pattern), w.u8(q.pause_s), w.u8(q.flags);
    w.str8(q.name);
  }
  return true;
}

bool decode(const uint8_t *p, size_t n, Recipe &out) {
  R r{p, n};
  out = Recipe();
  if (r.u8() < 1 || !r.ok) return false;  // version 0 never existed; newer versions only append fields
  r.bytes(out.id.b.data(), 16);
  out.revision = r.u32();
  const uint8_t origin = r.u8(), kind = r.u8();
  if (origin > (uint8_t)Origin::Starter || kind > (uint8_t)Kind::WaterOnly) return false;
  out.origin = (Origin)origin, out.kind = (Kind)kind;
  out.flags = r.u8(), out.legacy_kind = r.u8();
  out.legacy_uid = r.u32(), out.base_hash = r.u32(), out.last_used = r.u32(), out.use_count = r.u16();
  out.dose_dg = r.u16(), out.grind = r.u8(), out.rpm = r.u8(), out.cup = r.u8(), out.color = r.u32();
  out.created_ms = (int64_t)r.u64(), out.subset_id = (int32_t)r.u32();
  out.subset_type = r.u8(), out.is_shortcut = r.u8(), out.adapted_model = r.u8();
  out.bypass_temp_dc = r.u16(), out.bypass_volume_dml = r.u16();
  if (!r.str8(out.account_id, kAccountIdMax) || !r.str8(out.color_src, kColorSrcMax) ||
      !r.str16(out.name, kNameMaxBytes))
    return false;
  const uint8_t np = r.u8();
  if (!r.ok || np > kMaxPours) return false;
  out.pours.resize(np);
  for (Pour &q : out.pours) {
    q.volume_dml = r.u16(), q.temp_dc = r.u16(), q.flow_d = r.u8(), q.pattern = r.u8(), q.pause_s = r.u8();
    q.flags = r.u8();
    if (!r.str8(q.name, kPourNameMax)) return false;
  }
  return r.ok;
}

bool same(const Recipe &a, const Recipe &b) {
  return a.id == b.id && a.revision == b.revision && a.origin == b.origin && a.kind == b.kind &&
         a.flags == b.flags && a.name == b.name && a.account_id == b.account_id && a.color_src == b.color_src &&
         a.color == b.color && a.dose_dg == b.dose_dg && a.grind == b.grind && a.rpm == b.rpm && a.cup == b.cup &&
         a.pours == b.pours && a.last_used == b.last_used && a.use_count == b.use_count &&
         a.created_ms == b.created_ms && a.subset_id == b.subset_id && a.subset_type == b.subset_type &&
         a.is_shortcut == b.is_shortcut && a.adapted_model == b.adapted_model &&
         a.bypass_temp_dc == b.bypass_temp_dc && a.bypass_volume_dml == b.bypass_volume_dml &&
         a.base_hash == b.base_hash && a.legacy_kind == b.legacy_kind && a.legacy_uid == b.legacy_uid;
}

Id derive_id(const void *data, size_t n) {
  const uint8_t *p = static_cast<const uint8_t *>(data);
  uint64_t h1 = 0xcbf29ce484222325ull, h2 = 0x84222325cbf29ce4ull;  // FNV-1a 64, second lane with its own basis
  for (size_t i = 0; i < n; ++i) {
    h1 = (h1 ^ p[i]) * 0x100000001b3ull;
    h2 = (h2 ^ (uint8_t)(p[i] + 0x5B)) * 0x100000001b3ull;
  }
  Id id;
  for (int k = 0; k < 8; ++k) id.b[k] = (uint8_t)(h1 >> (8 * k)), id.b[8 + k] = (uint8_t)(h2 >> (8 * k));
  if (id.empty()) id.b[0] = 1;  // the empty id means "none"
  return id;
}

}  // namespace xbp::lib
