#include "xbp/settings.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace xbp::cfg {

namespace {
constexpr const char *kHeader = "xbpn-settings 1";

bool num(const std::string &v, long lo, long hi, long &out) {
  if (v.empty() || v.size() > 6) return false;
  char *end = nullptr;
  const long x = strtol(v.c_str(), &end, 10);
  if (*end || x < lo || x > hi) return false;
  out = x;
  return true;
}
}  // namespace

std::string encode(const Settings &s) {
  char b[256];
  snprintf(b, sizeof b,
           "%s\nlang=%s\nsaver=%u\nidle=%u\noff_after=%u\nclock_style=%u\nclock_color=%u\nquiet=%d\nquiet_from=%u\n"
           "quiet_to=%u\ntz=%d\n",
           kHeader, s.lang ? "en" : "ar", (unsigned)s.saver, (unsigned)s.idle_min, (unsigned)s.off_after,
           (unsigned)s.clock_style, (unsigned)s.clock_color, s.quiet_on ? 1 : 0, (unsigned)s.quiet_from,
           (unsigned)s.quiet_to, (int)s.tz_min);
  return b;
}

bool decode(const char *text, size_t n, Settings &s) {
  const std::string t(text, n);
  if (t.compare(0, strlen(kHeader), kHeader) != 0) return false;
  size_t at = 0;
  while (at < t.size()) {
    size_t eol = t.find('\n', at);
    if (eol == std::string::npos) eol = t.size();
    const std::string line = t.substr(at, eol - at);
    at = eol + 1;
    const size_t eq = line.find('=');
    if (eq == std::string::npos) continue;
    const std::string k = line.substr(0, eq), v = line.substr(eq + 1);
    long x;
    if (k == "lang") {
      if (v == "ar") s.lang = 0;
      else if (v == "en") s.lang = 1;
    } else if (k == "saver" && num(v, 0, 4, x)) s.saver = (uint8_t)(x == 3 ? 1 : x == 4 ? 2 : x > 2 ? 0 : x);
    else if (k == "off_after" && (v == "0" || v == "15" || v == "30" || v == "60")) s.off_after = (uint8_t)atoi(v.c_str());
    else if (k == "clock_style" && num(v, 0, 2, x)) s.clock_style = (uint8_t)x;
    else if (k == "clock_color" && num(v, 0, 5, x)) s.clock_color = (uint8_t)x;
    else if (k == "idle" && num(v, 1, 60, x)) s.idle_min = (uint8_t)x;
    else if (k == "quiet" && num(v, 0, 1, x)) s.quiet_on = x == 1;
    else if (k == "quiet_from" && num(v, 0, 1439, x)) s.quiet_from = (uint16_t)x;
    else if (k == "quiet_to" && num(v, 0, 1439, x)) s.quiet_to = (uint16_t)x;
    else if (k == "tz" && num(v, -720, 840, x)) s.tz_min = (int16_t)x;
  }
  return true;
}

void tz_posix(int tz_min, char *buf, size_t n) {
  const char sign = tz_min >= 0 ? '+' : '-';
  const int a = tz_min >= 0 ? tz_min : -tz_min, h = a / 60, m = a % 60;
  // POSIX counts the other way: "<+03>-3" is three hours east of UTC
  if (m) snprintf(buf, n, "<%c%02d%02d>%s%d:%02d", sign, h, m, tz_min >= 0 ? "-" : "", h, m);
  else snprintf(buf, n, "<%c%02d>%s%d", sign, h, tz_min >= 0 ? "-" : "", h);
}

// ---- WifiPolicy
uint32_t WifiPolicy::backoff_ms(int attempt) {
  static const uint32_t k[] = {1000, 2000, 5000, 10000, 30000};
  return attempt < 0 ? k[0] : attempt < 5 ? k[attempt] : 60000;
}
void WifiPolicy::begin(bool trial, int64_t now_ms) {
  trial_ = trial;
  st_ = WifiState::Connecting;
  fail_ = WifiFail::None;
  was_up_ = false;
  tries_ = fails_ = auth_ = missing_ = 0;
  waiting_ = false;
  next_ = now_ms;  // at once
}
void WifiPolicy::off() {
  st_ = WifiState::NotSetUp;
  trial_ = waiting_ = false;
  tries_ = 0;
}
bool WifiPolicy::on_connected(int64_t) {
  const bool save = trial_;
  if (was_up_) ++reconnects_;
  st_ = WifiState::Connected;
  fail_ = WifiFail::None;
  trial_ = waiting_ = false;
  was_up_ = true;
  tries_ = fails_ = auth_ = missing_ = 0;
  return save;
}
void WifiPolicy::on_disconnected(Cause c, int64_t now_ms) {
  if (st_ == WifiState::NotSetUp || st_ == WifiState::Off || st_ == WifiState::Failed) return;
  if (c == Cause::Requested) return;  // our own disconnect (forget, off)
  if (c == Cause::Auth) ++auth_;
  else if (c == Cause::NotFound) ++missing_;
  if (trial_ && tries_ >= kTrialTries) {  // typed credentials that never worked: say why, keep nothing
    st_ = WifiState::Failed;
    fail_ = auth_ ? WifiFail::WrongPassword : missing_ ? WifiFail::NotFound : WifiFail::Other;
    waiting_ = false;
    return;
  }
  st_ = was_up_ ? WifiState::Lost : WifiState::Connecting;
  waiting_ = true;
  next_ = now_ms + (int64_t)backoff_ms(fails_++);
}
bool WifiPolicy::due(int64_t now_ms) const {
  if (st_ != WifiState::Connecting && st_ != WifiState::Lost) return false;
  return (tries_ == 0 && !waiting_) || (waiting_ && now_ms >= next_);
}
void WifiPolicy::tried(int64_t) {
  ++tries_;
  waiting_ = false;
}

}  // namespace xbp::cfg
