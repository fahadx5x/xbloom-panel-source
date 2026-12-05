#include "xbp/net.hpp"

#include <sys/time.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>

#include "esp_attr.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "lwip/sockets.h"
#include "xbp/net_check.hpp"

namespace xbp::net {
void check_task(void *);  // the internet check (below); started from on_ip
namespace {
constexpr const char *TAG = "net";
constexpr const char *kNs = "xbpn_net";  // Native's own NVS namespace; Rev 3's are never opened
constexpr time_t kTrustedAfter = 1735689600;  // 2025-01-01: a clock before this has not been set
constexpr uint32_t kTimeMagic = 0x58425054;
constexpr int kMaxAps = 24;
constexpr int64_t kConnectTimeoutMs = 20000, kScanRadioMs = 120000;
// The first Wi-Fi start takes about 48 KB of internal RAM to keep and briefly about 80 KB (measured 2026-11-20). Below
// this much free it is not attempted (Bluetooth running, for example); the policy tries again later.
constexpr size_t kInitNeedsInternal = 88 * 1024;

enum class Cmd : uint8_t { Join, Forget, Scan, Drop };
struct Msg {
  Cmd cmd;
  uint32_t arg;
  char ssid[33];
  char pass[65];
};

SemaphoreHandle_t g_mu = nullptr;
QueueHandle_t g_q = nullptr;
cfg::WifiPolicy g_pol;
Status g_s;
char g_pass[65];  // the password in use, RAM only; wiped by forget()
bool g_inited = false, g_started = false, g_requested = false, g_attempt = false, g_save = false, g_sntp_want = false;
bool g_sntp = false;
int64_t g_hold_until = 0, g_tried_at = 0, g_scan_at = 0;
Ap *g_aps = nullptr;
int g_naps = 0;
esp_netif_t *g_netif = nullptr;
volatile bool g_synced_flag = false;
RTC_NOINIT_ATTR uint32_t g_time_magic;  // survives a software restart, not a power cut

int64_t now_ms() { return esp_timer_get_time() / 1000; }
void mem_step(const char *what) {  // internal RAM at each step of the first Wi-Fi start (B2 memory check)
  ESP_LOGI(TAG, "[mem] %-12s internal free %u min %u largest %u", what, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
           (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
}
struct Lock {
  Lock() { xSemaphoreTake(g_mu, portMAX_DELAY); }
  ~Lock() { xSemaphoreGive(g_mu); }
};
void wipe(void *p, size_t n) {
  volatile uint8_t *b = (volatile uint8_t *)p;
  while (n--) *b++ = 0;
}

cfg::Cause cause_of(uint8_t reason) {
  switch (reason) {
    case WIFI_REASON_AUTH_FAIL:
    case WIFI_REASON_AUTH_EXPIRE:
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_MIC_FAILURE:
      return cfg::Cause::Auth;
    case WIFI_REASON_NO_AP_FOUND:
    case WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY:
    case WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD:
    case WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD:
      return cfg::Cause::NotFound;
    default:
      return cfg::Cause::Other;
  }
}

// ---- NVS: only the namespace xbpn_net. Never erased, never formatted: if it cannot be opened, nothing is saved.
bool nvs_ready() {
  static int st = -1;
  if (st < 0) {
    const esp_err_t e = nvs_flash_init();
    st = e == ESP_OK;
    if (!st) ESP_LOGW(TAG, "NVS not available (%s): a network works for this session only; NVS is left as it is", esp_err_to_name(e));
  }
  return st == 1;
}
bool load_saved(char *ssid, char *pass) {
  nvs_handle_t h;
  if (nvs_open(kNs, NVS_READONLY, &h) != ESP_OK) return false;  // no namespace yet: nothing saved (and nothing written)
  size_t a = 33, b = 65;
  const bool ok = nvs_get_str(h, "ssid", ssid, &a) == ESP_OK && nvs_get_str(h, "pass", pass, &b) == ESP_OK;
  nvs_close(h);
  return ok && ssid[0];
}
bool save_saved(const char *ssid, const char *pass) {
  nvs_handle_t h;
  if (!nvs_ready() || nvs_open(kNs, NVS_READWRITE, &h) != ESP_OK) return false;
  const bool ok = nvs_set_str(h, "ssid", ssid) == ESP_OK && nvs_set_str(h, "pass", pass) == ESP_OK && nvs_commit(h) == ESP_OK;
  nvs_close(h);
  return ok;
}
void erase_saved() {
  nvs_handle_t h;
  if (!nvs_ready() || nvs_open(kNs, NVS_READONLY, &h) != ESP_OK) return;  // nothing was ever saved
  nvs_close(h);
  if (nvs_open(kNs, NVS_READWRITE, &h) != ESP_OK) return;
  nvs_erase_key(h, "ssid");
  nvs_erase_key(h, "pass");
  nvs_commit(h);
  nvs_close(h);
}

// ---- events (default event loop task)
void on_wifi(void *, esp_event_base_t, int32_t id, void *data) {
  if (id == WIFI_EVENT_STA_DISCONNECTED) {
    const auto *d = (const wifi_event_sta_disconnected_t *)data;
    Lock l;
    const cfg::Cause c = g_requested ? cfg::Cause::Requested : cause_of(d->reason);
    g_requested = false;
    g_attempt = false;
    g_pol.on_disconnected(c, now_ms());
    g_s.ip[0] = 0;
    g_s.rssi = 0;
    ESP_LOGW(TAG, "wifi: disconnected, reason %u -> %s", d->reason, state_name(g_pol.state()));
  } else if (id == WIFI_EVENT_SCAN_DONE) {
    uint16_t n = 0;
    esp_wifi_scan_get_ap_num(&n);
    n = std::min<uint16_t>(n, 30);
    auto *rec = (wifi_ap_record_t *)heap_caps_calloc(n ? n : 1, sizeof(wifi_ap_record_t), MALLOC_CAP_SPIRAM);
    if (rec && esp_wifi_scan_get_ap_records(&n, rec) != ESP_OK) n = 0;
    if (!rec) esp_wifi_clear_ap_list();
    Lock l;
    g_naps = 0;
    for (int i = 0; rec && i < n && g_naps < kMaxAps; ++i) {
      const char *s = (const char *)rec[i].ssid;
      if (!s[0]) continue;  // hidden networks are not listed
      bool dup = false;
      for (int k = 0; k < g_naps && !dup; ++k) dup = !strcmp(g_aps[k].ssid, s);
      if (dup) continue;  // records come strongest first, so the kept copy is the strongest
      Ap &a = g_aps[g_naps++];
      strlcpy(a.ssid, s, sizeof a.ssid);
      a.rssi = rec[i].rssi;
      a.open = rec[i].authmode == WIFI_AUTH_OPEN;
    }
    std::sort(g_aps, g_aps + g_naps, [](const Ap &x, const Ap &y) { return x.rssi > y.rssi; });
    g_s.scanning = false;
    free(rec);
    ESP_LOGI(TAG, "wifi: scan found %d networks", g_naps);
  }
}
void on_ip(void *, esp_event_base_t, int32_t id, void *data) {
  if (id != IP_EVENT_STA_GOT_IP) return;
  const auto *e = (const ip_event_got_ip_t *)data;
  Lock l;
  g_attempt = false;
  if (g_pol.on_connected(now_ms())) g_save = true;
  g_s.reconnects = g_pol.reconnects();
  snprintf(g_s.ip, sizeof g_s.ip, IPSTR, IP2STR(&e->ip_info.ip));
  g_sntp_want = true;
  ESP_LOGI(TAG, "wifi: connected (reconnects %u)", (unsigned)g_s.reconnects);
  // the internet check starts with the first connection (not at boot: Wi-Fi's own start needs 88 KB of internal RAM
  // free, and a 3 KB stack taken earlier kept it from starting); its stack lives in PSRAM
  static bool chk_started = false;
  if (!chk_started)
    chk_started = xTaskCreatePinnedToCoreWithCaps(xbp::net::check_task, "netchk", 4096, nullptr, 2, nullptr, 0, MALLOC_CAP_SPIRAM) == pdPASS;
}
void on_sync(struct timeval *) {
  g_time_magic = kTimeMagic;
  g_synced_flag = true;
}

// ---- radio
bool wifi_init() {
  if (g_inited) return true;
  if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL) < kInitNeedsInternal) {
    mem_step("refused");
    return false;
  }
  mem_step("before");
  esp_netif_init();
  const esp_err_t le = esp_event_loop_create_default();
  if (le != ESP_OK && le != ESP_ERR_INVALID_STATE) return false;
  mem_step("netif+loop");
  g_netif = esp_netif_create_default_wifi_sta();
  wifi_init_config_t c = WIFI_INIT_CONFIG_DEFAULT();
  c.nvs_enable = 0;  // the driver keeps nothing in NVS (and never reads a network stored by Rev 3)
  if (esp_wifi_init(&c) != ESP_OK) return false;
  mem_step("wifi_init");
  esp_wifi_set_storage(WIFI_STORAGE_RAM);
  esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi, nullptr, nullptr);
  esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_ip, nullptr, nullptr);
  esp_wifi_set_mode(WIFI_MODE_STA);
  esp_netif_set_hostname(g_netif, "xbloom-panel");
  g_inited = true;
  return true;
}
bool radio_on() {
  if (!wifi_init()) return false;
  if (!g_started) {
    if (esp_wifi_start() != ESP_OK) return false;
    g_started = true;
    mem_step("wifi_start");
  }
  return true;
}
void radio_off() {
  if (!g_started) return;
  {
    Lock l;
    g_requested = true;
  }
  esp_wifi_disconnect();
  esp_wifi_stop();
  g_started = false;
}
bool connect_now() {
  if (!radio_on()) return false;
  wifi_config_t wc = {};
  {
    Lock l;
    strlcpy((char *)wc.sta.ssid, g_s.ssid, sizeof wc.sta.ssid);
    strlcpy((char *)wc.sta.password, g_pass, sizeof wc.sta.password);
    wc.sta.threshold.authmode = g_pass[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;  // no downgrade to WEP/WPA
  }
  wc.sta.pmf_cfg.capable = true;
  wc.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
  esp_wifi_set_config(WIFI_IF_STA, &wc);
  wipe(&wc, sizeof wc);
  if (esp_wifi_connect() == ESP_OK) return true;
  ESP_LOGW(TAG, "wifi: connect not issued");
  return false;
}

void handle(Msg &m) {
  switch (m.cmd) {
    case Cmd::Join: {  // the radio comes on with the first try (connect_now), memory permitting
      bool was = false;
      {
        Lock l;
        was = g_pol.state() == cfg::WifiState::Connected || g_attempt;
        if (was) g_requested = true;
        strlcpy(g_s.ssid, m.ssid, sizeof g_s.ssid);
        memcpy(g_pass, m.pass, sizeof g_pass);
        g_pol.begin(true, now_ms());
        g_hold_until = 0;
      }
      if (was && g_started) esp_wifi_disconnect();
      break;
    }
    case Cmd::Forget: {
      {
        Lock l;
        g_pol.off();
        g_s.ssid[0] = 0;
        wipe(g_pass, sizeof g_pass);
        g_s.saved = false;
      }
      erase_saved();
      radio_off();
      ESP_LOGI(TAG, "wifi: network forgotten, radio off");
      break;
    }
    case Cmd::Scan: {
      if (!radio_on()) {
        Lock l;
        g_s.scanning = false;
        break;
      }
      wifi_scan_config_t sc = {};
      sc.show_hidden = false;
      const esp_err_t e = esp_wifi_scan_start(&sc, false);
      Lock l;
      g_s.scanning = e == ESP_OK;
      g_scan_at = now_ms();
      if (e != ESP_OK) ESP_LOGW(TAG, "wifi: scan not started (%s)", esp_err_to_name(e));
      break;
    }
    case Cmd::Drop: {
      bool up;
      {
        Lock l;
        up = g_pol.state() == cfg::WifiState::Connected;
        g_hold_until = now_ms() + m.arg;
      }
      if (up) esp_wifi_disconnect();  // not "requested": the policy sees a loss and retries after the hold
      break;
    }
  }
}

void task(void *) {
  Msg m;
  int64_t rssi_at = 0;
  for (;;) {
    if (xQueueReceive(g_q, &m, pdMS_TO_TICKS(100)) == pdTRUE) {
      handle(m);
      wipe(&m, sizeof m);
    }
    const int64_t t = now_ms();
    bool connect = false, save = false, stuck = false, idle_radio = false, up = false;
    {
      Lock l;
      if (t >= g_hold_until && g_pol.due(t)) {
        g_pol.tried(t);
        g_attempt = true;
        g_tried_at = t;
        connect = true;
      }
      stuck = g_attempt && t - g_tried_at > kConnectTimeoutMs;
      if (stuck) g_attempt = false;
      save = g_save;
      g_save = false;
      const cfg::WifiState st = g_pol.state();
      up = st == cfg::WifiState::Connected;
      idle_radio = g_started && (st == cfg::WifiState::NotSetUp || st == cfg::WifiState::Failed) && !g_s.scanning &&
                   t - g_scan_at > kScanRadioMs;
    }
    // a try that could not be issued, or a driver that went quiet, counts as a failed try (the back-off goes on)
    if ((connect && !connect_now()) || (stuck && esp_wifi_disconnect() != ESP_OK)) {
      Lock l;
      g_attempt = false;
      g_pol.on_disconnected(cfg::Cause::Other, t);
    }
    if (save) {
      char ssid[33], pass[65];
      {
        Lock l;
        memcpy(ssid, g_s.ssid, sizeof ssid);
        memcpy(pass, g_pass, sizeof pass);
      }
      const bool ok = save_saved(ssid, pass);
      wipe(pass, sizeof pass);
      Lock l;
      g_s.saved = ok;
      ESP_LOGI(TAG, "wifi: network %s", ok ? "saved" : "NOT saved (kept for this session)");
    }
    if (idle_radio) radio_off();
    if (g_sntp_want && !g_sntp) {
      esp_sntp_config_t c = ESP_NETIF_SNTP_DEFAULT_CONFIG_MULTIPLE(
          3, ESP_SNTP_SERVER_LIST("pool.ntp.org", "time.google.com", "time.cloudflare.com"));
      c.sync_cb = on_sync;
      g_sntp = esp_netif_sntp_init(&c) == ESP_OK;
      ESP_LOGI(TAG, "clock: sntp %s", g_sntp ? "started" : "FAILED");
    }
    if (g_synced_flag) {
      g_synced_flag = false;
      Lock l;
      g_s.time_ok = g_s.time_synced = true;
      ++g_s.syncs;
      ESP_LOGI(TAG, "clock: synced (%u)", (unsigned)g_s.syncs);
    }
    if (up && t - rssi_at > 5000) {
      rssi_at = t;
      wifi_ap_record_t ap;
      if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        Lock l;
        g_s.rssi = ap.rssi;
      }
    }
  }
}

