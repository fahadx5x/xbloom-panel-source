#include "xbp/machine_wire.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace xbp::machine {
namespace {
void le16(Bytes &b, uint16_t v) {
  b.push_back((uint8_t)v);
  b.push_back((uint8_t)(v >> 8));
}
void le32(Bytes &b, uint32_t v) {
  for (int k = 0; k < 4; ++k) b.push_back((uint8_t)(v >> (8 * k)));
}
uint32_t rd32(const uint8_t *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }
uint32_t bits(float f) {
  uint32_t u;
  std::memcpy(&u, &f, 4);
  return u;
}
// Nearest, ties to even: the rounding the public references use.
long round_even(double x) { return std::lrint(x); }
}  // namespace

uint16_t crc16_kermit(const uint8_t *d, size_t n) {
  uint16_t c = 0;
  while (n--) {
    c ^= *d++;
    for (int k = 0; k < 8; ++k) c = (c & 1) ? (uint16_t)((c >> 1) ^ 0x8408) : (uint16_t)(c >> 1);
  }
  return c;
}

Bytes frame(uint16_t code, const uint8_t *payload, size_t n, uint8_t dir) {
  Bytes f;
  f.reserve(kFrameMin + n);
  f.push_back(0x58);
  f.push_back(dir);
  f.push_back(0x01);
  le16(f, code);
  le32(f, (uint32_t)(kFrameMin + n));
  f.push_back(0x01);
  if (n) f.insert(f.end(), payload, payload + n);
  le16(f, crc16_kermit(f.data(), f.size()));
  return f;
}
Bytes frame_u32(uint16_t code, std::initializer_list<uint32_t> values, uint8_t dir) {
  Bytes p;
  for (uint32_t v : values) le32(p, v);
  return frame(code, p.data(), p.size(), dir);
}

uint32_t Frame::u32(size_t i) const { return payload.size() >= 4 * (i + 1) ? rd32(payload.data() + 4 * i) : 0; }
float Frame::f32(size_t i) const {
  const uint32_t u = u32(i);
  float f;
  std::memcpy(&f, &u, 4);
  return f;
}

bool parse(const uint8_t *d, size_t n, Frame &out) {
  if (n < kFrameMin || n > kFrameMax || d[0] != 0x58 || (d[1] != kToMachine && d[1] != kFromMachine)) return false;
  if (rd32(d + 5) != n) return false;
  if (crc16_kermit(d, n - 2) != (uint16_t)(d[n - 2] | (d[n - 1] << 8))) return false;
  out.dir = d[1];
  out.code = (uint16_t)(d[3] | (d[4] << 8));
  out.payload.assign(d + 10, d + n - 2);
  return true;
}

uint32_t refusal(const Frame &f) {
  if (f.payload.size() < 16) return 0;
  const uint8_t *p = f.payload.data();
  return ((uint32_t)p[12] << 16) | ((uint32_t)p[13] << 8) | p[14];
}
const char *refusal_text(uint32_t r) {
  if (!r) return nullptr;
  if (r & 0x000040) return "No water";
  if (r & 0x001800) return "Go to the machine's home screen and retry";
  if (r & 0x100000) return "Machine not ready";
  if (r & 0x200000) return "Machine restore after power cut not finished";
  if (r & 0x400000) return "Recipe rejected by the machine";
  return "Machine busy";
}
const char *fault_text(uint16_t c) {
  switch (c) {
    case code::FaultNoWater: return "Out of water";
    case code::FaultNoBeans: return "No beans";
    case code::FaultDoseWater: return "Coffee weight or water error";
    case code::FaultGear: return "Grinder gear error";
    default: return nullptr;
  }
}

bool activity_started(uint32_t a) { return a == 0x22 || a == 0x10 || a == 0x23 || a == 0x3B; }
bool activity_finished(uint32_t a) { return a == 0x24 || a == 0x41; }
int activity_stage(uint32_t a) {
  if (a == 0x22) return 1;
  if (a == 0x23) return 2;
  if (activity_waiting(a)) return 3;
  if (activity_started(a)) return 4;
  return 0;
}
bool activity_waiting(uint32_t a) { return a == 0x0C || a == 0x0F; }

void Assembler::feed(const uint8_t *d, size_t n, const std::function<void(const Frame &)> &on_frame) {
  buf_.insert(buf_.end(), d, d + n);
  size_t i = 0;
  Frame f;
  while (i < buf_.size()) {
    const size_t left = buf_.size() - i;
    const uint8_t *p = buf_.data() + i;
    if (p[0] != 0x58 || (left >= 2 && p[1] != kFromMachine && p[1] != kToMachine)) {
      ++i, ++skipped_;
      continue;
    }
    if (left < 9) break;  // the length is not here yet
    const uint32_t len = rd32(p + 5);
    if (len < kFrameMin || len > kFrameMax) {
      ++i, ++skipped_;
      continue;
    }
    if (left < len) break;  // the rest comes in the next notification
    if (parse(p, len, f)) {
      on_frame(f);
      i += len;
    } else {
      ++i, ++skipped_;  // a damaged frame: look for the next header inside it
    }
  }
  buf_.erase(buf_.begin(), buf_.begin() + (long)i);
  if (buf_.size() > kFrameMax) {  // never grows without bound
    skipped_ += buf_.size();
    buf_.clear();
  }
}

