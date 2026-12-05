// B6: who uses the radio's share of internal RAM right now. An HTTPS request in flight counts here, so a brew's
// Bluetooth start can wait for it to end instead of failing (TLS and BLE do not both fit in internal RAM).
#pragma once
#include <atomic>

namespace xbp::gate {

inline std::atomic<int> &https_in_flight() {
  static std::atomic<int> n{0};
  return n;
}
struct HttpsScope {  // one HTTPS request, from opening the connection to closing it
  HttpsScope() { ++https_in_flight(); }
  ~HttpsScope() { --https_in_flight(); }
  HttpsScope(const HttpsScope &) = delete;
  HttpsScope &operator=(const HttpsScope &) = delete;
};

// F1 (priority 2, 2026-11-28): set by the update installer once it has checked, under the display lock, that no brew,
// manual page or lock is in the way; from then until the restart every new brew, manual page and automatic start is
// refused (they all begin on the display task, under the same lock, so none can slip in between).
inline std::atomic<bool> &update_hold() {
  static std::atomic<bool> h{false};
  return h;
}

}  // namespace xbp::gate
