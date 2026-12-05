// B4 (N5b): the xBloom account on the panel.
//   - HTTPS with the certificate checked: xBloom's against the bundle.
//   - tu* bodies RSA-encrypted (xBloom's public key).
//   - The session in NVS namespace xbpn_acct (Rev 3 D38/D42: the token only with CONFIG_XBP_KEEP_SESSION). Nothing
//     secret is logged: no password, token, member id or email.
//   - One task on core 0 does the network, so the screen never waits; the library changes go through the display lock
//     one recipe at a time. A sync waits while a brew is being prepared or runs (owner, 2026-11-20): machine commands
//     and Stop are never delayed by it.
//   - Recipes marked as test data (HWTEST) are never sent (xbp_account).
#include "account_service.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "machine_service.hpp"
#include "xbp/ble_link.hpp"
#include "xbp/radio_gate.hpp"
#include "mbedtls/pk.h"
#include "nvs.h"
#include "sdkconfig.h"
#include "xbp/account.hpp"
#include "xbp/display.hpp"
#include "xbp/net.hpp"
#include "xbp/storage.hpp"
#include "lvgl.h"

namespace xbp::acctsvc {
namespace {
constexpr const char *TAG = "acct";
constexpr const char *kNs = "xbpn_acct";
constexpr int64_t kAutoSyncMs = 15 * 60 * 1000;  // as Rev 3
// HTTPS needs internal RAM for the handshake; below this it waits rather than fail inside the TLS stack
constexpr size_t kTlsNeedsInternal = 24 * 1024;

const char *const kBase = "https://client-api.xbloom.com/";
// The public key every xBloom client uses (published in xbloom-py, MIT): public data, not a secret.
const char kXbloomKey[] =
    "-----BEGIN PUBLIC KEY-----\n"
    "MIGfMA0GCSqGSIb3DQEBAQUAA4GNADCBiQKBgQC4LF40GZ72SdhMyl765K/i4nY5\n"
    "CPcHz2Q1IKWKZ9S79xmK7G8pUhbVf4EZLvnNF1+9IvOFQUKV5Z7ZNNviqSpnql9t\n"
    "AT+8+J/He0R7pcirvVSxgdr2i9V/C/gmqAEZ5qVTzRnd3uWdFoKzPdEBxP0IporJ\n"
    "1VBbCv90yBSOhVxO+QIDAQAB\n"
    "-----END PUBLIC KEY-----\n";
const char *key_pem() { return kXbloomKey; }

// ---- the network: one POST over HTTPS
size_t g_min_internal = SIZE_MAX;  // the lowest internal RAM seen around a request (memory check)
void note_mem() {
  const size_t f = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  if (f < g_min_internal) g_min_internal = f;
}
struct EspHttp : acct::Http {
  acct::HttpResult post(const std::string &ep, const std::string &body) override {
    acct::HttpResult r;
    net::Status ns;
    net::status(ns);
    if (ns.state != cfg::WifiState::Connected) return r.err = "No network", r;
    if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL) < kTlsNeedsInternal) return r.err = "Low memory, later", r;
    // B6: counted first (a brew's Bluetooth start waits for this request), then a brew that started meanwhile, or
    // Bluetooth up, comes first: the rest of the sync waits for its end
    gate::HttpsScope in_flight;
    if (machsvc::busy() || ble::running()) return r.err = "Waits for the brew", r;
    const std::string url = std::string(kBase) + ep;
    esp_http_client_config_t c = {};
    c.url = url.c_str();
    c.method = HTTP_METHOD_POST;
    c.timeout_ms = 20000;
    c.crt_bundle_attach = esp_crt_bundle_attach;
    c.buffer_size = 4096;
    c.buffer_size_tx = 2048;
    c.keep_alive_enable = false;
    esp_http_client_handle_t h = esp_http_client_init(&c);
    if (!h) return r.err = "out of memory", r;
    esp_http_client_set_header(h, "Content-Type", "application/json");
    esp_http_client_set_header(h, "Referer", "https://share-h5.xbloom.com/");
    esp_http_client_set_header(h, "User-Agent", "Mozilla/5.0 (iPhone; CPU iPhone OS 17_0 like Mac OS X)");
    note_mem();
    if (esp_http_client_open(h, (int)body.size()) != ESP_OK) {
      note_mem();
      esp_http_client_cleanup(h);
      return r.err = "No connection to xBloom", r;
    }
    note_mem();
    if (esp_http_client_write(h, body.data(), (int)body.size()) != (int)body.size()) {
      esp_http_client_cleanup(h);
      return r.err = "No connection to xBloom", r;
    }
    esp_http_client_fetch_headers(h);
    r.sent = true;
    r.status = esp_http_client_get_status_code(h);
    char buf[1024];
    int n;
    while ((n = esp_http_client_read(h, buf, sizeof buf)) > 0) {
      r.body.append(buf, (size_t)n);
      if (r.body.size() > 4u * 1024 * 1024) break;
    }
    note_mem();
    esp_http_client_close(h);
    esp_http_client_cleanup(h);
    return r;
  }
};

