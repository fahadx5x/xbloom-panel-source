// B2 (N5a): Wi-Fi (station only) and the network clock (SNTP).
//
// Credentials:
//   - typed on the panel by the owner; saved only once they have connected;
//   - kept in NVS, Native's own namespace "xbpn_net" (never a Rev 3 namespace); NVS is never erased, and if it cannot
//     be opened, credentials work for this session only;
//   - never logged, never printed by the console (the network name is printed as its length only).
// The Wi-Fi driver keeps nothing of its own in NVS (CONFIG_ESP_WIFI_NVS_ENABLED=n, WIFI_STORAGE_RAM), so a network
// stored by Rev 3 is neither read nor used.
//
// The radio is off until a network is saved, a scan is asked for, or a network is joined. Lost networks are retried
// with a growing back-off (1 s ... 60 s), never given up (xbp::cfg::WifiPolicy).
//
// Clock: SNTP after the first connection (servers as Rev 3: pool.ntp.org, time.google.com, time.cloudflare.com). The
// time is trusted once synced; a software restart keeps it (the chip's RTC keeps counting), a power cut does not.
#pragma once
#include <cstdint>
#include <ctime>

#include "xbp/settings.hpp"

namespace xbp::net {

struct Status {
  cfg::WifiState state = cfg::WifiState::NotSetUp;
  cfg::WifiFail fail = cfg::WifiFail::None;
  char ssid[33] = {};       // the network in use or being tried (shown on screen, never logged)
  int8_t rssi = 0;          // dBm while connected
  char ip[16] = {};
  bool saved = false;       // a network is saved (NVS)
  bool nvs_ok = false;      // NVS could be opened: false = credentials are kept for this session only
  bool scanning = false;
  bool time_ok = false;     // trusted time (synced, or kept over a software restart)
  bool time_synced = false; // synced over the network since start
  uint32_t reconnects = 0, syncs = 0;
  uint8_t internet = 0;     // while connected: 0 checking, 1 the internet answers, 2 down (cfg::Internet)
};
struct Ap {
  char ssid[33];
  int8_t rssi;
  bool open;
};

bool start(int tz_min);  // reads the saved network (if any) and connects; false: Wi-Fi could not start
void status(Status &s);
bool scan();                                  // starts a scan (the radio comes on); false: busy or not possible now
int scan_results(Ap *out, int max);           // the last scan, strongest first; -1 while a scan runs
bool join(const char *ssid, const char *pass);  // a trial: saved only once it connects. The caller wipes its copy.
void forget();                                // disconnect, remove the saved network, radio off
void drop(uint32_t hold_ms);                  // test aid: the network "goes away" for hold_ms, then is retried
// test aid (B6): the panel's own Wi-Fi transmit power in 0.25 dBm (8..84), until the next restart. 0: read only.
// Returns the power now, -1 on error. A weak link without touching the router.
int tx_power(int quarter_dbm);
void set_tz(int tz_min);
bool local_time(struct tm &out);              // false: no trusted time yet
const char *state_name(cfg::WifiState s);

}  // namespace xbp::net
