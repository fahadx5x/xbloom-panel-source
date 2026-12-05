#include "xbp/diag.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include <cstring>
#include <initializer_list>

#include "driver/uart.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_memory_utils.h"
#include "esp_rom_crc.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_async_memcpy.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#include "xbp/board.hpp"
#include "xbp/console_policy.hpp"
#include "xbp/scroll_guard.hpp"
#include "xbp/ble_link.hpp"
#include "xbp/machine_wire.hpp"
#include "xbp/net.hpp"
#include "xbp/radio_gate.hpp"
#include "xbp/storage.hpp"
#include "xbp/touch.hpp"
#include "xbp/ui.hpp"

namespace xbp::diag {
namespace {
void wifi_command(const char *a);  // B2, defined below
bool (*g_ext)(const char *line) = nullptr;  // B3: the plan service's commands
constexpr const char *TAG = "diag";
constexpr int W = 800, H = 480;


lv_obj_t *g_info = nullptr;  // the measurement label (the pattern screen's, when it is built)
ScrollGuard g_guard;
uint32_t g_opened = 0;


// ---- measurements
uint32_t g_us0 = 0, g_idle0[2] = {};
void cpu_busy(float out[2]) {
  const uint32_t us = (uint32_t)esp_timer_get_time();
  for (int c = 0; c < 2; ++c) {
    const uint32_t idle = ulTaskGetIdleRunTimeCounterForCore(c);
    out[c] = g_us0 ? 100.0f - 100.0f * (float)(idle - g_idle0[c]) / (float)(us - g_us0) : 0.0f;
    if (out[c] < 0) out[c] = 0;
    g_idle0[c] = idle;
  }
  g_us0 = us;
}

EXT_RAM_BSS_ATTR display::Stats g_st;  // ~6 KB, static so it never sits on a task stack; PSRAM (console only), so
                                       // internal RAM stays for Bluetooth (2026-11-27)
void report() {
  display::take_stats(g_st);
  float cpu[2];
  cpu_busy(cpu);
  lv_mem_monitor_t mon = {};
  if (display::lv_disp()) {
    display::Guard g;
    lv_mem_monitor(&mon);
  }
  const touch::Counters tc = touch::counters();
  const float fps = g_st.window_ms ? g_st.frames * 1000.0f / g_st.window_ms : 0;
  char b[960];
  const unsigned inv_k = g_st.inv_frames ? (unsigned)(g_st.inv_px / g_st.inv_frames / 1000) : 0;
  int n = snprintf(b, sizeof b, "fps %.1f | draw p50 %u p95 %u max %.1f | prep p50 %u p95 %u | redraw %u kpx/frame areas max %u | frame p50 %u | ",
                   fps, (unsigned)g_st.draw.percentile_ms(50), (unsigned)g_st.draw.percentile_ms(95), g_st.draw.max_us() / 1000.0f,
                   (unsigned)g_st.prep.percentile_ms(50), (unsigned)g_st.prep.percentile_ms(95), inv_k,
                   (unsigned)g_st.inv_areas_max, (unsigned)g_st.interval.percentile_ms(50));
  snprintf(b + n, sizeof b - n,
           "vsync wait p50 %u p95 %u | frame p95 %u max %.1f | ui pass p95 %u max %.1f | "
           "touch->frame last-window max %.1f ms (%u) | cpu0 %.0f%% cpu1 %.0f%% | int %u/%u min %u KB | dma %u KB | "
           "psram %u/%u min %u KB | lvgl mem %u%% frag %u%% | taps %u rejected %u opened %u | touch reads %u err %u max %u us | hazards %u (total %u) | sync waits %u (total %u)",
           (unsigned)g_st.wait.percentile_ms(50), (unsigned)g_st.wait.percentile_ms(95), (unsigned)g_st.interval.percentile_ms(95),
           g_st.interval.max_us() / 1000.0f, (unsigned)g_st.pass.percentile_ms(95), g_st.pass.max_us() / 1000.0f,
           g_st.touch.max_us() / 1000.0f, (unsigned)g_st.touch.count(), cpu[0], cpu[1],
           (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
           (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024),
           (unsigned)(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL) / 1024),
           (unsigned)(heap_caps_get_free_size(MALLOC_CAP_DMA) / 1024), (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024),
           (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) / 1024),
           (unsigned)(heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM) / 1024), (unsigned)mon.used_pct, (unsigned)mon.frag_pct,
           (unsigned)g_guard.taps(), (unsigned)g_guard.rejected(), (unsigned)g_opened, (unsigned)tc.reads, (unsigned)tc.read_errors,
           (unsigned)tc.read_us_max, (unsigned)g_st.hazards, (unsigned)display::hazards_total(),
           (unsigned)g_st.sync_risk, (unsigned)display::sync_risk_total());
  printf("[n1] %s\n", b);
  if (!g_info) return;  // no display: console only
  // formatted here, not with lv_label_set_text_fmt: LVGL's own formatter prints no floats in this configuration
  char s[160];
  snprintf(s, sizeof s, "fps %.1f\ndraw p95 %u ms\nframe p95 %u ms\ntouch max %.0f ms\ncpu %.0f / %.0f %%\nopened %u  rej %u", fps,
           (unsigned)g_st.draw.percentile_ms(95), (unsigned)g_st.interval.percentile_ms(95), g_st.touch.max_us() / 1000.0f, cpu[0],
           cpu[1], (unsigned)g_opened, (unsigned)g_guard.rejected());
  display::Guard g;
  lv_label_set_text(g_info, s);
}

