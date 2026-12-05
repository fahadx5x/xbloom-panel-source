#include "xbp/board.hpp"

#include "driver/gpio.h"
#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace xbp::board {
namespace {
constexpr const char *TAG = "board";
constexpr gpio_num_t kSda = GPIO_NUM_15, kScl = GPIO_NUM_16, kTouchPower = GPIO_NUM_1;
constexpr uint8_t kHelperAddr = 0x30, kTouchAddr = 0x5D;
constexpr uint8_t kBacklightOff = 245, kTouchWake = 250;
constexpr int kTimeoutMs = 50;

i2c_master_bus_handle_t g_bus = nullptr;
i2c_master_dev_handle_t g_helper = nullptr;
int g_percent = 0;

esp_err_t helper_write(uint8_t v) {
  return g_helper ? i2c_master_transmit(g_helper, &v, 1, kTimeoutMs) : ESP_ERR_INVALID_STATE;
}
bool present(uint8_t addr) { return i2c_master_probe(g_bus, addr, kTimeoutMs) == ESP_OK; }
}  // namespace

esp_err_t init(Status *out) {
  Status st;
  i2c_master_bus_config_t bc = {};
  bc.i2c_port = I2C_NUM_0;
  bc.sda_io_num = kSda;
  bc.scl_io_num = kScl;
  bc.clk_source = I2C_CLK_SRC_DEFAULT;
  bc.glitch_ignore_cnt = 7;
  bc.flags.enable_internal_pullup = true;
  ESP_RETURN_ON_ERROR(i2c_new_master_bus(&bc, &g_bus), TAG, "i2c bus");

  i2c_device_config_t dc = {};
  dc.dev_addr_length = I2C_ADDR_BIT_LEN_7;
  dc.device_address = kHelperAddr;
  dc.scl_speed_hz = 400000;
  ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(g_bus, &dc, &g_helper), TAG, "helper device");

  vTaskDelay(pdMS_TO_TICKS(50));
  // Elecrow's power-up: ask the helper to wake the touch controller and pulse its power line until both answer.
  // Bounded: 40 tries (about 9 s) at most, then carry on and report what is missing.
  for (st.wake_tries = 0; st.wake_tries < 40; ++st.wake_tries) {
    st.helper = present(kHelperAddr);
    st.touch = present(kTouchAddr);
    if (st.helper && st.touch) break;
    helper_write(kTouchWake);
    gpio_reset_pin(kTouchPower);
    gpio_set_direction(kTouchPower, GPIO_MODE_OUTPUT);
    gpio_set_level(kTouchPower, 0);
    vTaskDelay(pdMS_TO_TICKS(120));
    gpio_set_direction(kTouchPower, GPIO_MODE_INPUT);
    vTaskDelay(pdMS_TO_TICKS(100));
  }
  helper_write(kBacklightOff);
  g_percent = 0;
  ESP_LOGI(TAG, "helper 0x30 %s, touch 0x5D %s, wake tries %d", st.helper ? "ok" : "MISSING",
           st.touch ? "ok" : "MISSING", st.wake_tries);
  if (out) *out = st;
  return st.helper ? ESP_OK : ESP_ERR_NOT_FOUND;
}

i2c_master_bus_handle_t i2c_bus() { return g_bus; }

esp_err_t backlight(int percent) {
  if (percent < 0) percent = 0;
  if (percent > 100) percent = 100;
  const uint8_t v = (uint8_t)(kBacklightOff - (kBacklightOff * percent) / 100);  // 100 -> 0, 0 -> 245
  const esp_err_t e = helper_write(v);
  if (e == ESP_OK) g_percent = percent;
  return e;
}

int backlight_now() { return g_percent; }

}  // namespace xbp::board
