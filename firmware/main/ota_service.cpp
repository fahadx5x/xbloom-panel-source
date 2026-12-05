// B7 (N8): software update over Wi-Fi (Rev 3's D50).
//   - Check: the latest release (GitHub's API), its manifest, the
//     verdict (xbp_ota). Install: the image streams into the inactive slot with the header, size and SHA-256 checked
//     on every byte; the boot slot changes only after all of them and esp_ota_end pass. Then a restart.
//   - The new image confirms itself after 30 s of normal running (app_main); one that restarts before is rolled back
//     by the bootloader.
//   - Never while a brew runs or Bluetooth is up; the work counts as HTTPS in flight (B6), so a brew waits for it.
//   - One short-lived task with an internal stack (flash writes need one), created per Check or Install.
#include "ota_service.hpp"

#include <cstdio>
#include <cstring>
#include <string>
#include <strings.h>
#include <vector>

#include "esp_app_desc.h"
#include "esp_attr.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "machine_service.hpp"
#include "manual_service.hpp"
#include "sdkconfig.h"
#include "xbp/ble_link.hpp"
#include "xbp/display.hpp"
#include "xbp/net.hpp"
#include "xbp/ota.hpp"
#include "xbp/radio_gate.hpp"

namespace xbp::otasvc {
namespace {
constexpr const char *TAG = "ota";
constexpr size_t kNeedsInternal = 28 * 1024;  // TLS and the task's stack

const std::string kRepo = std::string("https://api.github.com/repos/") + CONFIG_XBP_OTA_REPO + "/releases";
// GitHub's "latest" never returns a pre-release: a build that accepts release candidates reads the list (newest first)
#if CONFIG_XBP_OTA_ALLOW_PRERELEASE
constexpr bool kAllowPre = true;
const std::string kLatest = kRepo + "?per_page=6";
#else
constexpr bool kAllowPre = false;
const std::string kLatest = kRepo + "/latest";
#endif

// ---- what the page shows
SemaphoreHandle_t g_mu;
int g_phase = 0;  // ui::UpdateView::phase
int g_err = 0, g_progress = 0;
std::string g_next, g_detail;
ota::Release g_rel;
ota::Manifest g_man;
volatile bool g_busy = false;

void set(int phase, int err = 0, const std::string &detail = "") {
  xSemaphoreTake(g_mu, portMAX_DELAY);
  g_phase = phase, g_err = err, g_detail = detail;
  xSemaphoreGive(g_mu);
  if (err) ESP_LOGW(TAG, "%s", detail.c_str());
}

// ---- HTTPS GET with redirects (GitHub's assets redirect to their storage), streamed to `sink`
// The Location header is taken as sent: esp_http_client_get_url() rebuilds the URL without its query string, and
// GitHub's storage address (about 1 KB) needs it.
esp_err_t on_http_event(esp_http_client_event_t *e) {
  if (e->event_id == HTTP_EVENT_ON_HEADER && e->user_data && e->header_key && e->header_value &&
      !strcasecmp(e->header_key, "Location"))
    *(std::string *)e->user_data = e->header_value;
  return ESP_OK;
}
using Sink = bool (*)(void *ctx, const char *d, int n);
bool get(const std::string &url, Sink sink, void *ctx, int &status, int64_t &length, std::string &err) {
  std::string at = url, location;
  for (int hop = 0; hop < 5; ++hop) {
    location.clear();
    esp_http_client_config_t c = {};
    c.url = at.c_str();
    c.event_handler = on_http_event;
    c.user_data = &location;
    c.timeout_ms = 20000;
    c.crt_bundle_attach = esp_crt_bundle_attach;
    c.buffer_size = 4096;
    c.buffer_size_tx = 4096;  // the request line carries the storage address and its signed query (PSRAM)
    c.disable_auto_redirect = true;
    esp_http_client_handle_t h = esp_http_client_init(&c);
    if (!h) return err = "out of memory", false;
    esp_http_client_set_header(h, "User-Agent", "xbloom-smart-panel-native");
    esp_http_client_set_header(h, "Accept", "application/vnd.github+json");
    if (esp_http_client_open(h, 0) != ESP_OK) {
      esp_http_client_cleanup(h);
      return err = "no connection to the release server", false;
    }
    length = esp_http_client_fetch_headers(h);
    status = esp_http_client_get_status_code(h);
    if (status == 301 || status == 302 || status == 307 || status == 308) {
      const std::string next = ota::redirect_target(at, location);
      esp_http_client_close(h);
      esp_http_client_cleanup(h);
      if (next.empty()) return err = "redirect without a usable location", false;
      at = next;
      continue;
    }
    bool ok = status == 200;
    if (!ok) err = "the release server answered " + std::to_string(status);
    char *buf = (char *)heap_caps_malloc(4096, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);  // flash writes read it
    if (!buf) ok = false, err = "out of memory";
    while (ok) {
      const int n = esp_http_client_read(h, buf, 4096);
      if (n < 0) {
        ok = false, err = "the download broke off";
        break;
      }
      if (n == 0) break;
      if (!sink(ctx, buf, n)) {
        ok = false;
        break;
      }
    }
    free(buf);
    esp_http_client_close(h);
    esp_http_client_cleanup(h);
    return ok;
  }
  return err = "too many redirects", false;
}
bool to_string(void *ctx, const char *d, int n) {
  std::string &s = *(std::string *)ctx;
  if (s.size() + n > 128 * 1024) return false;  // a release reply, a short list or a manifest is small (PSRAM)
  s.append(d, (size_t)n);
  return true;
}

const char *running_version() { return esp_app_get_description()->version; }

// ---- the work
void do_check() {
  set(1);
  std::string body, err;
  int status = 0;
  int64_t len = 0;
  gate::HttpsScope in_flight;
  if (!get(kLatest, to_string, &body, status, len, err)) return set(6, status == 404 ? 2 : 3, err);
  ota::Release r;
  if (kAllowPre) {
    std::vector<ota::Release> list;
    if (!ota::parse_release_list(body, list, err)) return set(6, 3, err);
    const ota::Release *p = ota::pick_release(list, true);
    if (!p) return set(6, 2, "no release has been published");
    r = *p;
  } else if (!ota::parse_release(body, r, err)) {
    return set(6, 3, err);
  }
  const ota::Asset *ma = r.find(ota::kManifestName);
  if (!ma) return set(6, 3, "the release has no manifest");
  std::string mj;
  if (!get(ma->url, to_string, &mj, status, len, err)) return set(6, 3, err);
  ota::Manifest m;
  if (!ota::parse_manifest(mj, m, err)) return set(6, 3, err);
  const ota::Verdict v = ota::judge(r, m, running_version(), kAllowPre, err);
  ESP_LOGI(TAG, "check: release %s, manifest %s, running %s: %s%s%s", r.tag.c_str(), m.version.c_str(), running_version(),
           ota::verdict_name(v), err.empty() ? "" : ": ", err.c_str());
  xSemaphoreTake(g_mu, portMAX_DELAY);
  g_rel = r, g_man = m, g_next = m.version;
  xSemaphoreGive(g_mu);
  if (v == ota::Verdict::Newer) return set(3);
  if (v == ota::Verdict::NotNewer) return set(2);
  set(6, 8, err);
}

struct Writer {
  esp_ota_handle_t h = 0;
  ota::ImageCheck check;
  uint32_t size = 0, done = 0;
  std::string err;
  int last_pct = -1;
};
bool to_flash(void *ctx, const char *d, int n) {
  Writer &w = *(Writer *)ctx;
  if (!w.check.feed((const uint8_t *)d, (size_t)n, w.err)) return false;
  if (esp_ota_write(w.h, d, (size_t)n) != ESP_OK) return w.err = "the image could not be written", false;
  w.done += (uint32_t)n;
  const int pct = (int)((uint64_t)w.done * 100 / (w.size ? w.size : 1));
  if (pct != w.last_pct) {
    w.last_pct = pct;
    xSemaphoreTake(g_mu, portMAX_DELAY);
    g_progress = pct;
    xSemaphoreGive(g_mu);
    if (pct % 10 == 0) ESP_LOGI(TAG, "install: %d%% (internal free %u)", pct, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
  }
  return true;
}
ota::Quiet quiet_now();  // F1: below
void do_install() {
  ota::Manifest m;
  ota::Release r;
  xSemaphoreTake(g_mu, portMAX_DELAY);
  m = g_man, r = g_rel;
  g_progress = 0;
  xSemaphoreGive(g_mu);
  const ota::Asset *img = r.find(m.file);
  if (!img) return set(6, 3, "check again first");
  const esp_partition_t *part = esp_ota_get_next_update_partition(nullptr);
  if (!part || m.size > part->size) return set(6, 7, "no slot for the image");
  set(4);
  Writer w;
  w.size = m.size;
  w.check.begin(m.size, m.sha256);
  if (esp_ota_begin(part, OTA_WITH_SEQUENTIAL_WRITES, &w.h) != ESP_OK) return set(6, 7, "the slot could not be prepared");
  ESP_LOGI(TAG, "install %s into %s (%u bytes)", m.version.c_str(), part->label, (unsigned)m.size);
  int status = 0;
  int64_t len = 0;
  std::string err;
  bool ok;
  {
    gate::HttpsScope in_flight;
    ok = get(img->url, to_flash, &w, status, len, err);
  }
  if (ok && len >= 0 && (uint64_t)len != m.size) ok = false, err = "the server's size differs from the manifest";
  if (ok && !w.check.end(err)) ok = false;
  if (!ok) {
    esp_ota_abort(w.h);
    // the boot slot is unchanged. A broken connection says so (try again later); a refused image says it failed its
    // checks. One attempt only: nothing retries by itself.
    return set(6, w.err.empty() ? 3 : 6, w.err.empty() ? err : w.err);
  }
  if (esp_ota_end(w.h) != ESP_OK) return set(6, 6, "the image did not validate");
  {  // F1: checked again under the display lock, where every brew, manual page and automatic start begins; from here
     // to the restart none can begin (update_hold). A brew begun during the download: no install, the slot unchanged.
    display::Guard g;
    if (const char *why = ota::install_blocker(quiet_now())) return set(6, 4, why);
    gate::update_hold() = true;
  }
  if (esp_ota_set_boot_partition(part) != ESP_OK) {
    gate::update_hold() = false;
    return set(6, 7, "the boot slot could not be changed");
  }
  ESP_LOGI(TAG, "installed %s into %s: restarting", m.version.c_str(), part->label);
  set(5);
  vTaskDelay(pdMS_TO_TICKS(2500));
  esp_restart();
}

ota::Quiet quiet_now() {
  ota::Quiet q;
  q.brew_busy = machsvc::busy();
  q.brew_locked = machsvc::locked();
  q.manual_active = manualsvc::active();
  q.manual_locked = manualsvc::locked();
  q.ble_running = ble::running();
  return q;
}
enum class Job : uint8_t { Check, Install };
void task(void *p) {
  const Job j = (Job)(uintptr_t)p;
  if (j == Job::Check) do_check();
  else do_install();
  g_busy = false;
  vTaskDelete(nullptr);
}
bool run(Job j) {
  if (g_busy) return false;
  net::Status ns;
  net::status(ns);
  if (ns.state != cfg::WifiState::Connected) return set(6, 1, "no network"), false;
  if (machsvc::busy() || ble::running()) return set(6, 4, "a brew is running: update after it"), false;
  // audit P0 / F1: no install while a brew, a manual page or a lock (recipe or manual) holds the machine
  if (j == Job::Install)
    if (const char *why = ota::install_blocker(quiet_now())) return set(6, 4, why), false;
  if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL) < kNeedsInternal) return set(6, 5, "not enough memory now"), false;
  g_busy = true;
  // an internal stack: esp_ota_write needs one (the flash cache is off while it writes)
  if (xTaskCreatePinnedToCore(task, "ota", 6144, (void *)(uintptr_t)j, 2, nullptr, 0) != pdPASS) {
    g_busy = false;
    return set(6, 5, "not enough memory now"), false;
  }
  return true;
}

// ---- the rollback test aid (development console only): the next image started by an update fails before it confirms
// itself. A Production build has neither the command nor the check at start.
void arm_crash_test() {}

// ---- hooks
void h_view(ui::UpdateView &v) {
  if (!g_mu) return;
  xSemaphoreTake(g_mu, portMAX_DELAY);
  v.phase = g_phase, v.err = g_err, v.progress = g_progress;
  snprintf(v.next, sizeof v.next, "%s", g_next.c_str());
  xSemaphoreGive(g_mu);
  snprintf(v.now, sizeof v.now, "%s", running_version());
}
bool h_check() { return run(Job::Check); }
bool h_install() { return g_phase == 3 && run(Job::Install); }
const ui::UpdateHooks g_hooks = {h_view, h_check, h_install};
const char *state_name(esp_ota_img_states_t s) {
  switch (s) {
    case ESP_OTA_IMG_NEW: return "new";
    case ESP_OTA_IMG_PENDING_VERIFY: return "pending verify";
    case ESP_OTA_IMG_VALID: return "valid";
    case ESP_OTA_IMG_INVALID: return "invalid";
    case ESP_OTA_IMG_ABORTED: return "aborted";
    default: return "undefined";
  }
}
}  // namespace

