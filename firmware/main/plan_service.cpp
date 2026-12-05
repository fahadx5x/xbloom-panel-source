#include "sdkconfig.h"
#include "plan_service.hpp"

#include "machine_service.hpp"
#include "manual_service.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include "esp_log.h"
#include "esp_timer.h"
#include "lvgl.h"
#include "panel_services.hpp"
#include "xbp/board.hpp"
#include "xbp/display.hpp"
#include "xbp/net.hpp"
#include "xbp/radio_gate.hpp"
#include "xbp/sched_auto.hpp"
#include "xbp/storage.hpp"

namespace xbp::plansvc {
namespace {
constexpr const char *TAG = "plan";
constexpr const char *kSchedFile = "schedules.txt", *kHistFile = "history.txt";
sched::Plan g_plan;
sched::Engine g_engine;
sched::History g_hist;
bool g_sched_ok = true;  // the schedules file was read (or there was none); false: damaged, kept aside
uint32_t g_scheduled_sid = 0;  // the schedule whose "coffee time" led to the brew in progress

// ---- ADR-030: automatic start (the rules: sched_auto.hpp)
constexpr const char *kAutoFile = "sched_auto_on.txt", *kAttemptFile = "sched_attempt.txt";
bool g_auto_on = false;  // the one switch for all automatic schedules; off on a new panel (F4, priority 2)
// The real machine: approved for automatic start by the owner after the supervised tests (water and coffee, both
// passed, 2026-11-27): the session lock is gone for good. Every other ADR-030 gate stays.
sched::AutoDriver g_auto;
bool clock_synced() {  // set over the network since the start (a clock only kept over a restart is not enough)
  net::Status s;
  net::status(s);
  return s.time_synced;
}
sched::AutoCheck auto_check() {
  sched::AutoCheck c;
  c.global_on = g_auto_on;
  c.clock_synced = clock_synced();
  c.machine_chosen = !machsvc::real() || manualsvc::chosen_any();
  c.real_allowed = true;  // approved (the owner, 2026-11-27)
  c.busy = machsvc::busy() || manualsvc::active() || gate::update_hold();  // F1: an update is installing
  c.unknown = machsvc::locked() || manualsvc::locked();
  return c;
}
bool save_attempt(const sched::Attempt &a) {
  const bool ok = storage::small_write(kAttemptFile, sched::encode_attempt(a));
  ESP_LOGI(TAG, "auto: attempt schedule %u target %lld phase %u (%s)%s", (unsigned)a.sid, (long long)a.target_min,
           (unsigned)a.phase, sched::auto_why_name(a.why), ok ? "" : " NOT SAVED");
  return ok;
}
sched::AutoDriver::Env auto_env() {
  sched::AutoDriver::Env e;
  e.check = [](const sched::Schedule &) { return auto_check(); };
  e.save = save_attempt;
  e.open_brew = [](const lib::Id &id) { return ui::brew_scheduled(id); };
  return e;
}

int64_t local_now() {  // local seconds, or -1 without a trusted clock
  struct tm t;
  if (!net::local_time(t)) return -1;
  return sched::days_from_civil(t.tm_year + 1900, t.tm_mon + 1, t.tm_mday) * 86400 + t.tm_hour * 3600 + t.tm_min * 60 +
         t.tm_sec;
}
bool recipe_ok(const lib::Id &id) {
  if (!storage::library_ready()) return false;
  const int r = storage::library().find(id);
  return r >= 0 && !(storage::library().row((size_t)r).flags & lib::kDeleted);
}
// A schedule may run only while its recipe is the one the owner confirmed (D11): same revision, same coffee weight.
bool runnable(const sched::Schedule &s) {
  if (!s.acked || !recipe_ok(s.recipe)) return false;
  const lib::Row &r = storage::library().row((size_t)storage::library().find(s.recipe));
  return r.revision == s.ack_rev && r.dose_dg == s.ack_dose_dg;
}
std::string recipe_name(const lib::Id &id) {
  if (!recipe_ok(id)) return "";
  return std::string(storage::library().name((size_t)storage::library().find(id)));
}
uint32_t brew_seconds(const lib::Id &id) {  // for "ready by": grinding, the pours at their flow, the waits
  lib::Recipe r;
  if (!recipe_ok(id) || storage::library().load(id, r) != lib::Err::Ok) return 240;
  uint32_t s = r.has(lib::kGrinderOn) ? 30 : 5;
  for (const lib::Pour &p : r.pours) s += (p.flow_d ? p.volume_dml / p.flow_d : 20) + p.pause_s;
  return s;
}
std::vector<std::pair<uint32_t, uint32_t>> g_seen;  // B5 (D47): each schedule's content when last saved
bool save_schedules() {
  sched::bump_revs(g_plan.items, g_seen);
  const bool ok = storage::small_write(kSchedFile, sched::encode(g_plan.items, g_plan.next_id));
  if (!ok) ESP_LOGW(TAG, "schedules NOT saved");
  return ok;
}
// The last results, in RAM only, at most 3 entries: the last brew's result, the last scheduled outcome and the last
// missed schedule (a missed or skipped occurrence no longer wipes the last brew's result). Nothing is saved.

void add_history(sched::HOut out, const lib::Id &id, std::string name, bool scheduled, bool simulated, uint16_t count) {
  sched::Entry e;
  e.at_s = local_now() > 0 ? local_now() : 0;
  e.recipe = id;
  e.name = std::move(name);
  e.out = out;
  e.scheduled = scheduled;
  e.simulated = simulated;
  e.count = count;
  g_hist = sched::last_results(g_hist, std::move(e));
}

// One scheduler tick at local time now_s (-1: no trusted clock). The schedules are saved before anything is shown.
void tick_at(int64_t now_s) {
  std::vector<sched::Fired> out;
  bool changed = false;
  g_engine.tick(g_plan.items, now_s, runnable, out, changed);
  // F3: an occurrence is acted on only once it is saved as handled; not saved (flash refused): no automatic start
  // (a restart could offer the same occurrence again). The alert is still shown.
  const bool saved = !changed || save_schedules();
  for (const sched::Fired &f : out) {
    ESP_LOGI(TAG, "schedule %u: %s (x%u)", (unsigned)f.sid,
             f.out == sched::Out::Due ? "due" : f.out == sched::Out::Missed ? "missed" : f.out == sched::Out::Skipped ? "skipped" : "blocked",
             (unsigned)f.count);
    if (f.out == sched::Out::Due && f.autorun) {  // ADR-030
      sched::Schedule tmp;  // the schedule as it fired (a one-time schedule is already gone from the plan)
      tmp.id = f.sid, tmp.recipe = f.recipe, tmp.autorun = true, tmp.armed_target = f.armed_target;
      sched::AutoWhy w = sched::AutoWhy::Storage;
      if (saved) w = g_auto.due(tmp, f.target_min, esp_timer_get_time() / 1000, auto_env());
      else tmp.armed_target = -1, tmp.last_why = (uint8_t)w;
      for (sched::Schedule &x : g_plan.items)
        if (x.id == f.sid) x.armed_target = tmp.armed_target, x.last_why = tmp.last_why;
      save_schedules();
      ESP_LOGW(TAG, "auto: schedule %u at its time: %s", (unsigned)f.sid,
               w == sched::AutoWhy::None ? "LOADING (Start follows once the machine confirms the recipe)" : sched::auto_why_name(w));
      if (w == sched::AutoWhy::None) {
        g_scheduled_sid = f.sid;
      } else {
        ui::coffee_time(f.sid, f.recipe, (int)w);  // the usual alert, with the reason
        if (w != sched::AutoWhy::NotArmed) add_history(sched::HOut::Blocked, f.recipe, recipe_name(f.recipe), true, false, 1);
      }
    } else if (f.out == sched::Out::Due) ui::coffee_time(f.sid, f.recipe);
    else
      add_history(f.out == sched::Out::Missed ? sched::HOut::Missed : f.out == sched::Out::Skipped ? sched::HOut::Skipped : sched::HOut::Blocked,
                  f.recipe, recipe_name(f.recipe), true, false, f.count);
  }
  if (changed || !out.empty()) ui::plan_changed();
}
void tick_cb(lv_timer_t *) {
  static int n = 0;
  if (g_auto.overdue(esp_timer_get_time() / 1000)) {  // the machine never confirmed the recipe: no Start
    ESP_LOGW(TAG, "auto: the machine did not confirm the recipe in time: no Start");
    ui::brew_auto_cancel();
    g_auto.finished(sched::AutoWhy::NotLoaded, auto_env());
  }
  tick_at(local_now());
  if (++n % 30 == 0) ui::plan_changed();  // "in N min" moves on
}

// ---- hooks for the UI
int h_list(ui::SchedView *out, int max) {
  const int64_t now = local_now();
  int n = 0;
  for (const sched::Schedule &s : g_plan.items) {
    if (n >= max) break;
    ui::SchedView &v = out[n++];
    v.id = s.id, v.recipe = s.recipe, v.hh = s.hh, v.mm = s.mm, v.days = s.days, v.ready = s.ready;
    v.paused = s.paused, v.skip_next = s.skip_next;
    snprintf(v.name, sizeof v.name, "%s", s.name.c_str());
    v.ack_ok = runnable(s);
    v.autorun = s.autorun, v.armed = sched::armed_for_next(s, now), v.auto_on = g_auto_on, v.last_why = s.last_why;
    const sched::Next nx = sched::next_of(s, now);
    v.next_in_min = nx.valid && now >= 0 ? (int)((nx.fire_s - now + 59) / 60) : -1;
  }
  return n;
}
const char *h_save(ui::SchedEdit &e) {
  sched::Schedule s;
  if (e.id) {
    const sched::Schedule *x = g_plan.find(e.id);
    if (!x) return "storage";
    s = *x;
  }
  s.recipe = e.recipe, s.hh = e.hh, s.mm = e.mm, s.days = e.days, s.ready = e.ready, s.paused = e.paused;
  s.skip_next = e.skip_next;
  s.name = e.name;
  s.dur_s = brew_seconds(e.recipe);
  s.autorun = e.autorun;
  if (e.confirm) {  // «أكدت التجهيز، فعّل الموعد»: what was confirmed, so a later recipe change asks again
    if (!recipe_ok(e.recipe)) return "storage";
    const lib::Row &r = storage::library().row((size_t)storage::library().find(e.recipe));
    s.acked = true, s.ack_rev = r.revision, s.ack_dose_dg = r.dose_dg, s.paused = false;
  }
  if (!g_plan.upsert(s, local_now())) return "full";
  e.id = s.id;
  if (e.confirm && s.autorun)  // ADR-030: the confirmation arms the next occurrence only
    for (sched::Schedule &x : g_plan.items)
      if (x.id == s.id) {
        const bool armed = sched::arm_next(x, local_now());
        ESP_LOGI(TAG, "auto: schedule %u %s", (unsigned)x.id, armed ? "armed for its next time" : "NOT armed (no trusted clock)");
      }
  return save_schedules() ? nullptr : "storage";
}
bool h_remove(uint32_t id) { return g_plan.remove(id) && save_schedules(); }
void h_accepted(uint32_t sid) { g_scheduled_sid = sid; }
void h_saver_get(ui::SaverCfg &c) {
  const cfg::Settings &s = panel::settings();
  c.mode = s.saver, c.idle_min = s.idle_min, c.quiet_on = s.quiet_on, c.from = s.quiet_from, c.to = s.quiet_to;
  c.off_after = s.off_after, c.style = s.clock_style, c.color = s.clock_color;
}
void h_saver_set(const ui::SaverCfg &c) {
  cfg::Settings &s = panel::settings();
  s.saver = c.mode, s.idle_min = c.idle_min, s.quiet_on = c.quiet_on, s.quiet_from = c.from, s.quiet_to = c.to;
  s.off_after = c.off_after, s.clock_style = c.style, s.clock_color = c.color;
  panel::save_settings();
}
void h_backlight(int pct) { board::backlight(pct); }
bool h_now(int &hh, int &mm, int &wd, int &d, int &mo, int &y) {
  struct tm t;
  if (!net::local_time(t)) return false;
  hh = t.tm_hour, mm = t.tm_min, d = t.tm_mday, mo = t.tm_mon + 1, y = t.tm_year + 1900;
  wd = sched::weekday_sat0(sched::days_from_civil(y, mo, d));
  return true;
}
bool h_auto_get() { return g_auto_on; }
void h_auto_set(bool on) {
  if (!storage::small_write(kAutoFile, on ? "1\n" : "0\n")) ESP_LOGW(TAG, "auto switch NOT saved");
  g_auto_on = on;
  ESP_LOGW(TAG, "auto: all automatic schedules %s", on ? "ON" : "OFF");
}
bool h_auto_before_start() {  // the brew page reached Armed (the machine confirmed the recipe)
  sched::AutoWhy why;
  const bool go = g_auto.before_start(auto_check(), auto_env(), why);
  ESP_LOGW(TAG, "auto: recipe confirmed by the machine: %s", go ? "SENDING START (once)" : sched::auto_why_name(why));
  return go;
}
void h_auto_result(int w) {
  g_auto.finished((sched::AutoWhy)w, auto_env());
  ESP_LOGW(TAG, "auto: %s", sched::auto_why_name((sched::AutoWhy)w));
  if (w != (int)sched::AutoWhy::Started)
    for (sched::Schedule &x : g_plan.items)
      if (x.id == g_auto.attempt().sid) x.last_why = (uint8_t)w, save_schedules();
}
const ui::PlanHooks g_hooks = {h_list, h_save, h_remove, h_accepted,
                               h_saver_get, h_saver_set, h_backlight, h_now, brew_seconds,
                               h_auto_get, h_auto_set, h_auto_before_start, h_auto_result};
}  // namespace

void load() {
  std::string t;
  if (storage::small_read(kSchedFile, t)) {
    std::vector<sched::Schedule> v;
    uint32_t nid = 1;
    if (sched::decode(t, v, nid)) {
      g_plan.items.swap(v);
      g_plan.next_id = nid;
      sched::bump_revs(g_plan.items, g_seen);  // revisions kept; a file from before them starts at 1
    } else {  // damaged: keep it aside, start with none (nothing that ran is run again)
      g_sched_ok = false;
      storage::small_write("schedules.bad", t);
      ESP_LOGW(TAG, "schedules file damaged: kept as schedules.bad, starting with none");
    }
  }
  if (storage::small_read(kHistFile, t) && !t.empty()) {  // the old history file: emptied once (the owner asked)
    const bool ok = storage::small_write(kHistFile, "");
    ESP_LOGI(TAG, "brewing history removed (%u bytes)%s", (unsigned)t.size(), ok ? "" : " NOT emptied");
  }
  {
    const bool read = storage::small_read(kAutoFile, t);
    g_auto_on = sched::auto_switch_from_file(read, t);  // F4: no file: off
  }
  sched::Attempt a;
  if (storage::small_read(kAttemptFile, t) && sched::decode_attempt(t, a)) {
    sched::HOut out;
    if (sched::close_at_boot(a, out)) {  // never resumed or retried
      ESP_LOGW(TAG, "auto: attempt of schedule %u was open at the restart: closed (%s)", (unsigned)a.sid,
               out == sched::HOut::Unknown ? "Start may have been sent: check the machine" : "nothing was started");
      storage::small_write(kAttemptFile, sched::encode_attempt(a));
      add_history(out, a.recipe, recipe_name(a.recipe), true, !machsvc::real(), 1);
      for (sched::Schedule &x : g_plan.items)
        if (x.id == a.sid) x.last_why = (uint8_t)sched::AutoWhy::Interrupted;
    }
    g_auto.restore(a);
  }
  ESP_LOGI(TAG, "automatic schedules: %s", g_auto_on ? "on" : "off");
  ESP_LOGI(TAG, "%u schedules, %u history entries", (unsigned)g_plan.items.size(), (unsigned)g_hist.entries().size());
}
const sched::Plan &plan() { return g_plan; }
bool change(const std::function<bool(sched::Plan &)> &fn) {
  const sched::Plan before = g_plan;
  const auto seen = g_seen;
  if (!fn(g_plan)) return false;
  if (!save_schedules()) {
    g_plan = before, g_seen = seen;
    return false;
  }
  ui::plan_changed();
  return true;
}
uint32_t brew_s(const lib::Id &id) { return brew_seconds(id); }
const sched::History &history() { return g_hist; }
bool auto_on() { return g_auto_on; }

const ui::PlanHooks *hooks() { return &g_hooks; }
void start() { lv_timer_create(tick_cb, 1000, nullptr); }

void record_brew(sched::HOut out, const lib::Id &recipe, const std::string &name, bool simulated) {
  add_history(out, recipe, name, g_scheduled_sid != 0, simulated, 1);
  g_scheduled_sid = 0;
}

bool console(const char *line) {
  if (!strcmp(line, "sched") || !strcmp(line, "sched list")) {
    display::Guard g;
    const int64_t now = local_now();
    printf("[sched] %u schedules (next id %u), clock %s, file %s\n", (unsigned)g_plan.items.size(), (unsigned)g_plan.next_id,
           now >= 0 ? "trusted" : "not trusted", g_sched_ok ? "ok" : "damaged (kept aside)");
    for (const sched::Schedule &s : g_plan.items) {
      const sched::Next nx = sched::next_of(s, now);
      printf("[sched]  id %u %02u:%02u days %02x %s%s%s dur %us last %lld first %lld next %lld | confirmed %d current %d | name %u bytes\n",
             (unsigned)s.id, s.hh, s.mm, s.days, s.ready ? "ready" : "start", s.paused ? " paused" : "",
             s.skip_next ? " skip" : "", (unsigned)s.dur_s, (long long)s.last_target, (long long)s.first_s,
             nx.valid ? (long long)nx.fire_s : -1LL, s.acked, runnable(s), (unsigned)s.name.size());
    }
    return true;
  }
  if (!strcmp(line, "sched auto")) {  // ADR-030: the state of automatic start
    display::Guard g;
    const sched::AutoCheck c = auto_check();
    const sched::Attempt &a = g_auto.attempt();
    printf("[auto] switch %s | clock synced %d | machine %s chosen %d | busy %d unknown %d | attempt sid %u phase %u %s\n",
           g_auto_on ? "on" : "off", c.clock_synced, machsvc::real() ? "REAL" : "none", c.machine_chosen, c.busy, c.unknown,
           (unsigned)a.sid, (unsigned)a.phase, sched::auto_why_name(a.why));
    printf("[auto] bluetooth words: state %d | brew problem %d | manual problem %d\n", manualsvc::bt_state(),
           machsvc::link_problem(), manualsvc::link_problem());
    const int64_t now = local_now();
    for (const sched::Schedule &s : g_plan.items)
      printf("[auto]  id %u autorun %d armed %lld (for next %d) last %s\n", (unsigned)s.id, s.autorun,
             (long long)s.armed_target, sched::armed_for_next(s, now), sched::auto_why_name((sched::AutoWhy)s.last_why));
    return true;
  }
  if (!strcmp(line, "hist")) {
    printf("[hist] %u entries\n", (unsigned)g_hist.entries().size());
    return true;
  }
  return false;
}

}  // namespace xbp::plansvc
