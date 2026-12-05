// B2 (N5a): the panel's settings, the network service behind the Settings pages, and the status bar's clock and Wi-Fi.
#pragma once
#include "xbp/settings.hpp"
#include "xbp/ui.hpp"

namespace xbp::panel {

void load_settings();                 // /xbpn/settings.txt, defaults when missing (needs storage started)
cfg::Settings &settings();
bool save_settings();                 // false: not saved (read-only build or a write error)
ui::Lang lang();
bool start_network();                 // Wi-Fi and the clock (xbp::net)
const ui::SettingsHooks *settings_hooks();
void start_status_pump();             // an LVGL timer: every second, the clock and Wi-Fi state into the status bar

}  // namespace xbp::panel
