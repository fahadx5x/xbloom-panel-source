// N4 (B1): the machine controller on the panel. The controller and the brew page run on the
// LVGL task (an lv_timer every 20 ms), so they need no locks of their own.
#include "machine_service.hpp"

#include <atomic>
#include <cmath>
#include <cstdio>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "xbp/ble_link.hpp"
#include "xbp/radio_gate.hpp"
#include "lvgl.h"
#include "xbp/machine_ctl.hpp"
#include "xbp/recipe_check.hpp"
#include "xbp/water_run.hpp"
#include "manual_service.hpp"
#include "plan_service.hpp"
#include "xbp/storage.hpp"
#include "xbp/ui.hpp"

bool g_load_only_wall = false;  // B02: RealLink refuses 8002 / 40518 while the load-only test is on

namespace xbp::machsvc {
namespace {
constexpr const char *TAG = "machine";
using namespace xbp::machine;

int64_t g_now = 0;  // ms, set on every tick

class FlashLedger : public Ledger {  // one line per entry in /xbpn/ledger.txt, synced before the command is sent
 public:
  bool append(const LedgerEntry &e) override {
    char line[200];
    snprintf(line, sizeof line, "%u %lld %s %s %02x%02x%02x%02x sim %s\n", (unsigned)e.seq, (long long)e.t_ms,
             e.action, state_name(e.state), e.recipe.b[0], e.recipe.b[1], e.recipe.b[2], e.recipe.b[3],
             e.note.c_str());
    const bool ok = storage::ledger_append(line);
    if (!ok) ESP_LOGW(TAG, "ledger not written: %s", e.action);
    return ok;
  }
};

// The real machine only: the one chosen in Settings > Machine, the flash latches, and "no machine chosen" when there
// is none.
constexpr bool g_real = true;
class RealLink : public Link {
 public:
  ble::NimbleLink inner;
  QueueHandle_t q = nullptr;
  volatile bool open_failed = false;
  bool open() override {
    ble::Pin p;
    if (!manualsvc::chosen(p)) return false;  // no machine chosen: nothing opens
    inner.pin(p);
    open_failed = false;
    inner.poll([](bool) {}, [](const uint8_t *, size_t) {});  // drop events left from an earlier link
    return post(1);
  }
  void release() override { post(2); }
  bool write(const Bytes &f) override {
    // every frame to the machine is logged in hex (the evidence of what was sent)
    char hx[3 * 48 + 1];
    int o = 0;
    for (size_t i = 0; i < f.size() && i < 48; ++i) o += snprintf(hx + o, sizeof hx - o, "%02x ", f[i]);
    const uint16_t c = f.size() >= 5 ? (uint16_t)(f[3] | (f[4] << 8)) : 0;
    if (c == 8002 || c == 40518) {  // never in the load-only test (the controller already refuses; a second wall)
      if (::g_load_only_wall) {
        ESP_LOGE("machine", "BLOCKED %u (load-only test): not written", (unsigned)c);
        return false;
      }
    }
    const bool ok = inner.write(f);
    ESP_LOGI("machine", "wrote %u (%u bytes)%s: %s%s", (unsigned)c, (unsigned)f.size(), ok ? "" : " FAILED", hx,
             f.size() > 48 ? "..." : "");
    return ok;
  }

