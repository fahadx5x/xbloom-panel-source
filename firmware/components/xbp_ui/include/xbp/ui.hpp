// The panel's UI (N2): the approved Rev 3 design rebuilt with new, light LVGL components (UI_UX_SPEC.md).
//
// Only the LVGL task calls into LVGL. Other tasks call these under display::lock() (N2), or post events (N3+).
// The UI never touches storage, the network or Bluetooth: it shows the data it is given (N2: demo data).
#pragma once
#include <cstddef>
#include <cstdint>

#include "lvgl.h"
#include "xbp/library_store.hpp"

namespace xbp::ui {

enum class Lang : uint8_t { Ar, En };
enum class Tab : uint8_t { Home, Recipes, Schedule };

struct Status {      // what the status bar shows; nothing here is invented by the UI
  const char *device = "XBLOOM";
  int link = 0;      // 0 not set up, 1 connected, 2 unknown
  int hh = -1, mm = -1;  // clock; -1 = no trusted time (shown as --:--)
  bool demo = true;  // demo data: a DEMO mark is shown
  int wifi = 0;       // 0 not connected (grey), 1 connected and the internet answers (green), 2 connecting or
                      // checking the internet (yellow), 3 connected but no internet (red)
  int mode = -1;
                      // (red: real machine chosen but none set up); -1: not given (the data badge, as before)
  int bt = -1;        // the machine's link: 0 none chosen (red), 1 chosen, link off as usual (blue, "Ready to
                      // connect": opened on demand), 2 connecting (yellow), 3 connected (green), 4 chosen, link off
                      // after a failure or with an unknown end (grey, "Not connected"); -1: not given
};

// Builds the screen and loads it. Calling it again (language change) builds a new screen, loads it and deletes
// the old one, so nothing is left behind.
void build(Lang lang, const Status &st);
void show_tab(Tab t);
Tab current_tab();
Lang language();
void set_status(const Status &st);

// Counts for the leak checks (N2 acceptance): LVGL objects on the active screen.
uint32_t object_count();
// Measurement aid (diag console "scroll"): scrolls My Recipes by dy pixels with LVGL's own scroll animation, the
// same redraw path as a finger drag's momentum.
void scroll_recipes(int dy);
// Measurement aid (diag console "uiflags"): leave elements out of recipe rows; takes effect at the next build().
void set_debug_flags(uint32_t flags);

// N3: the library My Recipes and the Home favourites show (nullptr = the N2 demo set), and the status-bar mark.
// Takes effect at the next build(). The store must outlive the UI and change only under display::lock().
void set_library(lib::Store *store, const char *badge);
// B3: what Settings > Data says about the library (the storage mode); nullptr: the badge text.
void set_data_label(const char *label);
// B4: the library changed underneath (a sync): My Recipes and Home's favourites follow. Under display::lock().
void library_changed();
// Filters My Recipes by a search (the store's search keys); "" shows all. Applies at once.
void set_query(const char *q);
size_t recipes_shown();
uint32_t recipe_binds();  // rows bound since the last bind_stats() (a row is bound when it comes into view)

// N3: the recipe screen (read-only). A tap on a row or a Home favourite opens it only through the ScrollGuard
// (no open while or right after scrolling). These calls are for the console and tests.
bool open_recipe_at(int pos);  // the recipe at position `pos` of My Recipes as filtered now
void close_recipe();
int recipe_open_pours();  // pours on the open recipe screen (0: none open)
bool recipe_open();
void tap_stats(uint32_t &taps, uint32_t &rejected, uint32_t &opened);  // since start
// N3 W1: where a favourite tapped on the recipe screen is saved (the flash library). nullptr = read-only: the heart
// only shows the state. Takes effect at the next build().
void set_save(lib::Err (*save)(lib::Recipe &));
bool toggle_favorite();  // the heart on the open recipe screen, for the console and tests; true if saved

// N3 W2: the recipe editor (the pencil on the recipe screen, "+ New" in My Recipes), after Rev 3's. Shown only with a
// save function; delete needs a remove function, a new recipe an id source. These take effect at the next build().
void set_remove(lib::Err (*remove)(const lib::Id &));
void set_new_id(lib::Id (*new_id)());
// For the console and tests; the screen's own buttons call the same code.
enum EditorField : int { kEdDose, kEdGrind, kEdRpm, kEdVolume, kEdTemp, kEdWait, kEdFlow };
bool editor_open(int pos);       // the recipe at position `pos` of My Recipes; -1 = a new recipe
bool editor_open_current();      // the recipe on the open recipe screen (the pencil)
bool editor_shown();
void editor_tab(int tab);        // 0 Basics, 1 Pours
void editor_set_name(const char *utf8);
void editor_step(int field, int times);  // + or − pressed `times` times (negative: −)
void editor_water(bool water_only);      // the recipe type choice
void editor_keyboard(bool on);
bool editor_save();              // false: refused (editor_error() says why) or the save failed
void editor_ask_delete();        // the confirmation dialog
bool editor_confirm_delete();    // "Delete" in the dialog
void editor_close();             // back, nothing saved
const char *editor_error();
void editor_stats(uint32_t &saves, uint32_t &failures, uint32_t &deletes);

// N4 (B1): the brew page. The start button of the recipe screen opens it and loads the recipe; brewing begins only
// on a second, explicit tap ("Start brewing"). Stop is shown in every active phase.
enum class BrewPhase : uint8_t { Idle, Connecting, Loading, Armed, Starting, Brewing, Stopping, Done, Stopped, Failed, Unknown };
struct BrewView {
  BrewPhase phase = BrewPhase::Idle;
  const char *reason = "";  // why it failed or is unknown, or the last machine fault (English; translated here)
  bool simulated = true;
  // B3: what the machine reports, for the page (nothing is made up): the stage and the pour from its notifications,
  // the time from the panel's clock since it reported brewing.
  int stage = 0;            // 0 none, 1 grinding, 2 pouring, 3 waiting, 4 another brewing activity
  int pour = -1;            // the pour reported, 0-based; -1 none yet
  int64_t brewing_ms = -1;  // since brewing was reported (frozen at the end); -1 not yet
};
struct BrewHooks {
  const char *(*load)(const lib::Recipe &r);  // nullptr: loading; else why it was refused
  const char *(*start)();
  const char *(*stop)();
  void (*acknowledge)();  // "I checked the machine" after an unknown result
  void (*view)(BrewView &v);
};
void set_brew(const BrewHooks *hooks);  // nullptr: the start button does nothing. Takes effect at the next build().
bool brew_open_current();  // the start button of the open recipe screen
bool brew_shown();
bool brew_press_main();    // the page's main button (start / close / I checked the machine), for the console
bool brew_press_stop();
bool brew_view(BrewView &v);  // false: no machine controller set

// N3: search in My Recipes (field + Arabic/English keyboard). The keyboard calls the same functions; these are for
// the console and tests. Typing applies the query 100 ms after the last change.
void search_open();
void search_close();                  // leaves search: title, chips and the full list come back
void search_type(const char *utf8);   // as keys typed at the caret
void search_backspace();
void search_done();                   // the OK key: hides the keyboard (leaves search if the field is empty)
bool search_active();
bool keyboard_shown();
void search_stats(uint32_t &keys, uint32_t &searches);  // keys pressed and queries applied, since the last build
uint32_t search_last_us();  // time the last query took to filter and bind the rows (drawing not included)
// Measurement: a microsecond clock (esp_timer on the panel), then the average and longest bind since the last call.
void set_clock(int64_t (*us)());
void bind_stats(uint32_t &avg_us, uint32_t &max_us);

// B2 (N5a): Settings, after Rev 3's: a tap on the machine name in the status bar opens the main list; Wi-Fi opens
// its own page (networks found, the one in use, a masked password field). The UI keeps no password: it is handed to
// join() once and wiped.
struct NetView {
  int state = 0;  // 0 not set up, 1 connecting, 2 connected, 3 lost (retrying), 4 failed
  int internet = 0;  // with 2: 0 checking, 1 answers, 2 down
  int fail = 0;   // with 4: 1 wrong password, 2 network not found, 3 other
  char ssid[33] = {};
  int rssi = 0;
  bool saved = false, nvs_ok = true, scanning = false, time_ok = false;
};
struct WifiNet {
  char ssid[33];
  int rssi;
  bool open;
};
struct SettingsHooks {
  void (*net)(NetView &v);
  bool (*scan)();
  int (*scan_results)(WifiNet *out, int max);  // -1 while scanning
  bool (*join)(const char *ssid, const char *pass);
  void (*forget)();
  void (*set_lang)(Lang l);  // saves the choice; the UI rebuilds itself in the new language
  const char *version;
  bool simulated;
};
void set_settings(const SettingsHooks *hooks);
bool settings_open();         // the main list
bool settings_page(int page);  // 0 main, 1 Wi-Fi
int settings_shown();          // -1 none; 0 main, 1 Wi-Fi, 2 the Wi-Fi password, 3 unused, 4 saver, 5 sleep hours, 6 account,
                               // 7-8 not in this build, 9 software update, 10 machine
void settings_close();
void settings_language();      // the Language button: switch, save through set_lang, rebuild, show Settings again
// For tests only (never on the panel console: a password must not go through a log):
bool wifi_pick(const char *ssid);  // the password page for this network
void wifi_type(const char *utf8);
bool wifi_connect_press();

// B3 (N6): schedules, coffee time, screen saver and sleep hours. Gate S (automatic thermal start)
// is off: a due schedule shows "coffee time"; the brew page then waits for the usual explicit start.
struct SchedView {
  uint32_t id = 0;
  lib::Id recipe;
  char name[65] = {};  // optional label (D24)
  bool ack_ok = false;  // the setup confirmation is current (recipe unchanged since); else it waits for one
  uint8_t hh = 0, mm = 0, days = 0;  // days: bit 0 Saturday ... bit 6 Friday; 0 once
  bool ready = false, paused = false, skip_next = false;
  int next_in_min = -1;  // minutes until it fires; -1 none or no trusted clock
  // ADR-030: automatic start
  bool autorun = false;   // set to start by itself (else: alert only, "coffee time")
  bool armed = false;     // its next occurrence is armed by a setup confirmation
  bool auto_on = false;   // automatic schedules are on for the panel
  uint8_t last_why = 0;   // how its last automatic occurrence went (AutoWhy below; 0 nothing to say)
};
// ADR-030: why an automatic start did or did not happen (the same values as sched::AutoWhy)
enum AutoWhyUi : int { AW_NONE = 0, AW_STARTED, AW_OFF, AW_NOT_ARMED, AW_CLOCK, AW_NO_MACHINE, AW_BUSY, AW_UNKNOWN,
                       AW_PENDING, AW_STORAGE, AW_LOAD_FAILED, AW_NOT_LOADED, AW_START_REFUSED, AW_INTERRUPTED,
                       AW_REAL_LOCKED };
struct SchedEdit {
  uint32_t id = 0;  // 0: a new schedule
  lib::Id recipe;   // empty: not chosen yet (D24)
  char name[65] = {};
  bool confirm = false;  // «أكدت التجهيز، فعّل الموعد»: record the confirmation for this recipe now
  uint8_t hh = 7, mm = 0, days = 0;
  bool ready = false, paused = false, skip_next = false;
  bool autorun = false;  // ADR-030: start by itself; with confirm, the next occurrence is armed
};
struct SaverCfg {  // Rev 3's (a39)
  uint8_t mode = 0;  // when idle: 0 the clock, 1 the screen off, 2 nothing
  uint8_t idle_min = 5;   // 1, 2, 5, 10 or 30
  uint8_t off_after = 30; // minutes on the clock before the screen goes off: 0 never, 15, 30, 60
  uint8_t style = 0;      // 0 digital, 1 with the day, 2 hands
  uint8_t color = 0;      // one of six clock colours
  bool quiet_on = false;
  uint16_t from = 23 * 60, to = 6 * 60;  // sleep hours, minutes after midnight
};
struct PlanHooks {
  int (*list)(SchedView *out, int max);
  const char *(*save)(SchedEdit &e);  // nullptr: saved (e.id set); else why ("full", "storage")
  bool (*remove)(uint32_t id);
  void (*coffee_accepted)(uint32_t sid);
  void (*saver_get)(SaverCfg &c);
  void (*saver_set)(const SaverCfg &c);
  void (*backlight)(int pct);
  bool (*now)(int &hh, int &mm, int &wday_sat0, int &day, int &month, int &year);  // false: no trusted time
  uint32_t (*brew_seconds)(const lib::Id &recipe);  // for the estimated start of "Ready by"
  // ADR-030: automatic start (nullptr: not offered)
  bool (*auto_get)();                // automatic schedules on for the panel
  void (*auto_set)(bool on);         // the one switch for all of them
  bool (*auto_before_start)();       // the brew page reached Armed: true = send Start now (once; the attempt is saved)
  void (*auto_result)(int why);      // AW_STARTED, AW_START_REFUSED or AW_NOT_LOADED
};
void set_plan(const PlanHooks *hooks);  // takes effect at the next build()
void plan_changed();                    // the schedules changed: the Schedule page and Home's next line follow
bool coffee_time(uint32_t sid, const lib::Id &recipe, int auto_why = 0);  // a due schedule: "coffee time" (wakes the
                                                                         // screen); auto_why: why it did not start by itself
// ADR-030: a scheduled automatic brew. The brew page opens and loads; once the machine reports the recipe loaded,
// PlanHooks::auto_before_start decides, and Start is sent once. nullptr: loading; else why not.
const char *brew_scheduled(const lib::Id &id);
void brew_auto_cancel();  // the attempt ran out of time: no Start; the loaded recipe is quit
bool sched_auto_toggle();  // the Schedule page's switch for all automatic schedules (as a tap)
void sched_set_auto(bool on);  // the form's Alert only / Start automatically (as a tap)
bool coffee_shown();
bool coffee_brew();      // its Brew button: the brew page with the recipe loaded; nothing starts by itself
void coffee_dismiss();
// For the console and tests; the screen's own buttons call the same code.
bool sched_new(int pos);  // the schedule form for the recipe at My Recipes position pos (-1: no recipe yet)
bool sched_edit(uint32_t id);    // the form for a saved schedule ("Edit", "Review, activate")
bool sched_detail(uint32_t id);  // the schedule's own page (a26)
bool sched_detail_shown();
bool sched_detail_action(int k);   // 0 skip next / undo, 1 edit, 2 pause (or review and activate), 3 cancel (asks)
void sched_cancel_answer(bool yes);
bool sched_editor_shown();
void sched_set(int hh, int mm, int days, bool ready);
void sched_set_name(const char *utf8);
void sched_minute_step(int dir);  // the form's one-minute arrows
bool sched_save_press();          // «أكدت التجهيز، فعّل الموعد»
void sched_close();
bool sched_pick_begin();          // the recipe list over the form (a28)
bool sched_picking();
bool sched_pick(int n);           // the n-th recipe in that list (favourites first)
// B4: the xBloom account (Settings), as Rev 3's a32-a34.
struct AccountView {
  int state = 0;  // 0 signed out, 1 signed in, 2 the session expired
  char email[96] = {};
  char error[96] = {};      // the detail (English, for the log and the console); the page shows err_kind
  int err_kind = 0;         // 0 none, 1 no connection, 2 wrong email or password, 3 session expired, 4 sync unfinished
  char last_sync[24] = {};  // "07:30", or empty
  int created = 0, shared = 0, conflicts = 0;
  int64_t last_sync_s = 0;
  bool busy = false, waiting_brew = false, mock = false;
  // B02: the first sync with this account, counted and waiting for Sync now
  bool preview = false;
  int pv_receive = 0, pv_send = 0, pv_test = 0;
};
struct AccountHooks {
  void (*view)(AccountView &v);
  bool (*sign_in)(const char *email, const char *password);  // the password is copied once and wiped by the caller
  void (*sign_out)();
  bool (*sync)();
};
void set_account(const AccountHooks *hooks);  // takes effect at the next build()
// B7: software update (Settings), as Rev 3's a37 (check) and a38 (a version found, Install).
struct UpdateView {
  int phase = 0;  // 0 idle, 1 checking, 2 up to date, 3 found, 4 installing, 5 restarting, 6 failed
  int err = 0;    // 1 no network, 2 no release yet, 3 release server or reply, 4 a brew runs, 5 memory, 6 image refused,
                  // 7 slot not written, 8 not for this panel / draft / pre-release
  int progress = 0;
  char now[32] = {}, next[32] = {};
  bool mock = false;
};
struct UpdateHooks {
  void (*view)(UpdateView &v);
  bool (*check)();
  bool (*install)();
};
void set_update(const UpdateHooks *hooks);  // takes effect at the next build()
bool update_press(int k);                   // the console: 0 check, 1 install
bool account_sign_in_press(const char *email, const char *pass);
// B3: the manual Grinder / Brewer / Scale pages (Rev 3 a21-a24), from Home's tiles. Nothing reaches the machine before
// B02: Play and Tare say so; readings show "--".
bool manual_open(int kind);  // 0 grinder, 1 brewer, 2 scale
bool manual_shown();
void manual_close();
bool manual_play();  // the page's Play / Stop (the console); false: nothing was sent
bool manual_tare();  // the scale page's T (the console)

// B02 FreeSolo: the manual pages over the real link (manual_service.cpp). Every call answers at once: nullptr, or why
// not (English; the page translates the known ones). Nothing is sent before a machine is chosen in Settings > Machine.
struct ManualView {
  int state = 0;  // 0 off, 1 connecting, 2 working, 3 ready, 4 pouring or grinding, 5 stopping, 6 failed, 7 unknown
  bool chosen = false;  // a machine is chosen (Settings > Machine)
  bool weight_ok = false, water_ok = false, done = false, auto_stopped = false;
  float weight_g = 0, water_ml = 0;
  int64_t run_ms = -1;  // since the pour or grind started, frozen at its end; -1 none
  char reason[48] = {};
};
struct ManualHooks {
  const char *(*open)(int kind, int grind_size, int rpm);  // kind: 0 grinder, 1 brewer, 2 scale
  const char *(*tare)();
  const char *(*pour)(float volume_ml, float temp_c, float flow, int pattern);  // pattern in xBloom's numbering
  const char *(*grind)();
  const char *(*stop)();
  const char *(*set_grinder)(int grind_size, int rpm);
  void (*close)();
  void (*view)(ManualView &v);
  void (*ack)();  // Unknown (7): the owner checked the machine; the lock ends (it outlives the page and a restart)
};
void set_manual(const ManualHooks *hooks);

// B02: Settings > Machine, after the Wi-Fi page's layout (a31): the machine in use (Forget), then the xBloom machines
// heard. The choice is saved on the panel (approved by the owner, 2026-11-23).
struct MachineSeen {
  char addr[18];
  char name[30];
  int rssi;
};
struct MachineView {
  bool chosen = false, scanning = false, scan_failed = false;
  bool real = false;
  char addr[18] = {};
  char name[30] = {};
};
struct MachineHooks {
  bool (*scan)();
  int (*results)(MachineSeen *out, int max);
  bool (*pick)(int i);
  void (*forget)();
  void (*view)(MachineView &v);
  bool (*set_real)(bool real);  // false: refused (a brew in progress); the choice is saved
};
void set_machine(const MachineHooks *hooks);
bool machine_pick(int i);
bool saver_show(int mode);  // shows the saver now (preview); -1: the saved mode
bool saver_shown();
void saver_wake();

}  // namespace xbp::ui
