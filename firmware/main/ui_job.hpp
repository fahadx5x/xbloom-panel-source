// Work that must run on the LVGL task (the display lock held, an internal stack for flash), called from a background
// task whose stack is in PSRAM (B4, B5). Waits for it to finish.
#pragma once
#include <cstdint>
#include <functional>

namespace xbp::uijob {

// false: not run (no memory, or the LVGL task did not take it in time). Once the job has started it is always
// waited for, so what it captures by reference stays valid.
bool run(std::function<void()> fn, uint32_t timeout_ms = 30000);

}  // namespace xbp::uijob