// ---- recipe load ------------------------------------------------------------------------------------------------
bool uses_grinder(const lib::Recipe &r) { return r.has(lib::kGrinderOn) && r.grind > 0 && r.dose_dg > 0; }
uint8_t pattern_wire(uint8_t p) { return p == 1 ? 0 : p == 3 ? 1 : 2; }

namespace {
// Chooses the ratio byte and spreads its integer total over the pours (largest remainder first).
// Adapted from xbloom-py `_gate_consistent_volumes()` (src/xbloom/ble.py), MIT, Copyright (c) 2026 Mansour Alshekhi.
// See THIRD_PARTY_NOTICES.md.
void spread(const std::vector<double> &ml, int dose_g, std::vector<int> &out, int &ratio_byte) {
  double total = 0;
  for (double v : ml) total += v;
  out.assign(ml.size(), 0);
  ratio_byte = 0;
  if (dose_g <= 0 || total <= 0) {
    for (size_t i = 0; i < ml.size(); ++i) out[i] = (int)round_even(ml[i]);
    return;
  }
  const long r0 = round_even(total / dose_g * 10);
  long target = -1;
  // prefer a ratio whose float product is not close to the next whole number, so trunc() is not at its edge
  for (long r : {r0, r0 + 1, r0 - 1, r0 + 2, r0 - 2}) {
    if (r < 1 || r > 255) continue;
    const double prod = (double)((float)r / 10.0f * (float)dose_g);
    if (prod - std::floor(prod) < 0.5) {
      ratio_byte = (int)r;
      target = (long)prod;
      break;
    }
  }
  if (target < 0) {
    ratio_byte = (int)std::min(255L, std::max(1L, r0));
    target = (long)(double)((float)ratio_byte / 10.0f * (float)dose_g);
  }
  std::vector<double> ideal(ml.size());
  long sum = 0;
  for (size_t i = 0; i < ml.size(); ++i) {
    ideal[i] = ml[i] * (double)target / total;
    out[i] = (int)ideal[i];
    sum += out[i];
  }
  std::vector<size_t> order(ml.size());
  for (size_t i = 0; i < order.size(); ++i) order[i] = i;
  std::stable_sort(order.begin(), order.end(),
                   [&](size_t a, size_t b) { return ideal[a] - out[a] > ideal[b] - out[b]; });
  for (size_t k = 0; sum < target && k < order.size(); ++k, ++sum) ++out[order[k]];
}
}  // namespace

LoadPlan plan_load(const lib::Recipe &r) {
  LoadPlan p;
  p.grinder = uses_grinder(r);
  p.dose_g = (int)round_even(r.dose_dg / 10.0);
  std::vector<double> ml;
  for (const lib::Pour &q : r.pours) ml.push_back(q.volume_dml / 10.0);
  spread(ml, p.dose_g, p.wire_ml, p.ratio_byte);

  Bytes parts;
  for (size_t i = 0; i < r.pours.size(); ++i) {
    const lib::Pour &q = r.pours[i];
    const uint8_t temp = (uint8_t)(q.temp_dc / 10), pat = pattern_wire(q.pattern);
    const uint8_t stir = q.flags & (lib::kAgitateBefore | lib::kAgitateAfter);
    int left = p.wire_ml[i];
    do {  // at most 127 ml per block; a 0 ml pour is one empty block
      const int v = std::min(left, 127);
      parts.insert(parts.end(), {(uint8_t)v, temp, pat, stir});
      left -= v;
    } while (left > 0);
    const uint8_t rpm = (i == 0 && p.grinder) ? r.rpm : 0;
    parts.insert(parts.end(), {(uint8_t)(-(int)q.pause_s), 0, rpm, q.flow_d});
  }
  Bytes blob;
  blob.push_back((uint8_t)parts.size());
  blob.insert(blob.end(), parts.begin(), parts.end());
  // grinder off: 0xFE, as xbloom-ble's NO_GRIND_WIRE (verified there on V12.0D.500, B02); the grinder path is unchanged
  blob.push_back(p.grinder ? (uint8_t)std::min<int>(r.grind, 80) : (uint8_t)0xFE);
  blob.push_back((uint8_t)p.ratio_byte);

  p.frames.push_back(frame_u32(code::Handshake, {185, 1}));
  p.frames.push_back(frame_u32(code::BypassDose, {0, 0, (uint32_t)p.dose_g}));
  const bool omni = r.cup == 2;
  p.frames.push_back(frame_u32(code::CupRange, {bits(omni ? 110.f : 200.f), bits(omni ? 90.f : 80.f)}));
  p.frames.push_back(frame(p.grinder ? code::RecipeGrind : code::RecipeNoGrind, blob.data(), blob.size()));
  return p;
}

}  // namespace xbp::machine
