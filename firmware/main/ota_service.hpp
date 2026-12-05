// B7 (N8): software update over Wi-Fi (Rev 3's D50). Only when the user taps Check and then
// Install; never automatic.
#pragma once
#include "xbp/ui.hpp"

namespace xbp::otasvc {

void start();                     // after the network; also arms the rollback test aid if it was set
const ui::UpdateHooks *hooks();   // for ui::set_update()
bool console(const char *line);   // "ota ..." diag commands; false: not ours

}  // namespace xbp::otasvc
