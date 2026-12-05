// CrowPanel Advance 4.3" board layer (HARDWARE.md). Hardware versions V1.1, V1.2 and V1.3 only (V1.0 has a different
// backlight and is not supported).
//
// One I2C bus (SDA 15, SCL 16, 400 kHz) carries the GT911 touch controller (0x5D) and the board's helper
// microcontroller STC8H1K28 (0x30), which drives the backlight: 0 = brightest ... 245 = off; 250 = wake the touch
// controller. GPIO 1 low for 120 ms resets the touch controller's power-up.
#pragma once
#include <cstdint>

#include "driver/i2c_master.h"
#include "esp_err.h"

namespace xbp::board {

struct Status {
  bool helper = false;  // 0x30 answered
  bool touch = false;   // 0x5D answered
  int wake_tries = 0;
};

// Brings up the I2C bus, wakes the touch controller and leaves the backlight OFF, so the panel never shows an
// uninitialized frame buffer. Call backlight() after the first frame is on the screen.
esp_err_t init(Status *out);
i2c_master_bus_handle_t i2c_bus();

// 0 = off, 100 = brightest. Mapped linearly onto the helper's 245..0 scale (linearity not yet measured).
esp_err_t backlight(int percent);
int backlight_now();

}  // namespace xbp::board