bool post(Msg &m) {
  const bool ok = g_q && xQueueSend(g_q, &m, pdMS_TO_TICKS(50)) == pdTRUE;
  wipe(&m, sizeof m);
  return ok;
}
}  // namespace

const char *state_name(cfg::WifiState s) {
  switch (s) {
    case cfg::WifiState::Off: return "off";
    case cfg::WifiState::NotSetUp: return "not set up";
    case cfg::WifiState::Connecting: return "connecting";
    case cfg::WifiState::Connected: return "connected";
    case cfg::WifiState::Lost: return "lost";
    case cfg::WifiState::Failed: return "failed";
  }
  return "?";
}

void set_tz(int tz_min) {
  char b[24];
  cfg::tz_posix(tz_min, b, sizeof b);
  setenv("TZ", b, 1);
  tzset();
}

// ---- the internet check (the owner, 2026-11-26): an IP address is not the internet. A round opens a TCP connection
// (and closes it at once; nothing is sent) to the DNS port of three independent public resolvers, by address, 2.5 s
// each, stopping at the first answer. The rule (two silent rounds in a row = down) is cfg::InternetCheck, host-tested.
// Its own small task, every 2 minutes while it works; it never runs on the UI task and holds no lock while it waits.
volatile uint8_t g_inet = 0;
bool tcp_answers(const char *ip, uint16_t port) {
  const int s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (s < 0) return false;
  fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK);
  sockaddr_in a = {};
  a.sin_family = AF_INET;
  a.sin_port = htons(port);
  inet_pton(AF_INET, ip, &a.sin_addr);
  bool ok = false;
  if (connect(s, (sockaddr *)&a, sizeof a) == 0) {
    ok = true;
  } else if (errno == EINPROGRESS) {
    fd_set w;
    FD_ZERO(&w);
    FD_SET(s, &w);
    timeval tv = {2, 500000};
    if (select(s + 1, nullptr, &w, nullptr, &tv) == 1) {
      int err = 0;
      socklen_t len = sizeof err;
      ok = getsockopt(s, SOL_SOCKET, SO_ERROR, &err, &len) == 0 && err == 0;
    }
  }
  close(s);
  return ok;
}
void check_task(void *) {
  cfg::InternetCheck chk;
  static const char *const kTargets[3] = {"1.1.1.1", "8.8.8.8", "9.9.9.9"};
  bool was = false;
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(1000));
    bool connected;
    {
      Lock l;
      connected = g_pol.state() == cfg::WifiState::Connected;
    }
    if (!connected) {
      if (was) chk.disconnected(), g_inet = 0;
      was = false;
      continue;
    }
    was = true;
    const int64_t now = now_ms();
    if (!chk.due(now)) continue;
    if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL) < 24 * 1024) {  // little room now (Bluetooth, TLS): later
      chk.later(now, 5000);
      continue;
    }
    bool any = false;
    for (const char *t : kTargets)
      if ((any = tcp_answers(t, 53))) break;
    const uint8_t before = g_inet;
    chk.round(any, now_ms());
    g_inet = (uint8_t)chk.state();
    if (g_inet != before) ESP_LOGI(TAG, "internet: %s", g_inet == 1 ? "answers" : g_inet == 2 ? "down" : "checking");
  }
}

