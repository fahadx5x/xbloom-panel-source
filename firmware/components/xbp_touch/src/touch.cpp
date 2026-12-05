#include "xbp/touch.hpp"

#include "esp_check.h"
#include "esp_lcd_touch_gt911.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "xbp/display.hpp"

namespace xbp::touch {
namespace {
constexpr const char *TAG = "touch";
esp_lcd_touch_handle_t g_tp = nullptr;
lv_indev_t *g_indev = nullptr;
portMUX_TYPE g_mux = portMUX_INITIALIZER_UNLOCKED;
int16_t g_x = 0, g_y = 0;
bool g_pressed = false;
Counters g_c;

void touch_task(void *) {
  bool was = false;
  TickType_t wake = xTaskGetTickCount();
  for (;;) {
    vTaskDelayUntil(&wake, pdMS_TO_TICKS(10));
    const int64_t t0 = esp_timer_get_time();
    const esp_err_t e = esp_lcd_touch_read_data(g_tp);
    uint16_t x = 0, y = 0;
    uint8_t n = 0;
    const bool down = e == ESP_OK && esp_lcd_touch_get_coordinates(g_tp, &x, &y, nullptr, &n, 1) && n > 0;
    const int64_t t1 = esp_timer_get_time();
    portENTER_CRITICAL(&g_mux);
    ++g_c.reads;
    if (e != ESP_OK) ++g_c.read_errors;
    if ((uint32_t)(t1 - t0) > g_c.read_us_max) g_c.read_us_max = (uint32_t)(t1 - t0);
    if (e == ESP_OK) {
      g_pressed = down;
      if (down) {
        g_x = (int16_t)x;
        g_y = (int16_t)y;
      }
    }
    if (down && !was) ++g_c.presses;
    portEXIT_CRITICAL(&g_mux);
    if (e == ESP_OK) {
      if (down && !was) display::note_press(t1);
      was = down;
    }
  }
}

void read_cb(lv_indev_t *, lv_indev_data_t *d) {
  portENTER_CRITICAL(&g_mux);
  d->point.x = g_x;
  d->point.y = g_y;
  d->state = g_pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
  portEXIT_CRITICAL(&g_mux);
}
}  // namespace

esp_err_t start(i2c_master_bus_handle_t bus, lv_display_t *disp) {
  esp_lcd_panel_io_handle_t io = nullptr;
  esp_lcd_panel_io_i2c_config_t ioc = ESP_LCD_TOUCH_IO_I2C_GT911_CONFIG();
  ioc.scl_speed_hz = 400000;
  ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_i2c(bus, &ioc, &io), TAG, "panel io");
  esp_lcd_touch_config_t tc = {};
  tc.x_max = 800;
  tc.y_max = 480;
  tc.rst_gpio_num = GPIO_NUM_NC;
  tc.int_gpio_num = GPIO_NUM_NC;
  ESP_RETURN_ON_ERROR(esp_lcd_touch_new_i2c_gt911(io, &tc, &g_tp), TAG, "gt911");
  {
    display::Guard g;
    g_indev = lv_indev_create();
    lv_indev_set_type(g_indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_display(g_indev, disp);
    lv_indev_set_read_cb(g_indev, read_cb);
    lv_timer_set_period(lv_indev_get_read_timer(g_indev), 10);
  }
  BaseType_t ok = xTaskCreatePinnedToCore(touch_task, "touch", 3072, nullptr, 6, nullptr, 0);
  ESP_RETURN_ON_FALSE(ok == pdPASS, ESP_ERR_NO_MEM, TAG, "touch task");
  ESP_LOGI(TAG, "GT911 up, polled every 10 ms on core 0");
  return ESP_OK;
}

lv_indev_t *indev() { return g_indev; }

Counters counters() {
  portENTER_CRITICAL(&g_mux);
  Counters c = g_c;
  portEXIT_CRITICAL(&g_mux);
  return c;
}

}  // namespace xbp::touch
