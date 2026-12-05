// B02 FreeSolo: the manual pages' session (xbp/manual.hpp) on the panel, over NimBLE.
//
// - The machine is the one chosen in Settings > Machine, saved on the panel (machine.txt: its address, address type
//   and name; the owner approved saving it on 2026-11-23). Forget removes it. With no machine chosen, nothing connects
//   and nothing is sent.
// - The session runs on the LVGL task (an lv_timer every 20 ms). Opening and releasing the link wait on the NimBLE
//   stack (up to 3 s and 1 s), so they run on a small worker task; link events reach the session through the queue.
// - Bluetooth needs about 30 KB of internal RAM: a page opens the link only when no HTTPS request is in flight and
//   48 KB are free (the B6 room rule); otherwise it says so and sends nothing.
// - One user of the radio at a time: not while the recipe brew is busy, not while the console scans or listens.
#include "manual_service.hpp"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "machine_service.hpp"
#include "xbp/ble_link.hpp"
#include "xbp/manual.hpp"
#include "xbp/radio_gate.hpp"
#include "xbp/storage.hpp"

namespace xbp::manualsvc {
namespace {
constexpr const char *TAG = "manual";
using namespace xbp::machine;

constexpr uint32_t kGrindLimitMs = 60000;   // the panel's safety stop; the machine normally ends a grind itself (B02w6)
constexpr int64_t kIdleMs = 5 * 60 * 1000;  // a page left open and untouched lets the link go
constexpr size_t kBleNeedsInternal = 48 * 1024;

int64_t g_now = 0, g_touched = 0;

class FlashLedger : public Ledger {  // as the brew's: one line per entry, written before the command is sent
 public:
  bool append(const LedgerEntry &e) override {
    char line[160];
    snprintf(line, sizeof line, "%u %lld %s manual %s\n", (unsigned)e.seq, (long long)e.t_ms, e.action, e.note.c_str());
    const bool ok = storage::ledger_append(line);
    if (!ok) ESP_LOGW(TAG, "ledger not written: %s (nothing sent)", e.action);
    return ok;
  }
};

// Audit P0 (the owner, 2026-11-23): the manual lock on LittleFS, manual_unknown.txt (a safe replace: a power cut
// leaves the old or the new copy whole). Written before a pour or a grind is sent (nothing is sent if it fails) and
// again with the reason on Unknown; emptied only on a reliable end or the owner's acknowledgement. g_lock mirrors
// what is on flash for other tasks (the update installer).
constexpr const char *kLockFile = "manual_unknown.txt";
std::atomic<bool> g_lock{false};
class FlashLatch : public Latch {
 public:
  bool set(const std::string &why) override {
    const bool ok = storage::small_write(kLockFile, why + "\n");
    if (ok) g_lock = true;
    else ESP_LOGW(TAG, "lock NOT saved: %s", why.c_str());
    return ok;
  }
  bool clear() override {
    const bool ok = storage::small_write(kLockFile, "");
    if (ok) g_lock = false;
    else ESP_LOGW(TAG, "lock NOT cleared (it comes back at the next start)");
    return ok;
  }
  bool load(std::string &why) override {
    std::string t;
    if (!storage::small_read(kLockFile, t) || t.empty()) return false;
    while (!t.empty() && (t.back() == '\n' || t.back() == '\r')) t.pop_back();
    why = t;
    g_lock = true;
    ESP_LOGW(TAG, "lock from before the restart: %s", t.c_str());
    return true;
  }
};

class AsyncLink : public Link {
 public:
  ble::NimbleLink inner;
  QueueHandle_t q = nullptr;
  volatile bool open_failed = false;
  bool open() override { return post(1); }
  void release() override { post(2); }
  bool write(const Bytes &f) override { return inner.write(f); }

