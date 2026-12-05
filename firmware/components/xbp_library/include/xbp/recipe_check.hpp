// What a recipe needs before it can be saved from the editor (N3 W2). The rules are Rev 3's (its editor and the
// machine's limits from xbloom-py's spec, as Rev 3 checked them): facts, re-entered here. Portable, host-tested.
#pragma once
#include <cstdint>

#include "xbp/recipe.hpp"

namespace xbp::lib {

enum class Problem : uint8_t {
  None,
  NameMissing,   // the name is empty (or only spaces)
  NameTooLong,   // more than kNameMaxBytes
  Pours,         // 1..9 pours
  Cup,           // cup 1..4
  DoseMissing,   // a coffee recipe with no coffee weight chosen
  DoseCup,       // the coffee weight does not fit the cup
  Grind,         // grinder on: grind 1..80
  Rpm,           // grinder on: 60..120
  Volume,        // a pour of 0..240 ml
  Temp,          // 20..98 °C
  Flow,          // 3.0..3.5 ml/s
  Pause,         // 0..59 s
  Pattern,       // 1 centred, 2 spiral, 3 circular
  NoWater,       // the pours add up to no water
  Ratio,         // water : coffee between 5 and 25
};
const char *problem_name(Problem p);

// The coffee weight a cup takes, in 0.1 g: xPod 15 g; Omni 5-18 g; Other 5-25 g; Tea 1-5 g.
void dose_range(uint8_t cup, uint16_t &lo_dg, uint16_t &hi_dg);

// A water-only recipe: no coffee and no grinding (Rev 3: grinder off and no coffee weight).
inline bool is_water_only(const Recipe &r) { return !r.has(kGrinderOn) && r.dose_dg == 0; }

// The kind the list and the recipe screen show, from the editor's values.
inline Kind kind_of(const Recipe &r) {
  return r.has(kGrinderOn) ? Kind::Grind : (r.dose_dg > 0 ? Kind::NoGrind : Kind::WaterOnly);
}

// The first problem found, in the order the editor reports them; None if the recipe can be saved.
Problem check(const Recipe &r);

}  // namespace xbp::lib
