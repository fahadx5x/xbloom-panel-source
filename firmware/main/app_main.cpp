// xBloom Smart Panel Native.
//
// Starts board (I2C, backlight helper, touch power-up), RGB display + LVGL, GT911 touch, the diagnosis console, the
// storage, the network (B2: Wi-Fi and the clock; NVS only in Native's namespace xbpn_net) and the UI. Bluetooth
// starts only on demand (N4). The LittleFS partition is never formatted (ADR-014): read-only
// with the Rev 3 library in RAM, or (CONFIG_XBP_LIBRARY_WRITE, N3 W1) read-write with the Native library in /xbpn/lib.
#include <cstdio>

#include "esp_app_desc.h"
#include "sdkconfig.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "sdkconfig.h"
#include "xbp/board.hpp"
#include "xbp/diag.hpp"
#include "xbp/display.hpp"
#include "xbp/service.hpp"
#include "xbp/storage.hpp"
#include "xbp/touch.hpp"
#include "machine_service.hpp"
#include "manual_service.hpp"
#include "panel_services.hpp"
#include "plan_service.hpp"
#include "account_service.hpp"
#include "ota_service.hpp"
#include "xbp/ota.hpp"
#include "xbp/ui.hpp"

namespace {
constexpr const char *TAG = "app";

#if CONFIG_XBP_PRODUCTION && !CONFIG_SECURE_SIGNED_ON_UPDATE_NO_SECURE_BOOT
#error "a Production build must verify the signature of every update (CONFIG_SECURE_SIGNED_ON_UPDATE_NO_SECURE_BOOT)"
#endif

const char *variant() {
#if CONFIG_XBP_PRODUCTION
  return "PRODUCTION";
#elif CONFIG_XBP_VARIANT_FULL
  return "FULL";
#elif CONFIG_XBP_VARIANT_CONNECTED
  return "CONNECTED";
#else
  return "CORE";
#endif
}

void heap_line(const char *stage) {
  ESP_LOGI(TAG, "[mem] %-8s internal free %u largest %u | dma free %u | psram free %u largest %u", stage,
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA), (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
           (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
}

class BoardService : public xbp::Service {
 public:
  BoardService() : Service("board", true) {}
  bool on_init() override { return xbp::board::init(&st) == ESP_OK; }
  xbp::board::Status st;
};

class DisplayService : public xbp::Service {
 public:
  DisplayService() : Service("display", true) {}
  bool on_init() override {
    lv_init();
    return true;
  }
  bool on_start() override { return xbp::display::start(xbp::diag::boot_profile()) == ESP_OK; }
};

class TouchService : public xbp::Service {
 public:
  TouchService() : Service("touch", false) {}  // a missing touch controller must not stop the display
  bool on_start() override {
    if (!xbp::board::i2c_bus() || !xbp::display::lv_disp()) return false;  // needs both; fails alone
    return xbp::touch::start(xbp::board::i2c_bus(), xbp::display::lv_disp()) == ESP_OK;
  }
};

class DiagService : public xbp::Service {
 public:
  DiagService() : Service("diag", false) {}
  bool on_start() override { return xbp::diag::start() == ESP_OK; }
};

class StorageService : public xbp::Service {
 public:
  StorageService() : Service("storage", false) {}  // no library is not a reason to stop: the UI shows demo data
  bool on_start() override {
    const bool ok = xbp::storage::start();  // read-only, or the flash library with CONFIG_XBP_LIBRARY_WRITE
    xbp::storage::print_status();
    return ok;
  }
};

class NetService : public xbp::Service {
 public:
  NetService() : Service("net", false) {}  // no network is not a reason to stop: the panel works offline
  bool on_start() override {
    xbp::panel::load_settings();
    return xbp::panel::start_network();
  }
};

class UiService : public xbp::Service {
 public:
  UiService() : Service("ui", false) {}
  bool on_start() override {
    if (!xbp::display::lv_disp()) return false;
    xbp::display::Guard g;
    xbp::ui::Status st;  // no machine link, no trusted clock
    xbp::ui::set_clock(esp_timer_get_time);
    if (xbp::storage::library_ready()) {
      // The storage mode shows in Settings > Data.
      xbp::ui::set_library(&xbp::storage::library(), "SIM");
      xbp::ui::set_data_label(xbp::storage::mode_name());
    }
    xbp::ui::set_save(xbp::storage::writable() ? xbp::storage::save : nullptr);
    xbp::ui::set_remove(xbp::storage::writable() ? xbp::storage::remove : nullptr);  // W2: the editor
    xbp::ui::set_new_id(xbp::storage::new_id);
    xbp::ui::set_brew(xbp::machsvc::start());
    xbp::ui::set_settings(xbp::panel::settings_hooks());  // B2: Settings, Wi-Fi
    xbp::ui::set_manual(xbp::manualsvc::start());          // B02: the manual pages over Bluetooth
    xbp::ui::set_machine(xbp::manualsvc::machine_hooks());  // B02: Settings > Machine
    xbp::plansvc::load();  // B3: schedules, history, screen saver
    xbp::ui::set_plan(xbp::plansvc::hooks());
    xbp::acctsvc::start();  // B4: the xBloom account (its own task; the network is never waited on here)
    xbp::ui::set_account(xbp::acctsvc::hooks());
    xbp::otasvc::start();  // B7: software update (Check and Install by hand only)
    xbp::ui::set_update(xbp::otasvc::hooks());
    xbp::ui::build(xbp::panel::lang(), st);
    xbp::panel::start_status_pump();  // B2: clock and Wi-Fi in the status bar
    xbp::plansvc::start();             // B3: the scheduler, once a second
    xbp::diag::set_extension([](const char *l) {
      if (!strcmp(l, "cfg")) {  // the settings in use (nothing secret: language, saver, sleep hours, time zone)
        printf("[cfg] %s", xbp::cfg::encode(xbp::panel::settings()).c_str());
        return true;
      }
      return xbp::plansvc::console(l) || xbp::acctsvc::console(l) ||
             xbp::otasvc::console(l);
    });
    return true;
  }
};

BoardService g_board;
DisplayService g_display;
TouchService g_touch;
DiagService g_diag;
StorageService g_storage;
NetService g_net;
UiService g_ui;
xbp::ServiceRegistry g_services;

// An image installed by OTA starts "pending verify"; it is confirmed only after 30 s of normal running.
// (A USB-flashed image is not pending, so this does nothing then.)
void confirm_after_healthy_start(void *) {
  vTaskDelay(pdMS_TO_TICKS(30000));
  esp_ota_img_states_t st;
  if (esp_ota_get_state_partition(esp_ota_get_running_partition(), &st) == ESP_OK && st == ESP_OTA_IMG_PENDING_VERIFY) {
    esp_ota_mark_app_valid_cancel_rollback();
    ESP_LOGI(TAG, "new firmware confirmed after a healthy start");
  }
  vTaskDelete(nullptr);
}
}  // namespace

extern "C" void app_main(void) {
  const esp_app_desc_t *app = esp_app_get_description();
  printf("\nxBloom Smart Panel Native %s (%s, ESP-IDF %s, LVGL %d.%d.%d) reset reason %d\n", app->version, variant(),
         app->idf_ver, LVGL_VERSION_MAJOR, LVGL_VERSION_MINOR, LVGL_VERSION_PATCH, (int)esp_reset_reason());
  heap_line("boot");
  const int64_t t0 = esp_timer_get_time();
  g_services.add(&g_board);
  g_services.add(&g_display);
  g_services.add(&g_touch);
  g_services.add(&g_diag);
  g_services.add(&g_storage);
  g_services.add(&g_net);
  g_services.add(&g_ui);
  const bool ok = g_services.start_all();
  {  // the first start of an updated image: anything essential missing, back to the image it replaced (no brew can
     // have begun yet: the pages are only now up). A USB-flashed image is not pending: nothing changes for it.
    esp_ota_img_states_t st;
    xbp::ota::BootHealth bh;
    bh.essential = ok;
    bh.storage = g_storage.state() == xbp::ServiceState::Running;
    bh.ui = g_ui.state() == xbp::ServiceState::Running;
    const char *why = xbp::ota::rollback_reason(bh);
    if (why && esp_ota_get_state_partition(esp_ota_get_running_partition(), &st) == ESP_OK && st == ESP_OTA_IMG_PENDING_VERIFY) {
      ESP_LOGE(TAG, "new firmware: %s: back to the previous image", why);
      esp_ota_mark_app_invalid_rollback_and_reboot();
    }
  }
  for (size_t i = 0; i < g_services.size(); ++i)
    ESP_LOGI(TAG, "service %-8s %s", g_services.at(i)->name(), xbp::to_string(g_services.at(i)->state()));
  heap_line("started");
  ESP_LOGI(TAG, "start-up %s in %lld ms", ok ? "complete" : "INCOMPLETE (an essential service failed)",
           (esp_timer_get_time() - t0) / 1000);
  xTaskCreatePinnedToCore(confirm_after_healthy_start, "confirm", 3072, nullptr, 1, nullptr, 0);
}
