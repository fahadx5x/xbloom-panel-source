// GT911 touch input (ARCHITECTURE.md §6, ADR-007).
//
// The controller is read by its own task (core 0, every 10 ms), never by the LVGL task: an I2C read can then never
// delay a frame, and a slow frame can never delay noticing a touch. LVGL's input device only copies the latest
// point. Coordinates are the controller's own, which match the screen 1:1 on this board.
#pragma once
#include <cstdint>

#include "driver/i2c_master.h"
#include "esp_err.h"
#include "lvgl.h"

namespace xbp::touch {

esp_err_t start(i2c_master_bus_handle_t bus, lv_display_t *disp);
lv_indev_t *indev();

struct Counters {
  uint32_t reads = 0, read_errors = 0, presses = 0;
  uint32_t read_us_max = 0;  // longest single controller read
};
Counters counters();

}  // namespace xbp::touch
