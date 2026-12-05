// B4 (N5b): the xBloom account on the panel: HTTPS, RSA bodies, the session in NVS, the sync in the background.
#pragma once
#include "xbp/ui.hpp"

namespace xbp::acctsvc {

void start();                         // after storage and the network
const ui::AccountHooks *hooks();      // for ui::set_account()
bool console(const char *line);       // "acct ..." diag commands; false: not ours

}  // namespace xbp::acctsvc
