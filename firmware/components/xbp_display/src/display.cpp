#include "xbp/display.hpp"

#include <atomic>
#include <cstdio>
#include <cstring>

#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_rgb.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "src/misc/lv_area_private.h"
#include "src/misc/lv_ll.h"
#include "src/display/lv_display_private.h"  // inv_areas: what each frame redraws (N3 analysis)

namespace xbp::display {
namespace {
constexpr const char *TAG = "display";
constexpr int W = 800, H = 480;
constexpr size_t kLvglPsramPool = 384 * 1024;

esp_lcd_panel_handle_t g_panel = nullptr;
lv_display_t *g_disp = nullptr;
SemaphoreHandle_t g_vsync = nullptr, g_lvgl_mutex = nullptr, g_created = nullptr;
Profile g_prof;
esp_err_t g_create_err = ESP_OK;

// measurements, written in the LVGL task under the LVGL lock
Stats g_stats;
int64_t g_refr_at = 0, g_last_shown = 0, g_window_at = 0;
std::atomic<int64_t> g_press_at{0};  // set by the touch task
std::atomic<uint32_t> g_frames_total{0};

bool IRAM_ATTR on_vsync(esp_lcd_panel_handle_t, const esp_lcd_rgb_panel_event_data_t *, void *) {
  BaseType_t woken = pdFALSE;
  xSemaphoreGiveFromISR(g_vsync, &woken);
  return woken == pdTRUE;
}

// In bounce-buffer mode the driver copies the frame buffer into the bounce buffers ahead of the scan, and picks the
// next frame buffer (bb_fb_index = cur_fb_index) when it has copied the last lines of a frame: about 40 lines, ~2 ms,
// BEFORE the VSYNC event (esp_lcd_panel_rgb.c, IDF 5.5.6). That moment is reported by on_frame_buf_complete,
// "invoked when the frame buffer can be reused safely". A frame handed over after it is still read for one more
// refresh, so LVGL must not draw into the previous buffer until the next such event (ADR-013).
std::atomic<uint32_t> g_fb_done{0};
SemaphoreHandle_t g_fb_done_sem = nullptr;
std::atomic<uint32_t> g_hazards_total{0};
uint32_t g_prev_handover = 0;  // g_fb_done right after the previous handover (Direct3)
bool IRAM_ATTR on_fb_complete(esp_lcd_panel_handle_t, const esp_lcd_rgb_panel_event_data_t *, void *) {
  g_fb_done.fetch_add(1, std::memory_order_relaxed);
  BaseType_t woken = pdFALSE;
  xSemaphoreGiveFromISR(g_fb_done_sem, &woken);
  return woken == pdTRUE;
}

void frame_shown(int64_t flush_at, int64_t wait_us) {
  const int64_t now = esp_timer_get_time();
  ++g_stats.frames;
  ++g_frames_total;
  if (g_refr_at) g_stats.draw.add_us((uint32_t)(flush_at - g_refr_at));
  g_stats.wait.add_us((uint32_t)wait_us);
  if (g_last_shown && now - g_last_shown < 1'000'000) g_stats.interval.add_us((uint32_t)(now - g_last_shown));
  g_last_shown = now;
  const int64_t press = g_press_at;
  if (press && press < now) {
    g_stats.touch.add_us((uint32_t)(now - press));
    g_press_at = 0;
  }
}

void flush_direct(lv_display_t *d, const lv_area_t *, uint8_t *px) {
  if (lv_display_flush_is_last(d)) {
    const int64_t t0 = esp_timer_get_time();
    xSemaphoreTake(g_vsync, 0);
    if (esp_lcd_panel_draw_bitmap(g_panel, 0, 0, W, H, px) == ESP_OK) {
      const uint32_t c0 = g_fb_done.load();  // read after the switch request: a later event has latched our buffer
      // Two buffers: LVGL draws next into the buffer shown until now, free after the first "frame buffer complete"
      // since this handover. Three buffers: it draws into the one shown before the previous handover, free after
      // the first event since that handover, which has usually passed already: drawing starts at once (A5).
      const uint32_t since = g_prof.render == Render::Direct3 ? g_prev_handover : c0;
      g_prev_handover = c0;
      if (g_prof.sync == Sync::FrameBufComplete) {
        while (g_fb_done.load() == since)
          if (xSemaphoreTake(g_fb_done_sem, pdMS_TO_TICKS(100)) != pdTRUE) break;  // bounded: never hang
      } else {
        xSemaphoreTake(g_vsync, pdMS_TO_TICKS(100));
      }
      // Detector: LVGL now draws into a buffer. If the driver has not finished reading it since it was replaced,
      // part of the next refresh shows a half-drawn frame (the flicker the owner saw, 2026-11-19).
      if (g_fb_done.load() == since) {
        ++g_stats.hazards;
        ++g_hazards_total;
      }
    }
    frame_shown(t0, esp_timer_get_time() - t0);
  }
  lv_display_flush_ready(d);
}

void flush_partial(lv_display_t *d, const lv_area_t *a, uint8_t *px) {
  const int64_t t0 = esp_timer_get_time();
  esp_lcd_panel_draw_bitmap(g_panel, a->x1, a->y1, a->x2 + 1, a->y2 + 1, px);  // copies into the frame buffer
  if (lv_display_flush_is_last(d)) frame_shown(t0, esp_timer_get_time() - t0);
  lv_display_flush_ready(d);
}

// Direct3: when the buffer handed over last is not shown yet, the one before it still is, and LVGL's sync step would
// copy into it every area the last frame changed that this frame does not redraw (tearing in that area for one
// refresh; 7 times in a 97 s mixed run, at tab switches and searches, never while scrolling). In exactly that case
// the refresh waits here, before the sync, for the shown buffer to be released, as two buffers always do. The check
// is conservative: the areas this frame redraws may still grow during layout. A wait that times out is a hazard.
std::atomic<uint32_t> g_sync_risk_total{0};
void on_refr_start(lv_event_t *) {
  g_refr_at = esp_timer_get_time();
  if (g_prof.render != Render::Direct3 || g_fb_done.load() != g_prev_handover) return;
  for (lv_area_t *a = (lv_area_t *)lv_ll_get_head(&g_disp->sync_areas); a;
       a = (lv_area_t *)lv_ll_get_next(&g_disp->sync_areas, a)) {
    bool covered = false;
    for (uint32_t i = 0; i < g_disp->inv_p && !covered; ++i) covered = lv_area_is_in(a, &g_disp->inv_areas[i], 0);
    if (!covered) {
      ++g_stats.sync_risk;
      ++g_sync_risk_total;
      while (g_fb_done.load() == g_prev_handover)
        if (xSemaphoreTake(g_fb_done_sem, pdMS_TO_TICKS(100)) != pdTRUE) break;  // bounded: never hang
      if (g_fb_done.load() == g_prev_handover) {
        ++g_stats.hazards;
        ++g_hazards_total;
      }
      return;
    }
  }
}
// After layout, area joining and the double-buffer sync copy, just before drawing: what this frame redraws.
void on_render_start(lv_event_t *) {
  if (g_refr_at) g_stats.prep.add_us((uint32_t)(esp_timer_get_time() - g_refr_at));
  uint64_t px = 0;
  uint32_t areas = 0;
  for (uint32_t i = 0; i < g_disp->inv_p; ++i) {
    if (g_disp->inv_area_joined[i]) continue;
    px += (uint64_t)lv_area_get_width(&g_disp->inv_areas[i]) * lv_area_get_height(&g_disp->inv_areas[i]);
    ++areas;
  }
  g_stats.inv_px += px;
  ++g_stats.inv_frames;
  if (areas > g_stats.inv_areas_max) g_stats.inv_areas_max = areas;
}

uint32_t tick_ms() { return (uint32_t)(esp_timer_get_time() / 1000); }

void lvgl_task(void *) {
  for (;;) {
    xSemaphoreTakeRecursive(g_lvgl_mutex, portMAX_DELAY);
    const int64_t p0 = esp_timer_get_time();
    uint32_t next = lv_timer_handler();
    g_stats.pass.add_us((uint32_t)(esp_timer_get_time() - p0));
    xSemaphoreGiveRecursive(g_lvgl_mutex);
    if (next < 1) next = 1;
    if (next > 10) next = 10;
    vTaskDelay(pdMS_TO_TICKS(next));
  }
}

// The RGB interrupt is installed on the core that creates the panel, so the panel is created from a short task
// pinned to the chosen core.
void create_task(void *) {
  esp_lcd_rgb_panel_config_t c = {};
  c.clk_src = LCD_CLK_SRC_DEFAULT;
  c.timings.pclk_hz = g_prof.pclk_hz;
  c.timings.h_res = W;
  c.timings.v_res = H;
  c.timings.hsync_pulse_width = 4;
  c.timings.hsync_back_porch = 8;
  c.timings.hsync_front_porch = 8;
  c.timings.vsync_pulse_width = 4;
  c.timings.vsync_back_porch = 8;
  c.timings.vsync_front_porch = 8;
  c.timings.flags.pclk_active_neg = 1;
  c.timings.flags.pclk_idle_high = g_prof.pclk_idle_high;
  c.data_width = 16;
  c.bits_per_pixel = 16;
  c.num_fbs = g_prof.render == Render::Partial1 ? 1 : g_prof.render == Render::Direct3 ? 3 : 2;
  c.bounce_buffer_size_px = (size_t)W * g_prof.bounce_lines;
  c.dma_burst_size = 64;
  c.hsync_gpio_num = 40;
  c.vsync_gpio_num = 41;
  c.de_gpio_num = 42;
  c.pclk_gpio_num = 39;
  c.disp_gpio_num = -1;
  const int data[16] = {21, 47, 48, 45, 38, 9, 10, 11, 12, 13, 14, 7, 17, 18, 3, 46};  // B0..B4, G0..G5, R0..R4
  for (int i = 0; i < 16; ++i) c.data_gpio_nums[i] = data[i];
  c.flags.fb_in_psram = 1;
  c.flags.bb_invalidate_cache = 1;  // bounce reads do not evict LVGL's working set from the data cache
  g_create_err = esp_lcd_new_rgb_panel(&c, &g_panel);
  if (g_create_err == ESP_OK) {
    esp_lcd_rgb_panel_event_callbacks_t cb = {};
    cb.on_vsync = on_vsync;
    cb.on_frame_buf_complete = on_fb_complete;
    esp_lcd_rgb_panel_register_event_callbacks(g_panel, &cb, nullptr);
    esp_lcd_panel_reset(g_panel);
    g_create_err = esp_lcd_panel_init(g_panel);
  }
  xSemaphoreGive(g_created);
  vTaskDelete(nullptr);
}
}  // namespace

Profile ladder(int step) {
  Profile p;  // A0: the Rev 3 settings measured on 2026-11-18 (no lines at diagnosis level 0)
  if (step >= 1) p.refr_period_ms = 10;  // A1: LVGL may start a frame as soon as the last one is shown
  if (step >= 2) p.isr_core = 0;         // A2: bounce refill moves off the core that renders
  if (step == 3) p.render = Render::Partial1;  // A3: render in internal RAM (2 x 24 lines), copy into one frame buffer
  if (step >= 4) {                       // A4: Elecrow's own timing (16 MHz, clock idle low) on top of A2
    p.pclk_hz = 16'000'000;
    p.pclk_idle_high = 0;
  }
  if (step == 5) p.render = Render::Direct3;  // A5 (N3): A4 with a third frame buffer
  return p;
}

bool valid(const Profile &p) {
  const int lines = p.bounce_lines;
  return p.pclk_hz >= 8'000'000 && p.pclk_hz <= 20'000'000 && lines > 0 && H % lines == 0 && (H / lines) % 2 == 0 &&
         p.isr_core <= 1 && (uint8_t)p.sync <= 1 && p.refr_period_ms >= 1 && p.refr_period_ms <= 100 && p.partial_lines >= 8 &&
         p.partial_lines <= 120 && (uint8_t)p.render <= (uint8_t)Render::Direct3;
}

const char *describe(const Profile &p, char *buf, int len) {
  snprintf(buf, len, "pclk %lu Hz, clock idle %s, bounce %u lines, render %s, rgb isr core %u, lvgl refr %u ms, sync %s%s",
           (unsigned long)p.pclk_hz, p.pclk_idle_high ? "high" : "low", p.bounce_lines,
           p.render == Render::Direct2 ? "direct/2 fb" : p.render == Render::Direct3 ? "direct/3 fb" : "partial/1 fb",
           p.isr_core, p.refr_period_ms, p.sync == Sync::FrameBufComplete ? "frame-buffer-complete" : "vsync",
           p.render == Render::Partial1 ? ", internal draw buffers" : "");
  if (p.render == Render::Partial1) {
    const size_t n = strlen(buf);
    snprintf(buf + n, len > (int)n ? len - n : 0, " of %u lines", p.partial_lines);
  }
  return buf;
}

esp_err_t start(const Profile &p) {
  g_prof = p;
  ESP_RETURN_ON_FALSE(valid(p), ESP_ERR_INVALID_ARG, TAG, "profile");
  g_vsync = xSemaphoreCreateBinary();
  g_fb_done_sem = xSemaphoreCreateBinary();
  g_created = xSemaphoreCreateBinary();
  g_lvgl_mutex = xSemaphoreCreateRecursiveMutex();
  ESP_RETURN_ON_FALSE(g_vsync && g_created && g_lvgl_mutex, ESP_ERR_NO_MEM, TAG, "sync objects");
  if (p.render == Render::Partial1) {  // the internal draw buffers must fit while keeping the internal floor
    const size_t need = 2 * (size_t)W * p.partial_lines * 2 + 60 * 1024;
    ESP_RETURN_ON_FALSE(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) >= need, ESP_ERR_NO_MEM, TAG,
                        "partial buffers need %u bytes of internal RAM with the floor, %u free", (unsigned)need,
                        (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
  }

  xTaskCreatePinnedToCore(create_task, "rgb_new", 4096, nullptr, 10, nullptr, p.isr_core);
  xSemaphoreTake(g_created, portMAX_DELAY);
  ESP_RETURN_ON_ERROR(g_create_err, TAG, "rgb panel");

  // LVGL's heap: the 64 KB internal pool (Kconfig) plus a second, bounded pool in PSRAM. Sized from the N2
  // measurement (UI 78 KB + diagnosis screen 46 KB, 195 + 130 objects) with room for N3 (PERFORMANCE_BUDGET.md).
  {
    void *pool = heap_caps_malloc(kLvglPsramPool, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    ESP_RETURN_ON_FALSE(pool, ESP_ERR_NO_MEM, TAG, "lvgl psram pool");
    lv_mem_add_pool(pool, kLvglPsramPool);
  }
  lv_tick_set_cb(tick_ms);
  g_disp = lv_display_create(W, H);
  ESP_RETURN_ON_FALSE(g_disp, ESP_ERR_NO_MEM, TAG, "lv display");
  lv_display_set_color_format(g_disp, LV_COLOR_FORMAT_RGB565);
  if (p.render == Render::Direct2) {
    void *fb0 = nullptr, *fb1 = nullptr;
    ESP_RETURN_ON_ERROR(esp_lcd_rgb_panel_get_frame_buffer(g_panel, 2, &fb0, &fb1), TAG, "frame buffers");
    lv_display_set_buffers(g_disp, fb0, fb1, W * H * 2, LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(g_disp, flush_direct);
  } else if (p.render == Render::Direct3) {  // LVGL rotates 1 -> 2 -> 3 and keeps both off-screen buffers in sync
    void *fb0 = nullptr, *fb1 = nullptr, *fb2 = nullptr;
    ESP_RETURN_ON_ERROR(esp_lcd_rgb_panel_get_frame_buffer(g_panel, 3, &fb0, &fb1, &fb2), TAG, "frame buffers");
    lv_display_set_buffers(g_disp, fb0, fb1, W * H * 2, LV_DISPLAY_RENDER_MODE_DIRECT);
    static lv_draw_buf_t buf3;
    lv_draw_buf_init(&buf3, W, H, LV_COLOR_FORMAT_RGB565, W * 2, fb2, W * H * 2);
    lv_display_set_3rd_draw_buffer(g_disp, &buf3);
    lv_display_set_flush_cb(g_disp, flush_direct);
  } else {
    const size_t bytes = (size_t)W * p.partial_lines * 2;
    const uint32_t caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    void *b0 = heap_caps_aligned_alloc(64, bytes, caps);
    void *b1 = heap_caps_aligned_alloc(64, bytes, caps);
    ESP_RETURN_ON_FALSE(b0 && b1, ESP_ERR_NO_MEM, TAG, "partial buffers (%u bytes each)", (unsigned)bytes);
    lv_display_set_buffers(g_disp, b0, b1, bytes, LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(g_disp, flush_partial);

  }
  lv_display_add_event_cb(g_disp, on_refr_start, LV_EVENT_REFR_START, nullptr);
  lv_display_add_event_cb(g_disp, on_render_start, LV_EVENT_RENDER_START, nullptr);
  lv_timer_set_period(lv_display_get_refr_timer(g_disp), p.refr_period_ms);
  // Animations step on their own timer (LVGL default 33 ms), which capped moving content at 30 Hz whatever the
  // display could do (measured 2026-11-18). It follows the profile's period.
  lv_timer_set_period(lv_anim_get_timer(), p.refr_period_ms);
  g_window_at = esp_timer_get_time();

  BaseType_t ok = xTaskCreatePinnedToCore(lvgl_task, "lvgl", 12288, nullptr, 5, nullptr, 1);  // N2 pages: 8 KB left only 1.7 KB
  ESP_RETURN_ON_FALSE(ok == pdPASS, ESP_ERR_NO_MEM, TAG, "lvgl task");
  char d[200];
  ESP_LOGI(TAG, "up: %s", describe(p, d, sizeof d));
  return ESP_OK;
}

lv_display_t *lv_disp() { return g_disp; }
const Profile &profile() { return g_prof; }
// Safe to call before start() or after it failed (no-op then), so the console stays usable without a display.
void lock() {
  if (g_lvgl_mutex) xSemaphoreTakeRecursive(g_lvgl_mutex, portMAX_DELAY);
}
void unlock() {
  if (g_lvgl_mutex) xSemaphoreGiveRecursive(g_lvgl_mutex);
}

void take_stats(Stats &out) {
  Guard g;
  const int64_t now = esp_timer_get_time();
  out = g_stats;
  out.window_ms = (uint32_t)((now - g_window_at) / 1000);
  g_stats.frames = 0;
  g_stats.draw.reset();
  g_stats.wait.reset();
  g_stats.interval.reset();
  g_stats.touch.reset();
  g_stats.hazards = 0;
  g_stats.pass.reset();
  g_stats.prep.reset();
  g_stats.inv_px = 0, g_stats.inv_frames = 0, g_stats.inv_areas_max = 0, g_stats.sync_risk = 0;
  g_window_at = now;
}

void note_press(int64_t at_us) { g_press_at = at_us; }
uint32_t frames_total() { return g_frames_total; }
uint32_t hazards_total() { return g_hazards_total; }
uint32_t sync_risk_total() { return g_sync_risk_total; }


}  // namespace xbp::display
