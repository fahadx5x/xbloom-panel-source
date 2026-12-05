// RGB display driver and LVGL display glue (ARCHITECTURE.md §5, ADR-003, ADR-004).
//
// Panel: ST7265-class 800x480 RGB565 parallel panel, 16 data lines, timings from Elecrow (pulse 4, back porch 8,
// front porch 8, both directions). Frame buffers live in PSRAM; the LCD peripheral reads them through bounce
// buffers in internal RAM, refilled by the RGB interrupt.
//
// Everything that can be argued about is in Profile, so one setting at a time can be compared on hardware without
// rebuilding (diag console "prof ...", kept across a software restart only, never written to flash).
#pragma once
#include <cstdint>

#include "esp_err.h"
#include "lvgl.h"
#include "xbp/histogram.hpp"

namespace xbp::display {

// When LVGL may draw into the previous frame buffer again (ADR-013).
enum class Sync : uint8_t {
  Vsync = 0,             // after the next VSYNC event (N1/N2rc1 behaviour; unsafe with bounce buffers)
  FrameBufComplete = 1,  // after the driver has finished reading the previous buffer (on_frame_buf_complete)
};

enum class Render : uint8_t {
  Direct2 = 0,   // two PSRAM frame buffers, LVGL draws straight into the back buffer (Elecrow's recommended mode)
  Partial1 = 1,  // one PSRAM frame buffer, LVGL draws into two small internal-RAM buffers, flush copies them in
  Partial2Removed = 2,  // N3 trial "internal strips + DMA" (rejected, ADR-016); the value stays unused
  // N3 (A5): Direct2 with a third PSRAM frame buffer. LVGL starts the next frame as soon as one is handed over,
  // instead of waiting for the shown buffer to be released, so a frame slightly over one refresh period no longer
  // costs two periods.
  Direct3 = 3,
};

struct Profile {
  uint32_t pclk_hz = 15'000'000;
  uint8_t pclk_idle_high = 1;
  uint16_t bounce_lines = 10;  // must divide 480 into an even count of chunks: 10, 20, 24, 30, 40, 48, 60, 80, 120
  Render render = Render::Direct2;
  uint8_t isr_core = 1;          // the core that runs the RGB interrupt (the bounce-buffer refill)
  uint16_t refr_period_ms = 33;  // LVGL's display refresh timer
  uint16_t partial_lines = 24;   // Partial1 only: height of each internal draw buffer (2 x 38.4 KB)
  Sync sync = Sync::FrameBufComplete;  // every profile (ADR-013); "prof sync 0" reproduces the flicker for comparison
};

// A0..A5: the comparison ladder for the first hardware trial, one change per step (TEST_PLAN.md N1-HW).
Profile ladder(int step);
// The default: A5 since N3 (2026-11-19): A4's timing, chosen on the panel 2026-11-18 (39 fps, no lines or tearing),
// plus a third frame buffer, measured against A4 on the same content and motion (ADR-016).
constexpr int kDefaultStep = 5;
const char *describe(const Profile &p, char *buf, int len);
bool valid(const Profile &p);

// Creates the panel, the LVGL display and the LVGL task (core 1). lv_init() must have run.
esp_err_t start(const Profile &p);
lv_display_t *lv_disp();
const Profile &profile();

// LVGL is single-threaded: any task other than the LVGL task holds this around every LVGL call.
void lock();
void unlock();
struct Guard {
  Guard() { lock(); }
  ~Guard() { unlock(); }
};

struct Stats {
  uint32_t frames = 0;  // frames handed to the panel since the last take
  uint32_t window_ms = 0;
  Histogram draw;       // LVGL refresh start -> flush (layout + render), per frame
  Histogram wait;       // flush: waiting for the vertical sync that shows the frame
  Histogram interval;   // between two frames shown, while frames keep coming (gaps over 1 s are idle, not counted)
  Histogram touch;      // first frame shown after a new press, from the touch controller's read
  uint32_t hazards = 0;  // frames after which LVGL drew into a buffer the panel was still reading
  Histogram pass;       // one lv_timer_handler() call: the time the UI is blocked (input, animations, drawing)
  // N3 redraw analysis: what a frame redraws and where its time goes before drawing starts
  Histogram prep;       // refresh start -> render start: layout, joining invalidated areas, copying the sync areas
  uint64_t inv_px = 0;  // pixels in the invalidated (joined) areas, summed over the frames
  uint32_t inv_frames = 0, inv_areas_max = 0;
  uint32_t sync_risk = 0;  // Direct3: frames that waited before LVGL's sync, which would have written into the shown buffer
};
// Copies the counters since the last call and starts a new window. Takes the LVGL lock.
void take_stats(Stats &out);
// Called by the touch task when a new press is read (time from esp_timer, us).
void note_press(int64_t at_us);
uint32_t frames_total();
uint32_t hazards_total();  // since start: see Stats::hazards
uint32_t sync_risk_total();  // since start: see Stats::sync_risk (waits, not hazards)

}  // namespace xbp::display
