// B3 (N6): schedules, the last results and the screen saver settings on the panel. Runs on the LVGL task.
#pragma once
#include <functional>
#include <string>

#include "xbp/recipe.hpp"
#include "xbp/sched.hpp"
#include "xbp/ui.hpp"

namespace xbp::plansvc {

void load();                         // /xbpn/schedules.txt and /xbpn/history.txt (needs storage started)
const ui::PlanHooks *hooks();        // for ui::set_plan()
void start();                        // the scheduler's tick, once a second (an LVGL timer); call under the display lock
// A brew's result (from the machine service): recorded only for runs that started.
void record_brew(sched::HOut out, const lib::Id &recipe, const std::string &name, bool simulated);
bool console(const char *line);      // diag console commands "sched ...", "hist", "saver ..."; false: not ours
// B5: read on the LVGL task only.
const sched::Plan &plan();
const sched::History &history();  // the last brew, the last scheduled outcome, the last missed (RAM only)
bool auto_on();                    // ADR-030's one switch for automatic schedules (read only)
// A change to the schedules from outside the screen (D47): `fn` changes the plan and returns true when
// it did; then the plan is saved (revisions bumped). A failed save puts everything back. false: nothing saved.
bool change(const std::function<bool(sched::Plan &)> &fn);
uint32_t brew_s(const lib::Id &id);  // the brew's length, for "ready by"

}  // namespace xbp::plansvc
