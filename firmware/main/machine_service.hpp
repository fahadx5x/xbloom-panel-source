// N4 (B1): the machine controller on the panel, wired to the brew page. Call under display::lock().
#pragma once
#include "xbp/ui.hpp"

namespace xbp::machsvc {
const ui::BrewHooks *start();  // the hooks for ui::set_brew()
// B4: a brew is being prepared or running (connecting to brewing, stopping, or unknown): heavy work waits.
bool busy();
// B5: the recipe last loaded.
void last_recipe(lib::Id &id, std::string &name);
// B02: recipe brewing on the real machine, switched on by the console only (RAM, off at every start). Refused while a
// run is in progress or with no machine chosen.
bool set_real(bool on, bool load_only = false);
bool real();
const char *link_state();  // the link's state
int water_ml();
bool link_up();       // a real brew holds the link
bool link_opening();  // a real brew is opening it            // the water poured in the current real run, -1 none
bool locked();  // a recipe run's end is not known (latched, or Unknown): manual pages and new brews wait
bool link_problem();  // the last run failed or its end is unknown (for the status words only)
}