bool start(int tz_min) {
  if (g_mu) return true;
  set_tz(tz_min);
  g_mu = xSemaphoreCreateMutex();
  g_q = xQueueCreate(4, sizeof(Msg));
  g_aps = (Ap *)heap_caps_calloc(kMaxAps, sizeof(Ap), MALLOC_CAP_SPIRAM);
  if (!g_mu || !g_q || !g_aps) return false;
  if (g_time_magic == kTimeMagic && time(nullptr) > kTrustedAfter) g_s.time_ok = true;  // kept over a restart
  g_s.nvs_ok = nvs_ready();
  char ssid[33] = {}, pass[65] = {};
  if (g_s.nvs_ok && load_saved(ssid, pass)) {
    strlcpy(g_s.ssid, ssid, sizeof g_s.ssid);
    memcpy(g_pass, pass, sizeof g_pass);
    g_s.saved = true;
    g_pol.begin(false, now_ms());
  } else {
    g_pol.off();
  }
  wipe(pass, sizeof pass);
  ESP_LOGI(TAG, "start: nvs %s, network %s, clock %s", g_s.nvs_ok ? "ok" : "unavailable", g_s.saved ? "saved" : "none",
           g_s.time_ok ? "kept" : "not set");
  return xTaskCreatePinnedToCore(task, "net", 4096, nullptr, 3, nullptr, 0) == pdPASS;
}