// ---- RSA: 117-byte pieces, PKCS#1 v1.5, joined, base64 (the app's scheme)
int rng(void *, unsigned char *out, size_t n) {
  esp_fill_random(out, n);
  return 0;
}
bool rsa_b64(const std::string &plain, std::string &b64) {
  mbedtls_pk_context pk;
  mbedtls_pk_init(&pk);
  const char *pem = key_pem();
  bool ok = mbedtls_pk_parse_public_key(&pk, (const unsigned char *)pem, strlen(pem) + 1) == 0;
  std::string cipher;
  const size_t block = ok ? mbedtls_pk_get_len(&pk) : 0;
  std::vector<unsigned char> out(block ? block : 1);
  for (size_t off = 0; ok && off < plain.size(); off += 117) {
    const size_t n = std::min<size_t>(117, plain.size() - off);
    size_t olen = 0;
    ok = mbedtls_pk_encrypt(&pk, (const unsigned char *)plain.data() + off, n, out.data(), &olen, block, rng, nullptr) == 0 &&
         olen == block;
    if (ok) cipher.append((const char *)out.data(), olen);
  }
  mbedtls_pk_free(&pk);
  if (ok) b64 = acct::base64(cipher);
  return ok;
}

// ---- flash work runs on the LVGL task: this task's stack is in PSRAM (8 KB of internal RAM saved, B4 memory check),
// and a flash read or write needs an internal stack (the caches are off while it runs)
struct UiJob {
  std::function<void()> fn;
  SemaphoreHandle_t done;
};
void ui_job_cb(void *p) {
  UiJob *j = (UiJob *)p;
  j->fn();
  xSemaphoreGive(j->done);
}
bool on_ui(std::function<void()> fn) {
  UiJob j{std::move(fn), xSemaphoreCreateBinary()};
  if (!j.done) return false;
  {
    display::Guard g;
    lv_async_call(ui_job_cb, &j);
  }
  const bool ok = xSemaphoreTake(j.done, pdMS_TO_TICKS(30000)) == pdTRUE;
  if (ok) vSemaphoreDelete(j.done);  // on a timeout the job may still run: leave its semaphore (never seen)
  return ok;
}

