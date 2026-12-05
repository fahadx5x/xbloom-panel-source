#include "panel_services.hpp"

#include "machine_service.hpp"
#include "manual_service.hpp"

#include <cstring>
#include <string>

#include "esp_app_desc.h"
#include "esp_log.h"
#include "lvgl.h"
#include "xbp/net.hpp"
#include "xbp/storage.hpp"

namespace xbp::panel {
namespace {
constexpr const char *TAG = "panel";
constexpr const char *kSettingsFile = "settings.txt";
cfg::Settings g_cfg;
bool g_net = false;

void net_view(ui::NetView &v) {
  net::Status s;
  net::status(s);
  switch (s.state) {
    case cfg::WifiState::Connecting: v.state = 1; break;
    case cfg::WifiState::Connected: v.state = 2; break;
    case cfg::WifiState::Lost: v.state = 3; break;
    case cfg::WifiState::Failed: v.state = 4; break;
    default: v.state = 0; break;
  }
  v.fail = s.fail == cfg::WifiFail::WrongPassword ? 1 : s.fail == cfg::WifiFail::NotFound ? 2 : s.fail == cfg::WifiFail::Other ? 3 : 0;
  memcpy(v.ssid, s.ssid, sizeof v.ssid);
  v.rssi = s.rssi;
  v.saved = s.saved;
  v.nvs_ok = s.nvs_ok;
  v.scanning = s.scanning;
  v.time_ok = s.time_ok;
  v.internet = s.internet;
}
bool scan() { return g_net && net::scan(); }
int scan_results(ui::WifiNet *out, int max) {
  net::Ap aps[24];
  const int n = net::scan_results(aps, max < 24 ? max : 24);
  for (int i = 0; i < n; ++i) {
    memcpy(out[i].ssid, aps[i].ssid, sizeof out[i].ssid);
    out[i].rssi = aps[i].rssi;
    out[i].open = aps[i].open;
  }
  return n;
}
bool join(const char *ssid, const char *pass) { return g_net && net::join(ssid, pass); }
void forget() {
  if (g_net) net::forget();
}
void set_lang(ui::Lang l) {
  g_cfg.lang = l == ui::Lang::En ? 1 : 0;
  save_settings();
}
ui::SettingsHooks g_hooks = {net_view, scan, scan_results, join, forget, set_lang, nullptr, false};

void pump(lv_timer_t *) {  // on the LVGL task (it holds the display lock)
  ui::Status st;
  net::Status s;
  net::status(s);
  if (s.state == cfg::WifiState::Connected) st.wifi = s.internet == 1 ? 1 : s.internet == 2 ? 3 : 2;
  else st.wifi = s.state == cfg::WifiState::Connecting || s.state == cfg::WifiState::Lost ? 2 : 0;
  st.bt = manualsvc::bt_state();
  // closed after a failure or with an unknown end: "Not connected", never "Ready to connect" (the link logic is unchanged)
  if (st.bt == 1 && (machsvc::link_problem() || manualsvc::link_problem())) st.bt = 4;
  st.mode = !machsvc::real() ? 0 : manualsvc::chosen_any() ? 1 : 2;
  struct tm t;
  if (net::local_time(t)) st.hh = t.tm_hour, st.mm = t.tm_min;
  ui::set_status(st);
}
}  // namespace

void load_settings() {
  std::string t;
  if (storage::small_read(kSettingsFile, t) && cfg::decode(t.data(), t.size(), g_cfg))
    ESP_LOGI(TAG, "settings: loaded (language %s)", g_cfg.lang ? "en" : "ar");
  else
    ESP_LOGI(TAG, "settings: defaults");
}
cfg::Settings &settings() { return g_cfg; }
bool save_settings() {
  const bool ok = storage::small_write(kSettingsFile, cfg::encode(g_cfg));
  ESP_LOGI(TAG, "settings: %s", ok ? "saved" : "NOT saved");
  return ok;
}
ui::Lang lang() { return g_cfg.lang ? ui::Lang::En : ui::Lang::Ar; }
bool start_network() { return g_net = net::start(g_cfg.tz_min); }
const ui::SettingsHooks *settings_hooks() {
  g_hooks.version = esp_app_get_description()->version;
  return &g_hooks;
}
void start_status_pump() {
  lv_timer_create(pump, 1000, nullptr);
  pump(nullptr);
}

}  // namespace xbp::panel
