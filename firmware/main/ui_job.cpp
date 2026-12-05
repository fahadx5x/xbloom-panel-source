#include "ui_job.hpp"

#include <atomic>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "lvgl.h"
#include "xbp/display.hpp"

namespace xbp::uijob {
namespace {
struct Job {
  std::function<void()> fn;
  SemaphoreHandle_t done = nullptr;
  std::atomic<bool> started{false};
  std::atomic<int> refs{2};
};
void release(Job *j) {
  if (--j->refs == 0) {
    vSemaphoreDelete(j->done);
    delete j;
  }
}
void cb(void *p) {
  Job *j = (Job *)p;
  if (!j->started.exchange(true)) {  // the caller has not given up: run it
    j->fn();
    xSemaphoreGive(j->done);
  }
  release(j);
}
}  // namespace

bool run(std::function<void()> fn, uint32_t timeout_ms) {
  Job *j = new (std::nothrow) Job;
  if (!j) return false;
  j->fn = std::move(fn);
  j->done = xSemaphoreCreateBinary();
  if (!j->done) {
    delete j;
    return false;
  }
  {
    display::Guard g;
    if (lv_async_call(cb, j) != LV_RESULT_OK) {
      vSemaphoreDelete(j->done);
      delete j;
      return false;
    }
  }
  bool ran = xSemaphoreTake(j->done, pdMS_TO_TICKS(timeout_ms)) == pdTRUE;
  if (!ran && j->started.exchange(true)) {  // it is running now: wait for it (its captures live here)
    xSemaphoreTake(j->done, portMAX_DELAY);
    ran = true;
  }
  release(j);
  return ran;
}

}  // namespace xbp::uijob
