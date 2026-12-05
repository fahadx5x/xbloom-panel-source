// N2 demo data: the same visible library and schedules as the Rev 3 design review (its deterministic demo set),
// so screens can be compared one to one. Recipe names are kept as written; emoji (EMOJI-01) arrive in N3.
#pragma once
#include <cstdint>

namespace xbp::ui::demo {

enum Cup : uint8_t { Omni, XPod, Other };

struct Recipe {
  const char *name;
  uint32_t color;
  Cup cup;
  uint8_t pours;
  uint16_t water_ml;
  uint8_t dose_g;
  uint8_t ratio;
  bool favorite, shared;
};

struct Schedule {
  uint8_t hh, mm;
  int recipe;          // index into recipes()
  const char *name;    // optional schedule name, else the recipe's
  const char *days_ar, *days_en;
  bool ready_mode;     // Ready by, else Start at
  bool paused;
  const char *when_ar, *when_en;
};

int recipe_count();
const Recipe &recipe(int i);
int schedule_count();
const Schedule &schedule(int i);
const char *cup_name(Cup c);

}  // namespace xbp::ui::demo