// ---- the session in NVS (never the password)
struct NvsKeeper : acct::Keeper {
  bool load(acct::Session &s) override {
    bool r = false;
    on_ui([&] { r = load_now(s); });
    return r;
  }
  bool save(const acct::Session &s) override {
    bool r = false;
    on_ui([&] { r = save_now(s); });
    return r;
  }
  void clear() override {
    on_ui([&] { clear_now(); });
  }
  bool load_now(acct::Session &s) {
    nvs_handle_t h;
    if (nvs_open(kNs, NVS_READONLY, &h) != ESP_OK) return false;  // never signed in
    size_t n = 0;
    bool ok = nvs_get_str(h, "email", nullptr, &n) == ESP_OK && n > 1;
    if (ok) {
      s.email.assign(n, '\0');
      nvs_get_str(h, "email", &s.email[0], &n);
      s.email.resize(n - 1);
    }
#if CONFIG_XBP_KEEP_SESSION
    int64_t member = 0;
    size_t tn = 0;
    if (ok && nvs_get_i64(h, "member", &member) == ESP_OK && nvs_get_str(h, "token", nullptr, &tn) == ESP_OK && tn > 1) {
      s.member = member;
      s.token.assign(tn, '\0');
      nvs_get_str(h, "token", &s.token[0], &tn);
      s.token.resize(tn - 1);
    }
#endif
    nvs_close(h);
    return ok;
  }
  bool save_now(const acct::Session &s) {
    nvs_handle_t h;
    if (nvs_open(kNs, NVS_READWRITE, &h) != ESP_OK) return false;
    bool ok = nvs_set_str(h, "email", s.email.c_str()) == ESP_OK;
#if CONFIG_XBP_KEEP_SESSION
    if (s.valid()) ok = ok && nvs_set_i64(h, "member", s.member) == ESP_OK && nvs_set_str(h, "token", s.token.c_str()) == ESP_OK;
    else nvs_erase_key(h, "member"), nvs_erase_key(h, "token");
#endif
    ok = ok && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    return ok;
  }
  void clear_now() {
    nvs_handle_t h;
    if (nvs_open(kNs, NVS_READONLY, &h) != ESP_OK) return;  // nothing was kept
    nvs_close(h);
    if (nvs_open(kNs, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_erase_all(h);  // this namespace only
    nvs_commit(h);
    nvs_close(h);
  }
};

// ---- the library, on the LVGL task, a few recipes at a time (the screen keeps running in between)
struct PanelLib : acct::Library {
  bool all(std::vector<lib::Recipe> &out) override {
    std::vector<lib::Id> ids;
    bool ready = false;
    on_ui([&] {
      ready = storage::library_ready();
      if (!ready) return;
      lib::Store &s = storage::library();
      ids.reserve(s.size());
      for (size_t i = 0; i < s.size(); ++i) ids.push_back(s.row(i).id);
    });
    if (!ready) return false;
    out.reserve(ids.size());
    for (size_t a = 0; a < ids.size(); a += 8) {
      if (!on_ui([&] {
            for (size_t i = a; i < ids.size() && i < a + 8; ++i) {
              lib::Recipe r;
              if (storage::library().load(ids[i], r) == lib::Err::Ok) out.push_back(std::move(r));
            }
          }))
        return false;
    }
    return true;
  }
  bool put(lib::Recipe &r) override {
    bool ok = false;
    on_ui([&] { ok = storage::save(r) == lib::Err::Ok; });
    return ok;
  }
  bool remove(const lib::Id &id) override {
    bool ok = false;
    on_ui([&] { ok = storage::library().remove(id) == lib::Err::Ok; });  // for good: the sync's own removals
    return ok;
  }
  lib::Id new_id() override { return storage::new_id(); }
  std::string link_key() override {
    std::string k;
    on_ui([&] { storage::small_read("account_link.txt", k); });
    return k;
  }
  bool set_link_key(const std::string &k) override {
    bool ok = false;
    on_ui([&] { ok = storage::small_write("account_link.txt", k); });
    return ok;
  }
};

// ---- the service
enum class Cmd : uint8_t { SignIn, SignOut, Sync };
struct Msg {
  Cmd cmd;
  char email[96];
  char pass[96];
};
EspHttp g_http;
NvsKeeper g_keeper;
PanelLib g_lib;
acct::Account *g_acct = nullptr;
QueueHandle_t g_q = nullptr;
SemaphoreHandle_t g_mu = nullptr;
struct View {
  acct::State state = acct::State::SignedOut;
  std::string email, error;
  int kind = 0;  // ui::AccountView::err_kind
  int created = 0, shared = 0, conflicts = 0;
  bool busy = false, waiting_brew = false;
  // B02: the first sync with this account, shown and held until the owner taps Sync now
  bool preview = false;
  acct::Account::Preview pv;
  int64_t last_sync_s = 0;  // local seconds of the last good sync (0 never)
  std::string last;         // its time, "07:30"
} g_v;
int64_t g_next_auto = 0;
bool g_want_sync = false;

void wipe(void *p, size_t n) {
  volatile uint8_t *b = (volatile uint8_t *)p;
  while (n--) *b++ = 0;
}
int64_t now_ms() { return esp_timer_get_time() / 1000; }
int64_t local_now() {
  struct tm t;
  if (!net::local_time(t)) return 0;
  return (int64_t)mktime(&t);  // only for "last sync" text
}
// what the page says: 0 nothing, 1 no connection, 2 wrong email or password, 3 expired, 4 the sync did not finish
int kind_of(acct::Res r, bool signing_in) {
  switch (r) {
    case acct::Res::Ok: return 0;
    case acct::Res::Offline: return 1;
    case acct::Res::Expired: return 3;
    case acct::Res::Refused: return signing_in ? 2 : 4;
    default: return 4;
  }
}
void set_view(acct::State st, const std::string &err, int kind = 0) {
  xSemaphoreTake(g_mu, portMAX_DELAY);
  g_v.state = st;
  g_v.email = g_acct->email();
  g_v.error = err;
  g_v.kind = kind;
  g_v.created = g_acct->created_count();
  g_v.shared = g_acct->shared_count();
  xSemaphoreGive(g_mu);
}
// B02: the real account's lists (85 recipes, beside the 209 on the panel) are hundreds of small allocations. Below
// CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL (512 B) malloc puts them in internal RAM first, which took it down to 1 KB (the
// heap's low-water mark) during the first syncs. For the length of a sync or preview, malloc prefers PSRAM for every
// size; explicit internal allocations (task stacks, Wi-Fi buffers, DMA) are unchanged. The true lowest internal free
// over the sync is logged.
bool g_psram_first = true;  // the console can turn it off to compare (B02 measurement)
struct PsramFirst {
  bool mon, on;
  PsramFirst() {
    mon = heap_caps_monitor_local_minimum_free_size_start() == ESP_OK;
    on = g_psram_first;
    if (on) heap_caps_malloc_extmem_enable(0);
  }
  ~PsramFirst() {
    if (on) heap_caps_malloc_extmem_enable(CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL);
    if (!mon) return;
    ESP_LOGI(TAG, "sync memory (PSRAM first %d): lowest internal free %u (true low-water over the sync) | now %u", on,
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    heap_caps_monitor_local_minimum_free_size_stop();
  }
};
void do_sync_body(bool manual);
void do_sync(bool manual) {
  PsramFirst scope;
  do_sync_body(manual);
}
void do_sync_body(bool manual) {
  // B02: a first sync with this account (the library linked elsewhere, or nowhere) only counts what it would do; the
  // owner's next tap on Sync now carries it out. Automatic syncs never do.
  bool go = true;
  if (g_acct->first_sync(g_lib)) {
    xSemaphoreTake(g_mu, portMAX_DELAY);
    go = manual && g_v.preview;
    xSemaphoreGive(g_mu);
  }
  if (!go) {
    if (machsvc::busy() || ble::running()) return;
    xSemaphoreTake(g_mu, portMAX_DELAY);
    g_v.busy = true;
    xSemaphoreGive(g_mu);
    acct::Account::Preview p;
    std::string err;
    const acct::Res r = g_acct->preview(g_lib, p, err);
    ESP_LOGI(TAG, "first sync preview: %s | to receive %d, update here %d, remove here %d | to send: new %d changed %d "
                  "deleted %d | conflicts %d | test data kept on the panel %d, made test %d | nothing written or sent",
             acct::res_name(r), p.received, p.updated_local, p.removed_local, p.send_new, p.send_changed, p.send_deleted,
             p.conflicts, p.test_kept, p.marked_test);
    set_view(g_acct->state(), r == acct::Res::Ok ? "" : err, r == acct::Res::Ok ? 0 : kind_of(r, false));
    xSemaphoreTake(g_mu, portMAX_DELAY);
    g_v.busy = false;
    g_v.preview = r == acct::Res::Ok, g_v.pv = p;
    xSemaphoreGive(g_mu);
    g_next_auto = now_ms() + kAutoSyncMs;
    return;
  }
  // a brew first, and no HTTPS while Bluetooth is up (B6: TLS needs about 24 KB of internal RAM, BLE leaves ~25 KB)
  if (machsvc::busy() || ble::running()) {
    xSemaphoreTake(g_mu, portMAX_DELAY);
    g_v.waiting_brew = true;
    xSemaphoreGive(g_mu);
    g_want_sync = true;
    return;
  }
  xSemaphoreTake(g_mu, portMAX_DELAY);
  g_v.busy = true, g_v.waiting_brew = false;
  xSemaphoreGive(g_mu);
  acct::Report rep;
  std::string err;
  g_min_internal = SIZE_MAX;
  const int64_t t0 = now_ms();
  const acct::Res r = g_acct->sync(g_lib, rep, err);
  ESP_LOGI(TAG, "sync: %s in %lld ms | pulled %d added %d updated %d removed %d | sent: new %d changed %d deleted %d | "
                "conflicts %d failed %d test-data skipped %d unlinked %d marked-test %d | internal min %u",
           acct::res_name(r), now_ms() - t0, rep.pulled, rep.added, rep.updated_local, rep.removed_local,
           rep.created_remote, rep.updated_remote, rep.deleted_remote, rep.conflicts, rep.failed, rep.skipped_test,
           rep.unlinked, rep.marked_test, (unsigned)g_min_internal);
  if (rep.added || rep.updated_local || rep.removed_local || rep.conflicts || rep.unlinked) {
    display::Guard g;
    ui::library_changed();
  }
  if (r == acct::Res::Offline && (machsvc::busy() || ble::running())) {  // a brew began during the sync: after it
    xSemaphoreTake(g_mu, portMAX_DELAY);
    g_v.busy = false, g_v.waiting_brew = true;
    xSemaphoreGive(g_mu);
    g_want_sync = true;
    return;
  }
  set_view(g_acct->state(), r == acct::Res::Ok ? (rep.failed ? err : "") : err,
           r == acct::Res::Ok ? (rep.failed ? 4 : 0) : kind_of(r, false));
  xSemaphoreTake(g_mu, portMAX_DELAY);
  g_v.busy = false;
  if (r == acct::Res::Ok) g_v.preview = false;
  g_v.conflicts = rep.conflicts;
  if (r == acct::Res::Ok) {
    g_v.last_sync_s = local_now() ? local_now() : 1;
    struct tm t;
    char b[16] = "";
    if (net::local_time(t)) snprintf(b, sizeof b, "%02d:%02d", t.tm_hour, t.tm_min);
    g_v.last = b;
  }
  xSemaphoreGive(g_mu);
  g_next_auto = now_ms() + kAutoSyncMs;
}
void task(void *) {
  g_acct->begin();  // the kept session (NVS, read on the LVGL task)
  set_view(g_acct->state(), g_acct->state() == acct::State::Expired ? "Session expired" : "",
           g_acct->state() == acct::State::Expired ? 3 : 0);
  ESP_LOGI(TAG, "account: %s", g_acct->state() == acct::State::SignedIn ? "signed in" : g_acct->state() == acct::State::Expired ? "expired" : "signed out");
  Msg m;
  for (;;) {
    if (xQueueReceive(g_q, &m, pdMS_TO_TICKS(2000)) == pdTRUE) {
      if (m.cmd == Cmd::SignIn) {
        std::string err;
        xSemaphoreTake(g_mu, portMAX_DELAY);
        g_v.busy = true;
        xSemaphoreGive(g_mu);
        const acct::Res r = g_acct->sign_in(m.email, std::string(m.pass), err);
        wipe(m.pass, sizeof m.pass);
        xSemaphoreTake(g_mu, portMAX_DELAY);
        g_v.busy = false;
        xSemaphoreGive(g_mu);
        set_view(g_acct->state(), r == acct::Res::Ok ? "" : err, kind_of(r, true));
        if (r == acct::Res::Ok) do_sync(false);
      } else if (m.cmd == Cmd::SignOut) {
        g_acct->sign_out();
        xSemaphoreTake(g_mu, portMAX_DELAY);
        g_v.preview = false;
        xSemaphoreGive(g_mu);
        set_view(g_acct->state(), "");
      } else {
        do_sync(true);  // Sync now (the page or the console)
      }
      wipe(&m, sizeof m);
      continue;
    }
    // automatic: every 15 minutes while signed in, and as soon as a brew that held a sync back is over
    if (g_acct->state() == acct::State::SignedIn && (g_want_sync ? !machsvc::busy() && !ble::running() : now_ms() >= g_next_auto)) {
      net::Status ns;
      net::status(ns);
      if (ns.state == cfg::WifiState::Connected) {
        g_want_sync = false;
        do_sync(false);
      }
    }
  }
}
bool post(Msg &m) {
  const bool ok = g_q && xQueueSend(g_q, &m, pdMS_TO_TICKS(50)) == pdTRUE;
  wipe(&m, sizeof m);
  return ok;
}

// ---- hooks for the pages
void h_view(ui::AccountView &v) {
  if (!g_mu) return;
  xSemaphoreTake(g_mu, portMAX_DELAY);
  v.state = g_v.state == acct::State::SignedIn ? 1 : g_v.state == acct::State::Expired ? 2 : 0;
  snprintf(v.email, sizeof v.email, "%s", g_v.email.c_str());
  snprintf(v.error, sizeof v.error, "%s", g_v.error.c_str());
  v.err_kind = g_v.kind;
  v.created = g_v.created, v.shared = g_v.shared, v.conflicts = g_v.conflicts;
  v.busy = g_v.busy, v.waiting_brew = g_v.waiting_brew;
  v.preview = g_v.preview, v.pv_receive = g_v.pv.received, v.pv_send = g_v.pv.send_new + g_v.pv.send_changed + g_v.pv.send_deleted;
  v.pv_test = g_v.pv.test_kept;
  v.last_sync_s = g_v.last_sync_s;
  snprintf(v.last_sync, sizeof v.last_sync, "%s", g_v.last.c_str());
  xSemaphoreGive(g_mu);
}
bool h_sign_in(const char *email, const char *pass) {
  if (!email || !*email || !pass || !*pass) return false;
  Msg m = {};
  m.cmd = Cmd::SignIn;
  snprintf(m.email, sizeof m.email, "%s", email);
  snprintf(m.pass, sizeof m.pass, "%s", pass);
  xSemaphoreTake(g_mu, portMAX_DELAY);
  g_v.busy = true, g_v.error.clear();
  xSemaphoreGive(g_mu);
  return post(m);
}
void h_sign_out() {
  Msg m = {};
  m.cmd = Cmd::SignOut;
  post(m);
}
bool h_sync() {
  Msg m = {};
  m.cmd = Cmd::Sync;
  return post(m);
}
const ui::AccountHooks g_hooks = {h_view, h_sign_in, h_sign_out, h_sync};
}  // namespace

void start() {
  if (g_acct) return;
  g_mu = xSemaphoreCreateMutex();
  g_q = xQueueCreate(4, sizeof(Msg));
  g_acct = new acct::Account(g_http, rsa_b64, &g_keeper, [](const std::string &l) { ESP_LOGI(TAG, "%s", l.c_str()); });
  g_acct->set_server(kBase);
  g_next_auto = now_ms() + 30000;  // the first automatic sync shortly after start, once the network is up
  // PSRAM stack (internal RAM is the scarce resource, ADR-021): this task never touches flash itself (on_ui)
  xTaskCreatePinnedToCoreWithCaps(task, "acct", 8192, nullptr, 2, nullptr, 0, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  ESP_LOGI(TAG, "account service: client-api.xbloom.com");
}
const ui::AccountHooks *hooks() { return &g_hooks; }

bool console(const char *line) {
  if (!strcmp(line, "acct")) {
    ui::AccountView v;
    h_view(v);
    printf("[acct] %s | busy %d waiting-brew %d | created %d shared %d conflicts %d | last sync %s | %s | email %u chars | "
           "%s | internal free %u min-in-requests %u\n",
           v.state == 1 ? "signed in" : v.state == 2 ? "expired" : "signed out", v.busy, v.waiting_brew, v.created, v.shared,
           v.conflicts, v.last_sync_s ? "done" : "never", v.error[0] ? v.error : "-", (unsigned)strlen(v.email),
           v.mock ? "TEST" : "xbloom", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
           (unsigned)(g_min_internal == SIZE_MAX ? 0 : g_min_internal));
    return true;
  }
  return false;
}

}  // namespace xbp::acctsvc
