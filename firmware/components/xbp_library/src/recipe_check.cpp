#include "xbp/recipe_check.hpp"

namespace xbp::lib {

const char *problem_name(Problem p) {
  switch (p) {
    case Problem::None: return "none";
    case Problem::NameMissing: return "name missing";
    case Problem::NameTooLong: return "name too long";
    case Problem::Pours: return "1-9 pours";
    case Problem::Cup: return "bad cup";
    case Problem::DoseMissing: return "dose missing";
    case Problem::DoseCup: return "dose out of range for cup";
    case Problem::Grind: return "grind 1-80";
    case Problem::Rpm: return "rpm 60-120";
    case Problem::Volume: return "pour 0-240 ml";
    case Problem::Temp: return "temperature 20-98 C";
    case Problem::Flow: return "flow 3.0-3.5";
    case Problem::Pause: return "pause 0-59 s";
    case Problem::Pattern: return "bad pattern";
    case Problem::NoWater: return "no water";
    case Problem::Ratio: return "ratio 1:5 - 1:25";
  }
  return "?";
}

void dose_range(uint8_t cup, uint16_t &lo, uint16_t &hi) {
  switch (cup) {
    case 1: lo = hi = 150; break;        // xPod
    case 2: lo = 50, hi = 180; break;    // Omni dripper
    case 4: lo = 10, hi = 50; break;     // tea
    default: lo = 50, hi = 250; break;   // other
  }
}

Problem check(const Recipe &r) {
  bool blank = true;
  for (char c : r.name) blank = blank && (c == ' ' || c == '\t' || c == '\n');
  if (blank) return Problem::NameMissing;
  if (r.name.size() > kNameMaxBytes) return Problem::NameTooLong;
  if (r.pours.empty() || r.pours.size() > (size_t)kMaxPours) return Problem::Pours;
  if (r.cup < 1 || r.cup > 4) return Problem::Cup;
  const bool water_only = is_water_only(r);
  if (!water_only) {
    if (r.dose_dg == 0) return Problem::DoseMissing;
    uint16_t lo, hi;
    dose_range(r.cup, lo, hi);
    if (r.dose_dg < lo || r.dose_dg > hi) return Problem::DoseCup;
  }
  if (r.has(kGrinderOn)) {
    if (r.grind < 1 || r.grind > 80) return Problem::Grind;
    if (r.rpm < 60 || r.rpm > 120) return Problem::Rpm;
  }
  for (const Pour &p : r.pours) {
    if (p.volume_dml > 2400) return Problem::Volume;
    if (p.temp_dc < 200 || p.temp_dc > 980) return Problem::Temp;
    if (p.flow_d < 30 || p.flow_d > 35) return Problem::Flow;
    if (p.pause_s > 59) return Problem::Pause;
    if (p.pattern < 1 || p.pattern > 3) return Problem::Pattern;
  }
  const uint32_t w = r.water_dml();
  if (w == 0) return Problem::NoWater;
  if (!water_only && (w < 5u * r.dose_dg || w > 25u * r.dose_dg)) return Problem::Ratio;
  return Problem::None;
}

}  // namespace xbp::lib
