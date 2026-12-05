// The serial console in a Production build (1.0.0-rc1, the owner 2026-11-29): diagnosis that only reads, plus the
// update's own safe recovery step. Nothing here sends to the machine, opens a brew or a manual page, clears or skips a
// lock, changes a schedule or a setting, restarts the panel by itself, or signs in. Every other console command is
// answered "not in this build". Portable, host-tested.
#pragma once
#include <cstring>

namespace xbp::console {

inline bool production_command(const char *line) {
  static const char *const kAllowed[] = {
      "help",  "heap",  "tasks", "stat", "time", "wifi", "cfg",        "lib",
      "sched", "sched list", "sched auto", "hist", "acct", "ota", "ota check",
      "ota boot app0",  // recovery: back to the slot USB flashing writes; refused unless the machine side is quiet
  };
  if (!line) return false;
  for (const char *a : kAllowed)
    if (!std::strcmp(line, a)) return true;
  return false;
}

}  // namespace xbp::console
