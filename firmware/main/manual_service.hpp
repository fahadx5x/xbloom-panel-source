// B02 FreeSolo: the manual Grinder, Brewer and Scale pages over Bluetooth, and Settings > Machine. Call under
// display::lock().
#pragma once
#include "xbp/ble_link.hpp"
#include "xbp/ui.hpp"

namespace xbp::manualsvc {
const ui::ManualHooks *start();          // the hooks for ui::set_manual()
const ui::MachineHooks *machine_hooks();  // the hooks for ui::set_machine()
bool active();  // a manual page holds the link (or is opening it): the recipe brew waits
// The manual lock (audit P0): a pour or grind was sent and its end is not known, or Unknown. Saved on flash, so it
// holds after the link is gone and across a restart. Safe to read from any task. No update installs while it holds.
bool locked();
bool link_problem();  // the last page's link failed, or its end is unknown (for the status words only)
bool chosen(ble::Pin &p);  // the machine chosen in Settings > Machine; false: none
bool chosen_any();
int bt_state();  // for the status bar: 0 none chosen, 1 chosen, link off, 2 connecting, 3 connected
}  // namespace xbp::manualsvc