 private:
  bool post(uint8_t op) { return q && xQueueSend(q, &op, 0) == pdTRUE; }
};
RealLink g_reallink;
void real_worker(void *) {
  uint8_t op;
  for (;;) {
    if (xQueueReceive(g_reallink.q, &op, portMAX_DELAY) != pdTRUE) continue;
    if (op == 1 && !g_reallink.inner.open()) g_reallink.open_failed = true;
    if (op == 2) g_reallink.inner.release();
  }
}
Link &g_link = g_reallink;  // the real machine only: no fallback exists to switch to

// The recipe latch (audit P0, as the manual pages'): recipe_unknown.txt, saved before Execute, kept on Unknown,
// cleared on a confirmed end or the owner's acknowledgement; restored as Unknown after a restart. Used for real runs.
constexpr const char *kLatchFile = "recipe_unknown.txt";
std::atomic<bool> g_latched{false};
class FlashLatch : public Latch {
 public:
  bool set(const std::string &why) override {
    const bool ok = storage::small_write(kLatchFile, why + "\n");
    if (ok) g_latched = true;
    else ESP_LOGW(TAG, "recipe latch NOT saved: %s", why.c_str());
    return ok;
  }
  bool clear() override {
    const bool ok = storage::small_write(kLatchFile, "");
    if (ok) g_latched = false;
    return ok;
  }
  bool load(std::string &why) override {
    std::string t;
    if (!storage::small_read(kLatchFile, t) || t.empty()) return false;
    while (!t.empty() && (t.back() == '\n' || t.back() == '\r')) t.pop_back();
    why = t;
    g_latched = true;
    ESP_LOGW(TAG, "recipe latch from before the restart: %s", t.c_str());
    return true;
  }
};
FlashLatch g_latch;
// ADR-031: a water-only run's lock is the recipe latch on the real machine (restored as Unknown after a restart, as a
// recipe's).
class WaterLatch : public Latch {
 public:
  std::string ram;
  bool set(const std::string &why) override { return g_real ? g_latch.set(why) : (ram = why, true); }
  bool clear() override { return g_real ? g_latch.clear() : (ram.clear(), true); }
  bool load(std::string &why) override { return g_real ? g_latch.load(why) : (why = ram, !ram.empty()); }
};
WaterLatch g_wlatch;
// B6: room for Bluetooth (about 30 KB of internal RAM): no HTTPS request in flight and the start guard's 48 KB free.
constexpr size_t kBleNeedsInternal = 48 * 1024;
GatedLink::Room ble_room() {
  return gate::https_in_flight() == 0 && heap_caps_get_free_size(MALLOC_CAP_INTERNAL) >= kBleNeedsInternal
             ? GatedLink::Room::Ready
             : GatedLink::Room::Wait;
}
GatedLink g_gated(g_link, ble_room, g_now);
FlashLedger g_ledger;
Controller g_ctl(g_gated, g_ledger);
// ADR-031: water-only recipes on the FreeSolo Brewer (8007 / 4506 / 4507, each once), never as a 0 g recipe.
WaterRun g_water(g_link, g_ledger, g_wlatch);
bool g_w = false;  // the run on the page is a water-only one
State cur() { return g_w ? g_water.state() : g_ctl.state(); }
int cur_pour() { return g_w ? g_water.pour_index() : g_ctl.pour_index(); }
lv_timer_t *g_timer = nullptr;
lib::Id g_last_id;  // the recipe last loaded, for the history (B3)
int64_t g_brew_t0 = -1, g_brew_t1 = -1;  // B3: when the machine reported brewing, and when that ended (panel clock)
std::string g_last_name;
State g_end = State::Released;  // the last run's end, kept for the page until the next load

// B3: a run that started is recorded when it ends (the last results, RAM only).
void follow_result() {
  static State prev = State::Released;
  static bool ran = false;
  const State s = cur();
  if (s == prev) return;
  if (s == State::Brewing) g_brew_t0 = -1, g_brew_t1 = -1;  // the clock starts at the first pour (tick_cb)
  else if (prev == State::Brewing) g_brew_t1 = g_now;
  else if (s == State::Loading || s == State::Connecting) g_brew_t0 = g_brew_t1 = -1, g_end = State::Released;
  if (s == State::Completed || s == State::Stopped) g_end = s;  // shown until the next load (the link lets go 5 s later)
  prev = s;
  if (s == State::Starting || s == State::Brewing) ran = true;
  if (!ran) return;
  sched::HOut out;
  if (s == State::Completed) out = sched::HOut::Done;
  else if (s == State::Stopped) out = sched::HOut::Stopped;
  else if (s == State::Failed) out = sched::HOut::Failed;
  else if (s == State::Unknown) out = sched::HOut::Unknown;
  else return;
  ran = false;
  plansvc::record_brew(out, g_last_id, g_last_name, !g_real);
}

void tick_cb(lv_timer_t *) {
  g_now = esp_timer_get_time() / 1000;
  // the brew clock: from the first pour, like the machine's (the owner, first brew: it started at the grinding)
  if (cur() == State::Brewing && g_brew_t0 < 0 && cur_pour() >= 0) {
    g_brew_t0 = g_now;
    ESP_LOGI(TAG, "brew: clock starts at the first pour");  // check 1 (the owner, 2026-11-26)
  }
  static bool was_waiting = false;
  g_gated.tick(g_ctl);
  if (g_gated.waiting() != was_waiting) {
    was_waiting = g_gated.waiting();
    if (was_waiting)
      ESP_LOGI(TAG, "bluetooth waits for room: https in flight %d, internal free %u", gate::https_in_flight().load(),
               (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    else
      ESP_LOGI(TAG, "bluetooth wait over after %lld ms: %s", (long long)g_gated.waited_ms(),
               g_ctl.state() == State::Failed ? "gave up (brew failed, retry by hand)" : "room, link opening");
  }
  if (g_real && g_w) {  // ADR-031: the water run holds the link
    if (g_reallink.open_failed) {
      g_reallink.open_failed = false;
      g_water.on_link(false, g_now);
    }
    if (g_water.active())
      g_reallink.inner.poll([](bool up) { g_water.on_link(up, g_now); },
                            [](const uint8_t *d, size_t n) { g_water.on_notify(d, n, g_now); });
  } else if (g_real) {
    if (g_reallink.open_failed) {
      g_reallink.open_failed = false;
      g_ctl.link_failed(g_now, "link failed");
    }
    const State s = g_ctl.state();
    if (s != State::Released && s != State::Failed)
      g_reallink.inner.poll([](bool up) { g_ctl.on_link(up, g_now); },
                            [](const uint8_t *d, size_t n) { g_ctl.on_notify(d, n, g_now); });
  }
  g_ctl.tick(g_now);
  g_water.tick(g_now);
  if (g_w) {  // ADR-031: the water run's course in the log, each change once
    static State ws = State::Released;
    static int wp = -2;
    static bool wf = false;
    if (g_water.state() != ws) {
      ESP_LOGI(TAG, "water: %s -> %s%s%s%s", state_name(ws), state_name(g_water.state()), g_real ? " (REAL)" : " (no machine)",
               g_water.reason().empty() ? "" : ": ", g_water.reason().c_str());
      ws = g_water.state();
    }
    if (g_water.pour_index() != wp || g_water.pouring() != wf) {
      wp = g_water.pour_index(), wf = g_water.pouring();
      if (wp >= 0)
        ESP_LOGI(TAG, "water: pour %d of %d %s (pours sent %u, %.0f ml so far)", wp + 1, g_water.pours(),
                 wf ? "pouring" : "done / waiting", (unsigned)g_water.pours_sent(), g_water.water_ml());
    }
  }
  if (!g_w) {  // B02: the brew's course in the log (state, the machine's activity, the pour), each change once
    static State ls = State::Released;
    static uint32_t la = 0;
    static int lp = -1;
    if (g_ctl.state() != ls) {
      ESP_LOGI(TAG, "brew: %s -> %s%s%s%s", state_name(ls), state_name(g_ctl.state()), g_real ? " (REAL)" : " (no machine)",
               g_ctl.reason().empty() ? "" : ": ", g_ctl.reason().c_str());
      ls = g_ctl.state();
    }
    if (g_real && g_ctl.activity() != la) {
      la = g_ctl.activity();
      ESP_LOGI(TAG, "brew: machine activity %u", (unsigned)la);
    }
    static int64_t lw_at = 0;
    static float lw = -1;
    if (g_real && g_ctl.water_known() && g_now - lw_at >= 1000 && std::fabs(g_ctl.water_ml() - lw) >= 0.5f) {
      lw_at = g_now, lw = g_ctl.water_ml();
      ESP_LOGI(TAG, "brew: water %.1f ml%s", lw, g_ctl.flowing(g_now) ? " (rising)" : "");
    }
    // checks 2 and 3: what the picture shows, each change once (pouring: the shower head's water; waiting: the
    // water rests, the dripper keeps dripping)
    static int lpic = -1;
    if (g_real && g_ctl.state() == State::Brewing && g_ctl.water_known() && g_ctl.pour_index() >= 0) {
      const int pic = g_ctl.flowing(g_now) ? 2 : 3;
      if (pic != lpic) {
        lpic = pic;
        ESP_LOGI(TAG, "brew: picture %s", pic == 2 ? "pouring (water rising)" : "waiting (water still; drip on)");
      }
    } else {
      lpic = -1;
    }
    // check 4: the end stays on the page after the link lets go
    static bool kept = false;
    const bool keep = g_ctl.state() == State::Released && (g_end == State::Completed || g_end == State::Stopped);
    if (keep && !kept) ESP_LOGI(TAG, "brew: the link let go; the page keeps \"%s\"", g_end == State::Completed ? "Enjoy" : "Stopped");
    kept = keep;
    if (g_real && g_ctl.pour_index() != lp) {
      lp = g_ctl.pour_index();
      ESP_LOGI(TAG, "brew: pour index %d", lp);
    }
  }
  follow_result();
}

const char *res(Result r) { return r == Result::Ok ? nullptr : result_name(r); }
const char *h_load_inner(const lib::Recipe &r) {
  if (gate::update_hold()) return "an update is installing";  // F1: the panel restarts in a moment
  if (manualsvc::active() || manualsvc::locked()) return result_name(Result::Busy);  // a manual page holds it
  if (g_real && !manualsvc::chosen_any()) return "no machine chosen";
  if (g_water.active() || (g_w && g_water.state() == State::Unknown)) return result_name(Result::Busy);
  if (lib::is_water_only(r)) {  // ADR-031: on the Brewer
    const State c = g_ctl.state();
    if (c != State::Released && c != State::Ready && c != State::Completed && c != State::Stopped && c != State::Failed)
      return result_name(Result::Busy);
    if (const char *why = WaterRun::check(r)) return why;
    if (g_real && ble_room() != GatedLink::Room::Ready) return GatedLink::kNoRoom;
    g_w = true;
    g_last_id = r.id;
    g_last_name = r.name;
    const Result x = g_water.load(r, g_now);
    return x == Result::Ok ? nullptr : g_water.reason().empty() ? result_name(x) : g_water.reason().c_str();
  }
  g_w = false;
  g_last_id = r.id;
  g_last_name = r.name;
  return res(g_ctl.load(r, g_now));
}
const char *h_load(const lib::Recipe &r) {  // every Brew tap is logged with its outcome (B02: a tap left no trace)
  const char *why = h_load_inner(r);
  ESP_LOGI(TAG, "brew tap: load (%s) cup %u, dose %.1f g, %u pours, grinder %s: %s", g_real ? "REAL" : "no machine",
           (unsigned)r.cup, r.dose_dg / 10.0, (unsigned)r.pours.size(), r.has(lib::kGrinderOn) ? "on" : "off",
           why ? why : "ok");
  return why;
}
const char *h_start() {
  if (g_w) {
    ESP_LOGW(TAG, "water: Start (the first pour, once)");
    return res(g_water.start(g_now));
  }
  if (g_ctl.load_only()) return g_ctl.start(g_now), "load-only test: nothing is started";
  return res(g_ctl.start(g_now));
}
const char *h_stop() {
  // F2: a lock from a real run while the real machine is not selected: a Stop would not reach the machine and
  // could show "Stopped" with no word from it. Nothing is sent; the machine is stopped from its own buttons.
  if (g_latched && !g_real) return "stop not sent";
  return g_w ? res(g_water.stop(g_now)) : res(g_ctl.stop(g_now));
}
void h_ack() {
  if (g_water.state() == State::Unknown) g_water.acknowledge_unknown(g_now);  // the owner looked at the machine
  if (g_latched) g_ctl.set_latch(&g_latch);  // a restored lock is cleared through the latch
  g_ctl.acknowledge_unknown(g_now);
  if (!g_real) g_ctl.set_latch(nullptr);
}
void h_view(ui::BrewView &v) {
  using P = ui::BrewPhase;
  switch (cur()) {
    case State::Released: v.phase = P::Idle; break;
    case State::Connecting: v.phase = P::Connecting; break;
    case State::Ready: v.phase = P::Idle; break;
    case State::Loading: v.phase = P::Loading; break;
    case State::Armed: v.phase = P::Armed; break;
    case State::Starting: v.phase = P::Starting; break;
    case State::Brewing: v.phase = P::Brewing; break;
    case State::Stopping: v.phase = P::Stopping; break;
    case State::Completed: v.phase = P::Done; break;
    case State::Stopped: v.phase = P::Stopped; break;
    case State::Failed: v.phase = P::Failed; break;
    case State::Unknown: v.phase = P::Unknown; break;
  }
  v.reason = g_w ? g_water.reason().c_str() : g_ctl.reason().c_str();
  v.simulated = !g_real;
  v.stage = activity_stage(g_ctl.activity());
  v.pour = cur_pour();
  if (g_w) {  // the Brewer: pouring while a pour runs, waiting between pours
    v.stage = g_water.state() == State::Brewing ? (g_water.pouring() ? 2 : 3) : 0;
    v.brewing_ms = g_brew_t0 < 0 ? -1 : (g_brew_t1 >= 0 ? g_brew_t1 : g_now) - g_brew_t0;
    return;
  }
  // the picture follows the water: pouring while the water reading rises, waiting between pours (the machine
  // reports one brewing activity for the whole run). Without a water reading, as before.
  if (g_ctl.state() == State::Brewing && g_ctl.water_known() && v.pour >= 0) v.stage = g_ctl.flowing(g_now) ? 2 : 3;
  v.brewing_ms = g_brew_t0 < 0 ? -1 : (g_brew_t1 >= 0 ? g_brew_t1 : g_now) - g_brew_t0;
  // a finished run stays finished on the page after the link lets go (first brew: the page turned to "not started")
  if (g_ctl.state() == State::Released && g_end == State::Completed) v.phase = ui::BrewPhase::Done;
  if (g_ctl.state() == State::Released && g_end == State::Stopped) v.phase = ui::BrewPhase::Stopped;
}
const ui::BrewHooks g_hooks = {h_load, h_start, h_stop, h_ack, h_view};
}  // namespace

bool busy() {
  if (g_water.active()) return true;
  const State s = g_ctl.state();
  return s != State::Released && s != State::Ready && s != State::Completed && s != State::Stopped && s != State::Failed;
}

void last_recipe(lib::Id &id, std::string &name) {
  id = g_last_id;
  name = g_last_name;
}

const ui::BrewHooks *start() {
  if (!g_timer) g_timer = lv_timer_create(tick_cb, 20, nullptr);
  if (!g_reallink.q) {
    g_reallink.q = xQueueCreate(4, 1);
    xTaskCreatePinnedToCore(real_worker, "brew_ble", 4096, nullptr, 3, nullptr, 1);  // with Bluetooth, core 1
  }
  g_ctl.set_latch(&g_latch);
  if (g_ctl.restore(esp_timer_get_time() / 1000)) ESP_LOGW(TAG, "a recipe run from before the restart: Unknown");
  if (!g_real) g_ctl.set_latch(nullptr);  // the latch is used by real runs only (set again when the switch turns on)
  ESP_LOGI(TAG, "machine controller: %s (Settings > Machine)", g_real ? "the real machine" : "no machine");
  return &g_hooks;
}

bool set_real(bool on, bool load_only) {
  if (g_water.active()) return false;
  const State s = g_ctl.state();
  if (s != State::Released && s != State::Failed && s != State::Completed && s != State::Stopped) return false;
  // on with no machine chosen is allowed: a brew then says "no machine chosen"
  if (!on) return false;
  g_load_only_wall = on && load_only;
  g_ctl.set_load_only(on && load_only);
  g_ctl.set_latch(on ? &g_latch : nullptr);
  ESP_LOGW(TAG, "recipe brewing: %s", !on ? "no machine" : load_only ? "THE REAL MACHINE, LOAD ONLY (no start, no quit)"
                                                                     : "THE REAL MACHINE (this session only)");
  return true;
}
bool real() { return g_real; }
// The link's state: no machine: not_set_up; the real machine: connected while a run holds
// the link, connecting while it opens, standby otherwise (the link is opened per brew).
const char *link_state() {
  if (!g_real) return "not_set_up";
  const State s = cur();
  if (s == State::Connecting) return "connecting";
  return g_ctl.linked() || g_water.linked() ? "connected" : "standby";
}
bool link_up() { return g_real && (g_ctl.linked() || g_water.linked()); }
bool link_opening() { return g_real && (cur() == State::Connecting || g_gated.waiting()); }
int water_ml() {
  if (g_real && g_w && g_water.pour_index() >= 0) return (int)(g_water.water_ml() + 0.5f);
  return g_real && g_ctl.water_known() ? (int)(g_ctl.water_ml() + 0.5f) : -1;
}
bool locked() { return g_latched || g_ctl.state() == State::Unknown || g_water.state() == State::Unknown; }
bool link_problem() { return locked() || cur() == State::Failed; }

}  // namespace xbp::machsvc