 private:
  bool post(uint8_t op) { return q && xQueueSend(q, &op, 0) == pdTRUE; }
};

FlashLedger g_ledger;
FlashLatch g_latch;
AsyncLink g_link;
ManualSession g_s(g_link, g_ledger, g_latch);
lv_timer_t *g_timer = nullptr;

void worker(void *) {
  uint8_t op;
  for (;;) {
    if (xQueueReceive(g_link.q, &op, portMAX_DELAY) != pdTRUE) continue;
    if (op == 1 && !g_link.inner.open()) g_link.open_failed = true;
    if (op == 2) g_link.inner.release();
  }
}

// ---- the machine chosen in Settings > Machine (machine.txt)
ble::Pin g_pin;
char g_pin_name[30] = {};
ui::MachineSeen g_found[8];
volatile int g_found_n = 0;
volatile bool g_scanning = false, g_scan_failed = false;
EXT_RAM_BSS_ATTR ble::ScanResult g_scan;  // static: about 1.6 KB, in PSRAM (internal RAM stays for Bluetooth)

void fmt_addr(const uint8_t a[6], char out[18]) {
  snprintf(out, 18, "%02X:%02X:%02X:%02X:%02X:%02X", a[0], a[1], a[2], a[3], a[4], a[5]);
}
bool room() {
  return gate::https_in_flight() == 0 && heap_caps_get_free_size(MALLOC_CAP_INTERNAL) >= kBleNeedsInternal;
}

void scan_task(void *) {
  ble::scan(8000, false, g_scan, true);  // passive (the panel sends nothing), one report per device
  int n = 0;
  for (int i = 0; i < g_scan.n && n < 8; ++i) {
    const ble::Seen &s = g_scan.seen[i];
    if (!s.candidate()) continue;
    fmt_addr(s.addr, g_found[n].addr);
    snprintf(g_found[n].name, sizeof g_found[n].name, "%s", s.name[0] ? s.name : "xBloom");
    g_found[n].rssi = s.rssi;
    ++n;
  }
  g_found_n = n;
  g_scan_failed = !g_scan.synced;
  ESP_LOGI(TAG, "machine scan: %d heard, %d xBloom", g_scan.n, n);
  g_scanning = false;
  vTaskDelete(nullptr);
}

constexpr const char *kMachineFile = "machine.txt";
void save_pin() {
  std::string t;
  if (g_pin.set) {
    char a[18];
    fmt_addr(g_pin.addr, a);
    char line[64];
    snprintf(line, sizeof line, "%s %u %s\n", a, (unsigned)g_pin.type, g_pin_name);
    t = line;
  }
  const bool ok = storage::small_write(kMachineFile, t);
  ESP_LOGI(TAG, "machine choice %s%s", g_pin.set ? "saved" : "forgotten", ok ? "" : " (NOT written)");
}
void load_pin() {
  std::string t;
  if (!storage::small_read(kMachineFile, t) || t.empty()) return;
  unsigned a[6], type = 0;
  char name[30] = {};
  const int got = sscanf(t.c_str(), "%x:%x:%x:%x:%x:%x %u %29[^\n]", &a[0], &a[1], &a[2], &a[3], &a[4], &a[5], &type, name);
  if (got < 7 || type > 1) {
    ESP_LOGW(TAG, "machine.txt not understood: ignored");
    return;
  }
  for (int k = 0; k < 6; ++k) g_pin.addr[k] = (uint8_t)a[k];
  g_pin.type = (uint8_t)type;
  g_pin.set = true;
  snprintf(g_pin_name, sizeof g_pin_name, "%s", name);
  ESP_LOGI(TAG, "machine choice loaded");
}

void ledger_line(const char *what, const std::string &why) {
  char line[160];
  snprintf(line, sizeof line, "0 %lld result manual %s%s%s\n", (long long)g_now, what, why.empty() ? "" : ": ",
           why.c_str());
  if (!storage::ledger_append(line)) ESP_LOGW(TAG, "ledger not written: manual %s", what);
}
// The ledger's view of Unknown: one line when it starts, one when it ends.
void note_unknown(MState was, MState now_state) {
  if (now_state == MState::Unknown) ledger_line("unknown", g_s.reason());
  else if (was == MState::Unknown) ledger_line("unknown ended", mstate_name(now_state));
}
MState g_was = MState::Off;

void tick_cb(lv_timer_t *) {
  g_now = esp_timer_get_time() / 1000;
  if (g_link.open_failed) {
    g_link.open_failed = false;
    g_s.on_link(false, g_now);
  }
  // Only while a page uses the link: the console's scan and listen read the same queue when the pages do not.
  if (g_s.state() != MState::Off && g_s.state() != MState::Failed)
    g_link.inner.poll([](bool up) { g_s.on_link(up, g_now); },
                      [](const uint8_t *d, size_t n) { g_s.on_notify(d, n, g_now); });
  static uint32_t act = 0;
  g_s.tick(g_now);
  // Diagnostics (2026-11-24): the readings as they came, at most once a second and only when one changed by 0.5 g /
  // 0.5 ml or more, while a page holds the link. For comparing with the machine's own screen; the pages are unchanged.
  static int64_t rd_at = 0;
  static float rd_w = -1e9f, rd_a = -1e9f, rd_v = -1e9f;
  if (g_s.linked() && g_now - rd_at >= 1000) {
    const float w = g_s.weight_ok() ? g_s.weight_g() : -1e9f, a = g_s.weight_alt_ok() ? g_s.weight_alt_g() : -1e9f;
    const float v = g_s.water_ok() ? g_s.water_ml() : -1e9f;
    if (std::fabs(w - rd_w) >= 0.5f || std::fabs(a - rd_a) >= 0.5f || std::fabs(v - rd_v) >= 0.5f) {
      rd_at = g_now, rd_w = w, rd_a = a, rd_v = v;
      char net[24] = "-";
      if (g_s.weight_ok() && g_s.pour_start_weight_ok() && g_s.pour_ms(g_now) >= 0)
        snprintf(net, sizeof net, "%.1f g", g_s.weight_g() - g_s.pour_start_weight_g());
      ESP_LOGI(TAG, "readings: scale 20501 %.1f g%s | 10507 %s%.1f g | water 40523 raw %.0f = %.1f ml%s | since pour start %s | activity %u",
               g_s.weight_g(), g_s.weight_ok() ? "" : " (none)", g_s.weight_alt_ok() ? "" : "(none) ", g_s.weight_alt_g(),
               g_s.water_raw(), g_s.water_ml(), g_s.water_ok() ? "" : " (none)", net, (unsigned)g_s.activity());
    }
  }
  if (g_s.activity() != act && g_s.state() != MState::Off) {  // the machine's state, for the evidence log
    act = g_s.activity();
    ESP_LOGI(TAG, "machine activity %u", (unsigned)act);
  }
  if (g_s.state() == MState::Ready && g_now - g_touched > kIdleMs) g_s.close(g_now);
  if (g_s.state() != g_was) {
    if (g_s.state() == MState::Unknown || g_was == MState::Unknown) note_unknown(g_was, g_s.state());
    ESP_LOGI(TAG, "%s -> %s%s%s", mstate_name(g_was), mstate_name(g_s.state()), g_s.reason().empty() ? "" : ": ",
             g_s.reason().c_str());
    g_was = g_s.state();
  }
}

const char *res(Result r) {
  switch (r) {
    case Result::Ok: return nullptr;
    case Result::Busy: return "busy";
    case Result::NotReady: return "not ready";
    case Result::Invalid: return "invalid";
    case Result::LedgerFailed: return "ledger";
    case Result::LinkFailed: return "link failed";
    default: return result_name(r);
  }
}

// ---- the page hooks
const char *h_open(int kind, int size, int rpm) {
  g_touched = g_now;
  if (g_s.state() == MState::Unknown) return nullptr;  // the page shows the lock and its "checked" button; nothing sent
  if (!g_pin.set) return "no machine";
  if (machsvc::busy() || machsvc::locked() || gate::update_hold()) return "busy";  // F1: an update is installing
  if (g_scanning || (ble::running() && g_s.state() == MState::Off)) return "bluetooth busy";
  if (!room()) return "memory busy";
  const Module m = kind == 0 ? Module::Grinder : kind == 1 ? Module::Brewer : Module::Scale;
  g_link.inner.pin(g_pin);
  // Events left from the last page's link (its link-down after the release) must not reach the new session: seen live
  // on 2026-11-22, a stale "down" failed the next page at once.
  g_link.open_failed = false;
  g_link.inner.poll([](bool) {}, [](const uint8_t *, size_t) {});
  return res(g_s.open(m, size, rpm, g_now));
}
const char *h_tare() { return g_touched = g_now, res(g_s.tare(g_now)); }
const char *h_pour(float volume, float temp, float flow, int pattern) {
  g_touched = g_now;
  BrewParams p;
  p.volume_ml = volume, p.temp_c = temp, p.flow_ml_s = flow, p.pattern = pattern_wire(pattern);
  return res(g_s.pour(p, g_now));
}
const char *h_grind() { return g_touched = g_now, res(g_s.grind(kGrindLimitMs, g_now)); }
const char *h_stop() { return g_touched = g_now, res(g_s.stop(g_now)); }
const char *h_set_grinder(int size, int rpm) { return g_touched = g_now, res(g_s.set_grinder(size, rpm, g_now)); }
void h_close() { g_s.close(g_now); }
void h_ack() { g_touched = g_now, g_s.acknowledge(g_now); }  // the owner checked the machine
void h_view(ui::ManualView &v) {
  switch (g_s.state()) {
    case MState::Off: v.state = 0; break;
    case MState::Connecting: v.state = 1; break;
    case MState::Working: v.state = 2; break;
    case MState::Ready: v.state = 3; break;
    case MState::Pouring:
    case MState::Grinding: v.state = 4; break;
    case MState::Stopping: v.state = 5; break;
    case MState::Failed: v.state = 6; break;
    case MState::Unknown: v.state = 7; break;
  }
  v.chosen = g_pin.set;
  v.weight_ok = g_s.weight_ok(), v.weight_g = g_s.weight_g();
  v.water_ok = g_s.water_ok(), v.water_ml = g_s.water_ml();
  v.done = g_s.done(), v.auto_stopped = g_s.auto_stopped();
  v.run_ms = g_s.pour_ms(g_now);
  snprintf(v.reason, sizeof v.reason, "%s", g_s.reason().c_str());
}
const ui::ManualHooks g_hooks = {h_open, h_tare, h_pour, h_grind, h_stop, h_set_grinder, h_close, h_view, h_ack};

// ---- Settings > Machine
bool m_scan() {
  if (g_scanning || ble::running() || machsvc::busy() || !room()) return false;
  g_scanning = true, g_scan_failed = false, g_found_n = 0;
  if (xTaskCreatePinnedToCore(scan_task, "mscan", 4096, nullptr, 2, nullptr, 1) != pdPASS) return g_scanning = false;
  return true;
}
int m_results(ui::MachineSeen *out, int max) {
  if (g_scanning) return -1;
  const int n = g_found_n < max ? g_found_n : max;
  for (int i = 0; i < n; ++i) out[i] = g_found[i];
  return n;
}
bool m_pick(int i) {
  if (g_scanning || i < 0 || i >= g_found_n || g_s.state() != MState::Off) return false;
  unsigned a[6];
  if (sscanf(g_found[i].addr, "%x:%x:%x:%x:%x:%x", &a[0], &a[1], &a[2], &a[3], &a[4], &a[5]) != 6) return false;
  for (int k = 0; k < 6; ++k) g_pin.addr[k] = (uint8_t)a[k];
  // the type as heard (the owner's machine: public)
  for (int k = 0; k < g_scan.n; ++k) {
    char s[18];
    fmt_addr(g_scan.seen[k].addr, s);
    if (!strcmp(s, g_found[i].addr)) g_pin.type = g_scan.seen[k].type;
  }
  g_pin.set = true;
  snprintf(g_pin_name, sizeof g_pin_name, "%s", g_found[i].name);
  save_pin();
  return true;
}
void m_forget() {
  if (g_s.state() != MState::Off && g_s.state() != MState::Failed) return;
  g_pin = ble::Pin();
  g_pin_name[0] = 0;
  save_pin();
}
void load_mode() { ESP_LOGI(TAG, "brewing mode: the real machine"); }
void m_view(ui::MachineView &v) {
  v.real = machsvc::real();
  v.chosen = g_pin.set;
  v.scanning = g_scanning;
  v.scan_failed = g_scan_failed;
  if (g_pin.set) fmt_addr(g_pin.addr, v.addr);
  snprintf(v.name, sizeof v.name, "%s", g_pin_name);
}
const ui::MachineHooks g_mhooks = {m_scan, m_results, m_pick, m_forget, m_view, nullptr};  // no Brewing mode row
}  // namespace

const ui::ManualHooks *start() {
  if (!g_link.q) {
    g_link.q = xQueueCreate(4, 1);
    xTaskCreatePinnedToCore(worker, "manual_ble", 4096, nullptr, 3, nullptr, 1);  // with Bluetooth, off the display's core
  }
  if (!g_timer) g_timer = lv_timer_create(tick_cb, 20, nullptr);
  load_pin();
  load_mode();
  g_s.boot();  // a lock saved before a restart or a power cut comes back as Unknown
  g_was = g_s.state();
  ESP_LOGI(TAG, "manual pages over Bluetooth: nothing is sent until a machine is chosen in Settings > Machine");
  return &g_hooks;
}
const ui::MachineHooks *machine_hooks() { return &g_mhooks; }
bool active() {
  const MState s = g_s.state();
  return s != MState::Off && s != MState::Failed;
}
bool locked() { return g_lock || g_s.state() == MState::Unknown; }
bool link_problem() { return locked() || g_s.state() == MState::Failed; }
bool chosen(ble::Pin &p) {
  if (!g_pin.set) return false;
  p = g_pin;
  return true;
}
bool chosen_any() { return g_pin.set; }
int bt_state() {  // 0 none chosen, 1 chosen (link off: on demand), 2 connecting, 3 connected
  if (!g_pin.set) return 0;
  if (g_s.linked() || machsvc::link_up()) return 3;
  if (g_s.state() == MState::Connecting || machsvc::link_opening()) return 2;
  return 1;
}

}  // namespace xbp::manualsvc