void status(Status &s) {
  if (!g_mu) {
    s = Status();
    return;
  }
  Lock l;
  s = g_s;
  s.state = g_pol.state();
  s.fail = g_pol.fail();
  s.internet = s.state == cfg::WifiState::Connected ? g_inet : 0;
  if (s.state == cfg::WifiState::NotSetUp) s.ssid[0] = 0;
}

bool scan() {
  Msg m = {};
  m.cmd = Cmd::Scan;
  if (g_mu) {
    Lock l;
    if (g_s.scanning) return true;
    g_s.scanning = true;  // shown at once; the task clears it if the scan cannot start
  }
  return post(m);
}
int scan_results(Ap *out, int max) {
  if (!g_mu) return 0;
  Lock l;
  if (g_s.scanning) return -1;
  const int n = std::min(max, g_naps);
  for (int i = 0; i < n; ++i) out[i] = g_aps[i];
  return n;
}
bool join(const char *ssid, const char *pass) {
  if (!ssid || !ssid[0] || strlen(ssid) > 32 || (pass && strlen(pass) > 64)) return false;
  if (pass && pass[0] && strlen(pass) < 8) return false;  // WPA needs 8 or more characters
  Msg m = {};
  m.cmd = Cmd::Join;
  strlcpy(m.ssid, ssid, sizeof m.ssid);
  strlcpy(m.pass, pass ? pass : "", sizeof m.pass);
  return post(m);
}
void forget() {
  Msg m = {};
  m.cmd = Cmd::Forget;
  post(m);
}
void drop(uint32_t hold_ms) {
  Msg m = {};
  m.cmd = Cmd::Drop;
  m.arg = hold_ms;
  post(m);
}
int tx_power(int quarter_dbm) {  // B6 test aid: the panel's own transmit power, until the next restart
  if (quarter_dbm > 0 && esp_wifi_set_max_tx_power((int8_t)quarter_dbm) != ESP_OK) return -1;
  int8_t p = 0;
  return esp_wifi_get_max_tx_power(&p) == ESP_OK ? p : -1;
}
bool local_time(struct tm &out) {
  if (!g_mu) return false;
  {
    Lock l;
    if (!g_s.time_ok) return false;
  }
  const time_t t = time(nullptr);
  localtime_r(&t, &out);
  return true;
}

}  // namespace xbp::net
