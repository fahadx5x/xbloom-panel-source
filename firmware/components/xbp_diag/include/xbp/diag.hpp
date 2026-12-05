// N1 diagnosis: test patterns, a scroll-and-tap test, a measurement report every 2 s and a serial console
// (TEST_PLAN.md N1-HW). Display settings chosen on the console are kept in RTC memory across a software restart only:
// nothing is written to flash, so NVS and the user's LittleFS data are never touched.
#pragma once
#include "esp_err.h"
#include "xbp/display.hpp"

namespace xbp::diag {

// The display profile to start with: the one chosen on the console before a software restart, else ladder A0.
display::Profile boot_profile();
// Builds the pattern screen, starts the console and report task, and turns the backlight on after the first frame.
esp_err_t start();
// B3: commands handled elsewhere (the plan service in main); the handler returns false for lines it does not know.
void set_extension(bool (*handler)(const char *line));

}  // namespace xbp::diag
