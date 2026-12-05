// B2 (N5a): the panel's own settings and the Wi-Fi reconnect policy. Portable (host-tested).
//
// The settings are not secret. They live in the Native library directory (/xbpn/settings.txt, written safely). Wi-Fi
// credentials are never part of them: those are kept in NVS, namespace xbpn_net, and never logged.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

namespace xbp::cfg {

struct Settings {
  uint8_t lang = 0;          // 0 Arabic, 1 English
  uint8_t saver = 0;         // when idle (Rev 3): 0 the clock, 1 the screen off, 2 nothing
  uint8_t idle_min = 5;      // minutes without a touch before the saver (1..60)
  uint8_t off_after = 30;    // minutes on the clock before the screen goes off; 0 never
  uint8_t clock_style = 0;   // 0 digital, 1 with the day, 2 hands
  uint8_t clock_color = 0;   // one of six
  bool quiet_on = false;     // screen sleep hours: the screen stays off between quiet_from and quiet_to
  uint16_t quiet_from = 23 * 60, quiet_to = 6 * 60;  // minutes after midnight
  int16_t tz_min = 180;      // offset from UTC in minutes (Rev 3: Riyadh, UTC+3, no daylight saving)
};

std::string encode(const Settings &s);
// Unknown keys are ignored and bad values keep their defaults; false when the text is not a settings file at all.
bool decode(const char *text, size_t n, Settings &s);
// POSIX TZ for an offset east of UTC: 180 -> "<+03>-3", 330 -> "<+0530>-5:30", -300 -> "<-05>5".
void tz_posix(int tz_min, char *buf, size_t n);

// ---- Wi-Fi reconnect policy (no ESP-IDF here: the Wi-Fi service feeds it events and asks when to try again)
enum class WifiState : uint8_t { Off, NotSetUp, Connecting, Connected, Lost, Failed };
enum class WifiFail : uint8_t { None, WrongPassword, NotFound, Other };
enum class Cause : uint8_t { Auth, NotFound, Other, Requested };

class WifiPolicy {
 public:
  static constexpr int kTrialTries = 3;  // a network typed on the panel gets three tries before it is called failed
  // trial: credentials just typed, not yet saved (they are saved only once they connect).
  void begin(bool trial, int64_t now_ms);
  void off();                        // radio off / credentials forgotten: nothing is retried
  bool on_connected(int64_t now_ms);  // true: the trial credentials worked and should now be saved
  void on_disconnected(Cause c, int64_t now_ms);
  bool due(int64_t now_ms) const;    // time to ask the driver to connect again
  void tried(int64_t now_ms);        // a connect was issued
  WifiState state() const { return st_; }
  WifiFail fail() const { return fail_; }
  bool trial() const { return trial_; }
  uint32_t reconnects() const { return reconnects_; }
  int64_t next_try() const { return next_; }
  static uint32_t backoff_ms(int attempt);  // 1, 2, 5, 10, 30, then 60 s

 private:
  WifiState st_ = WifiState::NotSetUp;
  WifiFail fail_ = WifiFail::None;
  bool trial_ = false, was_up_ = false, waiting_ = false;
  int tries_ = 0, fails_ = 0, auth_ = 0, missing_ = 0;
  uint32_t reconnects_ = 0;
  int64_t next_ = 0;
};

}  // namespace xbp::cfg