void print_tasks() {
  static TaskStatus_t ts[32];
  const UBaseType_t n = uxTaskGetSystemState(ts, 32, nullptr);
  for (UBaseType_t i = 0; i < n; ++i)
    printf("[diag] task %-12s prio %2u stack free %5u bytes %s\n", ts[i].pcTaskName, (unsigned)ts[i].uxCurrentPriority,
           (unsigned)ts[i].usStackHighWaterMark, esp_ptr_external_ram(ts[i].pxStackBase) ? "psram" : "internal");
}

void print_heap() {
  const struct {
    const char *name;
    uint32_t caps;
  } caps[] = {{"internal", MALLOC_CAP_INTERNAL}, {"dma", MALLOC_CAP_DMA}, {"psram", MALLOC_CAP_SPIRAM}};
  for (auto &c : caps)
    printf("[diag] heap %-8s free %7u largest %7u min %7u\n", c.name, (unsigned)heap_caps_get_free_size(c.caps),
           (unsigned)heap_caps_get_largest_free_block(c.caps), (unsigned)heap_caps_get_minimum_free_size(c.caps));
}


void command(char *line) {
  // Production (1.0.0-rc1): diagnosis that reads, and the guarded update recovery; nothing that acts on the machine,
  // a lock, a schedule, a setting or a restart (xbp/console_policy.hpp)
  if (!strcmp(line, "help")) {
    printf("[diag] Production console: heap | tasks | stat | time | wifi | cfg | lib | sched | sched auto | hist | acct |"
           " ota | ota check | ota boot app0\n");
    return;
  }
  if (line[0] && !console::production_command(line)) {
    printf("[diag] '%s': not in this build (Production)\n", line);
    return;
  }
  if (!strcmp(line, "heap")) {
    print_heap();
  } else if (!strcmp(line, "tasks")) {
    print_tasks();
  } else if (!strcmp(line, "stat")) {
    report();
  } else if (!strcmp(line, "lib")) {  // N3: storage and library state
    storage::print_status();
    display::Guard g;
    const uint32_t binds = ui::recipe_binds();
    uint32_t avg = 0, mx = 0;
    ui::bind_stats(avg, mx);
    printf("[lib] my recipes shows %u, rows bound %u (avg %u us, max %u us), ui objects %u\n",
           (unsigned)ui::recipes_shown(), (unsigned)binds, (unsigned)avg, (unsigned)mx, (unsigned)ui::object_count());
    uint32_t taps = 0, rejected = 0, opened = 0;
    ui::tap_stats(taps, rejected, opened);
    printf("[lib] recipe taps %u, not taps (moved, long, while or right after scrolling) %u, recipes opened %u\n",
           (unsigned)taps, (unsigned)rejected, (unsigned)opened);
  } else if (!strcmp(line, "wifi") || !strncmp(line, "wifi ", 5)) {
    wifi_command(line[4] ? line + 5 : "");
  } else if (!strcmp(line, "time")) {
    struct tm t;
    if (net::local_time(t))
      printf("[time] %04d-%02d-%02d %02d:%02d:%02d (local, trusted) weekday %d\n", t.tm_year + 1900, t.tm_mon + 1,
             t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec, t.tm_wday);
    else
      printf("[time] not set (no network time yet)\n");
  } else if (g_ext && g_ext(line)) {
  } else if (line[0]) {
    printf("[diag] unknown command '%s' (help)\n", line);
  }
}

