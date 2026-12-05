#include "xbp/ble_link.hpp"

#include <climits>
#include <cstring>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "host/ble_hs.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "xbp/machine_wire.hpp"

namespace xbp::ble {
namespace {
constexpr const char *TAG = "ble";

// Link events from the NimBLE host task to the controller's task.
struct Ev {
  uint8_t kind;  // 0 link up, 1 link down, 2 notification
  uint16_t len;
  uint8_t data[244];
};
QueueHandle_t g_q = nullptr;
volatile bool g_running = false, g_synced = false;
uint16_t g_conn = BLE_HS_CONN_HANDLE_NONE, g_tx = 0, g_rx = 0, g_cccd = 0;

void post(uint8_t kind, const uint8_t *d = nullptr, size_t n = 0) {
  if (!g_q) return;
  Ev e;
  e.kind = kind;
  e.len = (uint16_t)(n > sizeof e.data ? sizeof e.data : n);
  if (n) std::memcpy(e.data, d, e.len);
  if (xQueueSend(g_q, &e, 0) != pdTRUE) ESP_LOGW(TAG, "event queue full: dropped");
}

void host_task(void *) {
  nimble_port_run();  // returns after nimble_port_stop()
  nimble_port_freertos_deinit();
}
void on_sync() { g_synced = true; }
void on_reset(int reason) { ESP_LOGW(TAG, "host reset %d", reason); }

// Starting the stack takes about 31 KB of internal RAM. Below this much free it is refused, never attempted: a failed
// allocation inside the controller's init aborts (seen in B2 with Wi-Fi running, 2026-11-20).
constexpr size_t kStartNeedsInternal = 48 * 1024;
bool start_stack() {
  if (g_running) return true;
  const size_t free_int = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  if (free_int < kStartNeedsInternal) {
    ESP_LOGW(TAG, "not started: internal RAM %u < %u", (unsigned)free_int, (unsigned)kStartNeedsInternal);
    return false;
  }
  if (!g_q) g_q = xQueueCreateWithCaps(16, sizeof(Ev), MALLOC_CAP_SPIRAM);
  if (!g_q) return false;
  g_synced = false;
  // B02 measurement: the internal RAM low-water across the stack's start (controller and host init, then host sync).
  // A 100 ms sampler missed it; the heap's own low-water monitor does not.
  const bool mon = heap_caps_monitor_local_minimum_free_size_start() == ESP_OK;
  if (nimble_port_init() != ESP_OK) {
    if (mon) heap_caps_monitor_local_minimum_free_size_stop();
    return false;
  }
  const size_t after_init = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  ble_hs_cfg.sync_cb = on_sync;
  ble_hs_cfg.reset_cb = on_reset;
  nimble_port_freertos_init(host_task);
  g_running = true;
  for (int i = 0; i < 300 && !g_synced; ++i) vTaskDelay(pdMS_TO_TICKS(10));
  if (mon) {
    ESP_LOGI(TAG, "stack start: internal free before %u, after init %u, after sync %u | lowest during start %u",
             (unsigned)free_int, (unsigned)after_init, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
    heap_caps_monitor_local_minimum_free_size_stop();
  }
  return true;
}
void stop_stack() {
  if (!g_running) return;
  // B02 measurement: the low-water across the stop (the 7 KB dip appeared after a scan had ended)
  const size_t before = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  const bool mon = heap_caps_monitor_local_minimum_free_size_start() == ESP_OK;
  const int st = nimble_port_stop();
  const size_t after_stop = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  if (st == 0) nimble_port_deinit();
  if (mon) {
    ESP_LOGI(TAG, "stack stop: internal free before %u, after stop %u, after deinit %u | lowest during stop %u",
             (unsigned)before, (unsigned)after_stop, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
    heap_caps_monitor_local_minimum_free_size_stop();
  }
  g_running = false;
  g_synced = false;
}

const ble_uuid16_t kTx = BLE_UUID16_INIT(0xFFE1), kRx = BLE_UUID16_INIT(0xFFE2), kCccd = BLE_UUID16_INIT(0x2902);

int on_subscribed(uint16_t, const ble_gatt_error *err, ble_gatt_attr *, void *) {
  if (err->status == 0) post(0);  // the link counts as up only once notifications are on
  else ble_gap_terminate(g_conn, BLE_ERR_REM_USER_CONN_TERM);
  return 0;
}
int on_dsc(uint16_t conn, const ble_gatt_error *err, uint16_t, const ble_gatt_dsc *dsc, void *) {
  if (err->status == 0 && dsc && !g_cccd && dsc->handle > g_rx && ble_uuid_cmp(&dsc->uuid.u, &kCccd.u) == 0)
    g_cccd = dsc->handle;
  if (err->status == BLE_HS_EDONE) {
    static const uint8_t on[2] = {1, 0};
    if (!g_cccd || ble_gattc_write_flat(conn, g_cccd, on, sizeof on, on_subscribed, nullptr) != 0)
      ble_gap_terminate(conn, BLE_ERR_REM_USER_CONN_TERM);
  }
  return 0;
}
volatile bool g_log_chr = false;  // listen(): print each characteristic found
volatile int g_disc_reason = 0;
// Device Information: manufacturer, model, firmware, hardware, software (listen() with read_info)
constexpr uint16_t kInfo[5] = {0x2A29, 0x2A24, 0x2A26, 0x2A27, 0x2A28};
uint16_t g_info_h[5] = {};
char g_info_v[5][32] = {};
volatile int g_info_pending = 0;
int on_info(uint16_t, const ble_gatt_error *err, ble_gatt_attr *attr, void *arg) {
  const int i = (int)(intptr_t)arg;
  int len = -1;
  if (err->status == 0 && attr && attr->om) {
    len = OS_MBUF_PKTLEN(attr->om);
    const int n = len < (int)sizeof g_info_v[i] - 1 ? len : (int)sizeof g_info_v[i] - 1;  // longer: cut, not lost
    if (os_mbuf_copydata(attr->om, 0, n, g_info_v[i]) != 0) g_info_v[i][0] = 0;
    else g_info_v[i][n] = 0;
  }
  ESP_LOGI(TAG, "read 0x%04x: status %d len %d", kInfo[i], err->status, len);
  g_info_pending = 0;  // one read at a time
  return 0;
}
int on_chr(uint16_t conn, const ble_gatt_error *err, const ble_gatt_chr *chr, void *) {
  if (err->status == 0 && chr && g_log_chr) {
    char u[BLE_UUID_STR_LEN];
    ESP_LOGI(TAG, "characteristic %s handle %u props 0x%02x", ble_uuid_to_str(&chr->uuid.u, u), chr->val_handle,
             chr->properties);
    if (chr->uuid.u.type == BLE_UUID_TYPE_16)
      for (int i = 0; i < 5; ++i)
        if (chr->uuid.u16.value == kInfo[i]) g_info_h[i] = chr->val_handle;
  }
  if (err->status == 0 && chr) {
    if (ble_uuid_cmp(&chr->uuid.u, &kTx.u) == 0) g_tx = chr->val_handle;
    if (ble_uuid_cmp(&chr->uuid.u, &kRx.u) == 0) g_rx = chr->val_handle;
  } else if (err->status == BLE_HS_EDONE) {
    // FFE1 and FFE2 must both be present (BLE_PROTOCOL.md); otherwise this is not the machine
    if (!g_tx || !g_rx || ble_gattc_disc_all_dscs(conn, g_rx, 0xFFFF, on_dsc, nullptr) != 0)
      ble_gap_terminate(conn, BLE_ERR_REM_USER_CONN_TERM);
  }
  return 0;
}
// B02: the machine's replies are longer than the default 20-byte ATT payload, so without an MTU exchange it cannot
// notify them (the first handshake on the real machine got no answer). The central asks for the configured MTU
// (CONFIG_BT_NIMBLE_ATT_PREFERRED_MTU, 256) first, then discovers; Rev 3 did the same (setMTU 247).
volatile uint16_t g_mtu = 23;
int on_mtu(uint16_t conn, const ble_gatt_error *err, uint16_t mtu, void *) {
  g_mtu = err->status == 0 ? mtu : ble_att_mtu(conn);
  ESP_LOGI(TAG, "mtu %u (exchange status %d)", (unsigned)g_mtu, err->status);
  if (ble_gattc_disc_all_chrs(conn, 1, 0xFFFF, on_chr, nullptr) != 0) ble_gap_terminate(conn, BLE_ERR_REM_USER_CONN_TERM);
  return 0;
}
int on_gap(ble_gap_event *ev, void *) {
  switch (ev->type) {
    case BLE_GAP_EVENT_CONNECT:
      if (ev->connect.status != 0) {
        post(1);
        return 0;
      }
      g_conn = ev->connect.conn_handle;
      g_tx = g_rx = g_cccd = 0;
      g_mtu = 23;
      if (ble_gattc_exchange_mtu(g_conn, on_mtu, nullptr) != 0)  // no exchange: discover at the default MTU
        ble_gattc_disc_all_chrs(g_conn, 1, 0xFFFF, on_chr, nullptr);
      return 0;
    case BLE_GAP_EVENT_MTU:
      g_mtu = ev->mtu.value;
      return 0;
    case BLE_GAP_EVENT_DISCONNECT:
      g_disc_reason = ev->disconnect.reason;
      g_conn = BLE_HS_CONN_HANDLE_NONE;
      post(1);
      return 0;
    case BLE_GAP_EVENT_NOTIFY_RX:
      if (ev->notify_rx.attr_handle == g_rx) {
        uint8_t buf[244];
        uint16_t n = 0;
        if (ble_hs_mbuf_to_flat(ev->notify_rx.om, buf, sizeof buf, &n) == 0) post(2, buf, n);
      }
      return 0;
    default:
      return 0;
  }
}
}  // namespace

bool NimbleLink::open() {
  if (!pin_.set) {
    ESP_LOGW(TAG, "no machine pinned: not opening (setup and B02 come first)");
    return false;
  }
  if (!start_stack()) return false;
  for (int i = 0; i < 300 && !g_synced; ++i) vTaskDelay(pdMS_TO_TICKS(10));
  if (!g_synced) {
    stop_stack();
    return false;
  }
  ble_addr_t a;
  a.type = pin_.type;
  for (int k = 0; k < 6; ++k) a.val[k] = pin_.addr[5 - k];  // NimBLE keeps the address least significant first
  return ble_gap_connect(BLE_OWN_ADDR_PUBLIC, &a, 15000, nullptr, on_gap, nullptr) == 0;
}

void NimbleLink::release() {
  if (g_conn != BLE_HS_CONN_HANDLE_NONE) ble_gap_terminate(g_conn, BLE_ERR_REM_USER_CONN_TERM);
  for (int i = 0; i < 100 && g_conn != BLE_HS_CONN_HANDLE_NONE; ++i) vTaskDelay(pdMS_TO_TICKS(10));
  stop_stack();
}

bool NimbleLink::write(const machine::Bytes &f) {
  if (g_conn == BLE_HS_CONN_HANDLE_NONE || !g_tx) return false;
  return ble_gattc_write_no_rsp_flat(g_conn, g_tx, f.data(), (uint16_t)f.size()) == 0;  // Write Command only
}

void NimbleLink::poll(machine::Controller &c, int64_t now) {
  Ev e;
  while (g_q && xQueueReceive(g_q, &e, 0) == pdTRUE) {
    if (e.kind == 2) c.on_notify(e.data, e.len, now);
    else c.on_link(e.kind == 0, now);
  }
}

void NimbleLink::poll(const std::function<void(bool)> &on_link,
                      const std::function<void(const uint8_t *, size_t)> &on_notify) {
  Ev e;
  while (g_q && xQueueReceive(g_q, &e, 0) == pdTRUE) {
    if (e.kind == 2) on_notify(e.data, e.len);
    else on_link(e.kind == 0);
  }
}

bool running() { return g_running; }
SelfTest selftest() { return hold(0); }
SelfTest hold(uint32_t hold_ms) {
  SelfTest t;
  t.internal_before = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  t.psram_before = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
  const int64_t t0 = esp_timer_get_time();
  t.started = start_stack();
  for (int i = 0; t.started && i < 300 && !g_synced; ++i) vTaskDelay(pdMS_TO_TICKS(10));
  t.synced = g_synced;
  t.sync_ms = (uint32_t)((esp_timer_get_time() - t0) / 1000);
  t.internal_running = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  t.psram_running = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
  t.internal_min = t.internal_running;
  for (uint32_t waited = 0; t.started && waited < hold_ms; waited += 100) {
    vTaskDelay(pdMS_TO_TICKS(100));
    const uint32_t f = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    if (f < t.internal_min) t.internal_min = f;
  }
  stop_stack();
  vTaskDelay(pdMS_TO_TICKS(100));
  t.stopped = !g_running;
  t.internal_after = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  t.psram_after = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
  return t;
}

namespace {
// 0000e0ff-3c17-d293-8e48-14fe2e4da212, least significant byte first
const ble_uuid128_t kSvc = BLE_UUID128_INIT(0x12, 0xa2, 0x4d, 0x2e, 0xfe, 0x14, 0x48, 0x8e, 0x93, 0xd2, 0x17, 0x3c,
                                            0xff, 0xe0, 0x00, 0x00);
struct ScanState {
  ScanResult *r = nullptr;
  volatile bool done = false;
};
int on_disc(ble_gap_event *ev, void *arg) {
  auto *st = static_cast<ScanState *>(arg);
  if (ev->type == BLE_GAP_EVENT_DISC_COMPLETE) {
    st->done = true;
    return 0;
  }
  if (ev->type != BLE_GAP_EVENT_DISC) return 0;
  const auto &d = ev->disc;
  ScanResult &r = *st->r;
  uint8_t a[6];
  for (int k = 0; k < 6; ++k) a[k] = d.addr.val[5 - k];
  Seen *s = nullptr;
  for (int i = 0; i < r.n && !s; ++i)
    if (r.seen[i].type == d.addr.type && !std::memcmp(r.seen[i].addr, a, 6)) s = &r.seen[i];
  if (!s) {
    if (r.n >= (int)(sizeof r.seen / sizeof r.seen[0])) return 0;
    ++r.total;
    s = &r.seen[r.n++];
    *s = Seen();
    std::memcpy(s->addr, a, 6);
    s->type = d.addr.type;
  }
  if (d.rssi > s->rssi) s->rssi = d.rssi;
  if (d.event_type == BLE_HCI_ADV_RPT_EVTYPE_ADV_IND || d.event_type == BLE_HCI_ADV_RPT_EVTYPE_DIR_IND)
    s->connectable = true;
  ble_hs_adv_fields f;
  if (ble_hs_adv_parse_fields(&f, d.data, d.length_data) == 0) {
    for (int i = 0; i < f.num_uuids128; ++i)
      if (ble_uuid_cmp(&f.uuids128[i].u, &kSvc.u) == 0) s->service = true;
    if (f.name && f.name_len) {
      const size_t n = f.name_len < sizeof s->name - 1 ? f.name_len : sizeof s->name - 1;
      std::memcpy(s->name, f.name, n);
      s->name[n] = 0;
    }
  }
  return 0;
}
}  // namespace

bool Seen::candidate() const {
  if (service) return true;
  char low[sizeof name];
  for (size_t i = 0; i < sizeof name; ++i) low[i] = (name[i] >= 'A' && name[i] <= 'Z') ? name[i] + 32 : name[i];
  return std::strstr(low, "xbloom") != nullptr;
}

void scan(uint32_t ms, bool active, ScanResult &r, bool dedupe) {
  r = ScanResult();
  r.active = active;
  r.internal_min = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  r.started = start_stack();
  for (int i = 0; r.started && i < 300 && !g_synced; ++i) vTaskDelay(pdMS_TO_TICKS(10));
  r.synced = g_synced;
  if (r.synced) {
    static ScanState st;
    st.r = &r, st.done = false;
    ble_gap_disc_params p = {};
    p.passive = active ? 0 : 1;
    // every report keeps the strongest signal (the console); with dedupe, one per device: far less traffic from the
    // controller while the panel has little internal RAM (B02: 7 KB low with 25 devices around)
    p.filter_duplicates = dedupe ? 1 : 0;
    uint8_t own = BLE_OWN_ADDR_PUBLIC;
    ble_hs_id_infer_auto(0, &own);
    const bool mon = heap_caps_monitor_local_minimum_free_size_start() == ESP_OK;
    r.error = ble_gap_disc(own, (int32_t)ms, &p, on_disc, &st);
    for (uint32_t w = 0; r.error == 0 && !st.done && w < ms + 2000; w += 100) {
      vTaskDelay(pdMS_TO_TICKS(100));
      const uint32_t f = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
      if (f < r.internal_min) r.internal_min = f;
    }
    if (!st.done) ble_gap_disc_cancel();
    if (mon) {
      ESP_LOGI(TAG, "scan: %d devices, internal lowest during the scan %u", r.n,
               (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
      heap_caps_monitor_local_minimum_free_size_stop();
    }
  }
  stop_stack();
  vTaskDelay(pdMS_TO_TICKS(100));
}

ListenResult listen(const Pin &p, uint32_t ms, void (*on_frame)(const uint8_t *, uint16_t, uint32_t), bool read_info,
                    bool handshake, const std::vector<SeqStep> *seq, const SeqStop *stop) {
  ListenResult r;
  r.internal_min = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  NimbleLink link;  // write() is never called here
  link.pin(p);
  g_disc_reason = 0;
  g_log_chr = true;
  std::memset(g_info_h, 0, sizeof g_info_h);
  std::memset(g_info_v, 0, sizeof g_info_v);
  bool info_done = !read_info;
  bool hello_done = !handshake;
  // 8100 {185, 1}, as built for every recipe load (machine_wire.cpp); the only frame this function can write
  const machine::Bytes hello = machine::frame_u32(machine::code::Handshake, {185, 1});
  machine::Assembler as;
  size_t next = 0;            // the next step to write
  int64_t confirm_by = 0;     // waiting for the step just written
  int64_t send_at = 0;        // when the next step may go (its gap after the last confirmation)
  uint16_t want = 0;
  uint32_t alt_a = 0, alt_b = 0;
  constexpr int64_t kWaiting = INT64_MAX;  // send_at while a step waits for its activity
  int64_t wait_from = 0;
  bool brew_ok = false, grind_ok = false, have_base = false;
  float base_g = 0;
  const char *want_stop = nullptr;
  Ev e;
  while (g_q && xQueueReceive(g_q, &e, 0) == pdTRUE) {
  }
  const int64_t t0 = esp_timer_get_time();
  r.started = link.open();
  int64_t up_at = 0;
  // the connect may take up to 15 s; the listening time counts from the link being up
  for (bool down = false; r.started && !down;) {
    const int64_t now = esp_timer_get_time();
    if (up_at && now - up_at >= (int64_t)ms * 1000) break;
    if (!up_at && now - t0 > 20 * 1000000LL) break;  // never came up
    if (g_q && xQueueReceive(g_q, &e, pdMS_TO_TICKS(100)) == pdTRUE) {
      if (e.kind == 0) {
        r.linked = true;
        up_at = esp_timer_get_time();
        r.link_ms = (uint32_t)((up_at - t0) / 1000);
      } else if (e.kind == 1) {
        down = true;
        r.dropped = r.linked;
      } else {
        ++r.frames, r.bytes += e.len;
        if (on_frame) on_frame(e.data, e.len, (uint32_t)((esp_timer_get_time() - t0) / 1000));
        if (seq)
          as.feed(e.data, e.len, [&](const machine::Frame &f) {
            if (f.dir != machine::kFromMachine) return;
            if (stop && brew_ok && f.code == 20501 && f.payload.size() >= 4) {
              const float g = f.f32(0);
              if (!have_base) have_base = true, base_g = g;
              if (g - base_g > r.seq_weight_rise) r.seq_weight_rise = g - base_g;
              if (!r.seq_stop_sent && !want_stop && g - base_g > stop->max_rise_g) want_stop = "weight over limit";
            }
            if (f.code == machine::code::Activity && f.payload.size() >= 4 && !confirm_by && send_at == kWaiting &&
                next < seq->size() && f.u32(0) == (*seq)[next].wait_act) {
              send_at = esp_timer_get_time() + (int64_t)(*seq)[next].gap_ms * 1000;
              ESP_LOGI(TAG, "seq: activity %u seen, the next step follows", (unsigned)f.u32(0));
            }
            if (f.code == machine::code::Activity && f.payload.size() >= 4 && !r.seq_abort_activity) {
              const uint32_t a = f.u32(0);
              const bool awaited = !confirm_by && next < seq->size() && (*seq)[next].wait_act && a == (*seq)[next].wait_act;
              if (!awaited && ((a == 34 && !grind_ok) || (!brew_ok && (a == 16 || a == 30 || a == 35)))) {
                r.seq_abort_activity = a, r.seq_stopped = true, confirm_by = 0;
                ESP_LOGW(TAG, "seq: unexpected operation (activity %u): stopped, nothing more is written", (unsigned)a);
                return;
              }
            }
            if (!confirm_by) return;
            const bool echo = f.code == want;
            const bool act = f.code == machine::code::Activity && f.payload.size() >= 4 &&
                             ((alt_a && f.u32(0) == alt_a) || (alt_b && f.u32(0) == alt_b));
            if (!echo && !act) return;
            ++r.seq_confirmed;
            confirm_by = 0;
            ESP_LOGI(TAG, "seq: %u confirmed by %s", want, echo ? "its echo" : "the activity");
            if (next < seq->size()) {
              wait_from = esp_timer_get_time();
              send_at = (*seq)[next].wait_act ? kWaiting : wait_from + (int64_t)(*seq)[next].gap_ms * 1000;
            }
          });
      }
    }
    if (r.linked && !hello_done && g_conn != BLE_HS_CONN_HANDLE_NONE) {  // once, never repeated
      hello_done = true;
      r.hello_len = (uint8_t)(hello.size() < sizeof r.hello ? hello.size() : sizeof r.hello);
      std::memcpy(r.hello, hello.data(), r.hello_len);
      r.hello_sent = link.write(hello);
      ESP_LOGI(TAG, "handshake written once: %s", r.hello_sent ? "ok" : "failed (not retried)");
    }
    if (seq && stop && want_stop && !r.seq_stop_sent && !r.seq_abort_activity && r.linked &&
        g_conn != BLE_HS_CONN_HANDLE_NONE) {
      r.seq_stop_sent = true, r.seq_stopped = true, confirm_by = 0;  // once, never repeated; nothing after it
      snprintf(r.seq_stop_why, sizeof r.seq_stop_why, "%s", want_stop);
      const bool ok = link.write(stop->frame);
      ESP_LOGW(TAG, "seq: stop %u written once (%s)%s", (unsigned)(stop->frame[3] | (stop->frame[4] << 8)), want_stop,
               ok ? "" : ": the write failed");
    }
    if (seq && r.linked && !r.seq_stopped && g_conn != BLE_HS_CONN_HANDLE_NONE) {
      const int64_t t = esp_timer_get_time();
      if (!confirm_by && send_at == kWaiting && next < seq->size() &&
          t - wait_from > (int64_t)(*seq)[next].wait_max_ms * 1000) {
        if (stop && (brew_ok || grind_ok)) {
          want_stop = "awaited activity late";
        } else {
          r.seq_stopped = true;
          ESP_LOGW(TAG, "seq: activity %u not seen in time, stopped", (unsigned)(*seq)[next].wait_act);
        }
      } else if (confirm_by && t > confirm_by) {
        r.seq_stopped = true;  // not confirmed: stop, nothing re-sent
        confirm_by = 0;
        // once the motor or the water may be running, a missing confirmation writes the stop once (never the stop
        // itself again)
        if (stop && (brew_ok || grind_ok) && want != (uint16_t)(stop->frame[3] | (stop->frame[4] << 8)))
          want_stop = "a step not confirmed";
        ESP_LOGW(TAG, "seq: %u not confirmed within 3 s, stopped after %d frames", want, r.seq_sent);
      } else if (!confirm_by && next < seq->size() && t >= send_at) {
        const SeqStep &s = (*seq)[next++];
        want = (uint16_t)(s.frame[3] | (s.frame[4] << 8)), alt_a = s.alt_a, alt_b = s.alt_b;
        if (s.allow_brew) brew_ok = true;
        if (s.allow_grind) grind_ok = true;
        if (link.write(s.frame)) {
          ++r.seq_sent;
          confirm_by = t + 3000000LL;
          ESP_LOGI(TAG, "seq: wrote %u once (%u bytes)", want, (unsigned)s.frame.size());
        } else {
          r.seq_stopped = true;
          ESP_LOGW(TAG, "seq: write of %u failed, stopped (not retried)", want);
        }
      }
    }
    if (r.linked && !info_done && g_conn != BLE_HS_CONN_HANDLE_NONE) {  // GATT reads only, one after another
      info_done = true;
      for (int i = 0; i < 5; ++i) {
        if (!g_info_h[i]) {
          ESP_LOGW(TAG, "0x%04x not found", kInfo[i]);
          continue;
        }
        g_info_pending = 1;
        const int rc = ble_gattc_read(g_conn, g_info_h[i], on_info, (void *)(intptr_t)i);
        if (rc != 0) {
          ESP_LOGW(TAG, "read 0x%04x not sent: rc %d", kInfo[i], rc);
          continue;
        }
        for (int w = 0; w < 30 && g_info_pending > 0; ++w) vTaskDelay(pdMS_TO_TICKS(100));
      }
    }
    const uint32_t f = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    if (f < r.internal_min) r.internal_min = f;
  }
  std::memcpy(r.info, g_info_v, sizeof r.info);
  r.disc_reason = g_disc_reason;
  g_log_chr = false;
  if (r.started && !r.linked && g_conn == BLE_HS_CONN_HANDLE_NONE) ble_gap_conn_cancel();  // a connect still pending
  if (r.started) link.release();
  else stop_stack();
  vTaskDelay(pdMS_TO_TICKS(100));
  return r;
}

}  // namespace xbp::ble