void start() {
  g_mu = xSemaphoreCreateMutex();
  arm_crash_test();
  const esp_partition_t *run_p = esp_ota_get_running_partition(), *boot_p = esp_ota_get_boot_partition();
  esp_ota_img_states_t st = ESP_OTA_IMG_UNDEFINED;
  esp_ota_get_state_partition(run_p, &st);
  ESP_LOGI(TAG, "running %s from %s (%s), boot slot %s", running_version(), run_p ? run_p->label : "?", state_name(st),
           boot_p ? boot_p->label : "?");
}

const ui::UpdateHooks *hooks() { return &g_hooks; }

bool console(const char *line) {
  if (strncmp(line, "ota", 3) != 0 || (line[3] && line[3] != ' ')) return false;
  const char *a = line[3] ? line + 4 : "";
  if (!*a) {
    const esp_partition_t *run_p = esp_ota_get_running_partition(), *boot_p = esp_ota_get_boot_partition(),
                          *next_p = esp_ota_get_next_update_partition(nullptr);
    esp_ota_img_states_t st = ESP_OTA_IMG_UNDEFINED;
    esp_ota_get_state_partition(run_p, &st);
    ui::UpdateView v;
    h_view(v);
    xSemaphoreTake(g_mu, portMAX_DELAY);
    const std::string detail = g_detail;
    xSemaphoreGive(g_mu);
    printf("[ota] running %s from %s (%s) | boot %s | next %s | phase %d err %d %s | progress %d%% | found %s\n", v.now,
           run_p->label, state_name(st), boot_p ? boot_p->label : "?", next_p ? next_p->label : "-", v.phase, v.err,
           detail.c_str(), v.progress, v.next[0] ? v.next : "-");
    return true;
  }
  if (!strcmp(a, "check")) return printf("[ota] check: %s\n", h_check() ? "started" : "refused"), true;
  if (!strcmp(a, "boot app0")) {  // back to the slot USB flashing writes (the recovery step after B7's checks)
    {  // never while a brew, a manual page or a lock holds the machine (the same check as an install)
      display::Guard g;
      if (const char *why = ota::install_blocker(quiet_now())) return printf("[ota] boot app0: refused: %s\n", why), true;
    }
    const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, nullptr);
    if (!p || esp_ota_set_boot_partition(p) != ESP_OK) return printf("[ota] boot app0: refused\n"), true;
    printf("[ota] boot app0: set, restarting\n");
    vTaskDelay(pdMS_TO_TICKS(300));
    esp_restart();
  }
  printf("[ota] usage: ota | ota check | ota boot app0\n");
  return true;
}

}  // namespace xbp::otasvc