// B2: Wi-Fi and clock. Never prints a password or a network name (names only as their length); a scan prints only
// how many networks and their signal levels.
void wifi_command(const char *a) {
  {
    net::Status s;
    net::status(s);
    printf("[wifi] %s%s | name %u chars | rssi %d | ip %s | saved %d | nvs %s | scanning %d | reconnects %u | clock %s, "
           "syncs %u | internal free %u min %u largest %u | psram free %u\n",
           net::state_name(s.state),
           s.fail == cfg::WifiFail::WrongPassword ? " (wrong password)"
           : s.fail == cfg::WifiFail::NotFound    ? " (not found)"
           : s.fail == cfg::WifiFail::Other       ? " (other)"
                                                  : "",
           (unsigned)strlen(s.ssid), s.rssi, s.ip[0] ? s.ip : "-", s.saved, s.nvs_ok ? "ok" : "unavailable", s.scanning,
           (unsigned)s.reconnects, s.time_ok ? (s.time_synced ? "synced" : "kept") : "not set", (unsigned)s.syncs,
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
           (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
  }
}

void diag_task(void *) {
  // backlight on only once a real frame is on the panel (bounded wait: 2 s)
  for (int i = 0; i < 200 && display::frames_total() == 0; ++i) vTaskDelay(pdMS_TO_TICKS(10));
  if (display::lv_disp() && display::frames_total() > 0) {
    board::backlight(100);
    printf("[diag] backlight on after %u frame(s)\n", (unsigned)display::frames_total());
  } else {
    printf("[diag] backlight left off: no frame on the panel\n");
  }
  char line[96];
  int n = 0;
  int64_t next = esp_timer_get_time() + 2'000'000;
  for (;;) {
    uint8_t ch;
    while (uart_read_bytes(UART_NUM_0, &ch, 1, pdMS_TO_TICKS(20)) == 1) {
      if (ch == '\r' || ch == '\n') {
        line[n] = 0;
        if (n) {
          printf(">>> %s\n", line);
          command(line);
        }
        n = 0;
      } else if (n < (int)sizeof line - 1) {
        line[n++] = (char)ch;
      }
    }
    if (esp_timer_get_time() >= next) {
      next += 2'000'000;
      report();
    }
  }
}
}  // namespace

void set_extension(bool (*handler)(const char *line)) { g_ext = handler; }
display::Profile boot_profile() {
  // Production: always the default profile (only the development console's "prof" keeps another over a restart)
  return display::ladder(display::kDefaultStep);
}

esp_err_t start() {
  if (!uart_is_driver_installed(UART_NUM_0)) uart_driver_install(UART_NUM_0, 512, 0, 0, nullptr, 0);
  // Without a display (a profile that failed), the console still runs so "prof reset" can bring the screen back.
  BaseType_t ok = xTaskCreatePinnedToCore(diag_task, "diag", 8192, nullptr, 2, nullptr, 0);
  return ok == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}

}  // namespace xbp::diag
