// ADR-031: a water-only recipe on the FreeSolo Brewer (see water_run.hpp for the rules).
#include "xbp/water_run.hpp"

#include <algorithm>

#include "xbp/recipe_check.hpp"

namespace xbp::machine {
namespace {
const char *why_of(Result r) { return r == Result::LedgerFailed ? "ledger not written" : result_name(r); }
}  // namespace

WaterRun::WaterRun(Link &link, Ledger &ledger, Latch &latch, Timeouts t) : s_(link, ledger, latch, t) {}

const char *WaterRun::check(const lib::Recipe &r) {
  if (!lib::is_water_only(r)) return "not a water-only recipe";
  if (lib::check(r) != lib::Problem::None) return "invalid recipe";
  for (const lib::Pour &p : r.pours)
    if (p.volume_dml < 300) return "each water pour needs 30 ml or more";
  return nullptr;
}

BrewParams WaterRun::params(const lib::Pour &p) {
  BrewParams b;
  b.volume_ml = p.volume_dml / 10.f;
  const float t = p.temp_dc / 10.f;
  b.temp_c = t < 39.f ? 39.f : t > 96.f ? 96.f : t;  // the Brewer page's ends: room and boiling
  b.flow_ml_s = p.flow_d / 10.f;
  b.pattern = pattern_wire(p.pattern);
  return b;
}

bool WaterRun::active() const {
  switch (state_) {
    case State::Connecting:
    case State::Loading:
    case State::Armed:
    case State::Starting:
    case State::Brewing:
    case State::Stopping:
    case State::Unknown: return true;
    default: return s_.state() == MState::Unknown;
  }
}

Result WaterRun::load(const lib::Recipe &r, int64_t now) {
  if (active()) return Result::Busy;
  if (const char *why = check(r)) {
    reason_ = why;
    return Result::Invalid;
  }
  id_ = r.id;
  pours_.clear(), pause_ms_.clear();
  for (const lib::Pour &p : r.pours) pours_.push_back(params(p)), pause_ms_.push_back(p.pause_s * 1000);
  k_ = -1, started_ = stop_asked_ = false, done_at_ = home_at_ = -1, poured_ = 0;
  reason_.clear();
  const Result x = s_.open(Module::Brewer, 36, 90, now);  // the grinder values are not used by the Brewer
  if (x != Result::Ok) {
    state_ = State::Failed, reason_ = s_.reason().empty() ? why_of(x) : s_.reason();
    return x;
  }
  state_ = State::Connecting;
  return Result::Ok;
}

Result WaterRun::start(int64_t now) {
  if (state_ != State::Armed || started_) return Result::NotReady;
  started_ = true, k_ = 0;
  const Result x = s_.pour(pours_[0], now);
  if (x != Result::Ok) return end(State::Failed, now, why_of(x)), x;
  state_ = State::Starting;
  return Result::Ok;
}

Result WaterRun::stop(int64_t now) {
  switch (state_) {
    case State::Connecting:
    case State::Loading:
    case State::Armed:  // no water yet: let the link go, nothing to write
      s_.close(now);
      state_ = State::Released, reason_.clear();
      return Result::Ok;
    case State::Starting:
    case State::Brewing:
      stop_asked_ = true;
      if (s_.state() == MState::Pouring) {
        const Result x = s_.stop(now);  // 4507, once
        if (x != Result::Ok) return stop_asked_ = false, x;
        state_ = State::Stopping;
        return Result::Ok;
      }
      if (s_.state() == MState::Working) {  // the pour is on its way: the stop follows its echo (sync)
        state_ = State::Stopping;
        return Result::Ok;
      }
      end(State::Stopped, now);  // between pours: nothing runs, no next pour
      return Result::Ok;
    case State::Stopping: return Result::Ok;
    case State::Unknown:
      stop_asked_ = true;
      return s_.stop(now);  // 4507 once if the link is still up
    default: return Result::NotReady;
  }
}

void WaterRun::acknowledge_unknown(int64_t now) {
  if (state_ != State::Unknown && s_.state() != MState::Unknown) return;
  s_.acknowledge(now);
  s_.close(now);
  state_ = State::Released, reason_.clear();
  started_ = stop_asked_ = false;
}

void WaterRun::end(State s, int64_t now, const std::string &why) {
  state_ = s;
  if (!why.empty()) reason_ = why;
  if (s_.state() != MState::Unknown) s_.close(now);  // after Done: release only (the machine is home by itself)
}

void WaterRun::sync(int64_t now) {
  if (state_ == State::Released || state_ == State::Completed || state_ == State::Stopped || state_ == State::Failed)
    return;  // nothing follows an end
  const MState m = s_.state();
  if (m == MState::Unknown) {
    if (state_ != State::Unknown) state_ = State::Unknown, reason_ = s_.reason();
    return;
  }
  if (state_ == State::Unknown) {  // sticks: only a confirmed stop ends it here; else the owner's acknowledgement
    if (stop_asked_ && m == MState::Ready) end(State::Stopped, now);
    return;
  }
  if (m == MState::Failed) {
    std::string why = s_.reason();
    if (k_ > 0) why = "pour " + std::to_string(k_ + 1) + ": " + why;
    end(State::Failed, now, why);
    return;
  }
  if (!started_) {
    if (m == MState::Connecting) state_ = State::Connecting;
    else if (m == MState::Working) state_ = State::Loading;
    else if (m == MState::Ready) state_ = State::Armed;  // linked, the machine at home: nothing is on it yet
    return;
  }
  switch (m) {
    case MState::Working: state_ = stop_asked_ ? State::Stopping : k_ == 0 ? State::Starting : State::Brewing; break;
    case MState::Pouring:
      if (stop_asked_ && state_ == State::Stopping) {  // asked while the pour was on its way: 4507 once, now
        if (s_.stop(now) != Result::Ok) stop_asked_ = false, state_ = State::Brewing, reason_ = "stop not sent";
      } else {
        state_ = State::Brewing;
      }
      break;
    case MState::Stopping: state_ = State::Stopping; break;
    case MState::Ready:
      if (stop_asked_) {
        end(State::Stopped, now);  // the stop confirmed (or the pour ended under it)
        break;
      }
      if (s_.done()) {
        if (done_at_ < 0) done_at_ = now, poured_ += pours_[k_].volume_ml;
        if (k_ + 1 >= (int)pours_.size()) {
          end(State::Completed, now);
          break;
        }
        if (home_at_ < 0 && s_.activity() == kActivityHome) home_at_ = now;
        state_ = State::Brewing;
      }
      break;
    default: break;
  }
}

void WaterRun::next_pour(int64_t now) {
  ++k_;
  done_at_ = home_at_ = -1;
  const Result x = s_.pour(pours_[k_], now);  // once; a failure is never retried
  if (x != Result::Ok) end(State::Failed, now, "pour " + std::to_string(k_ + 1) + ": " + why_of(x));
}

void WaterRun::tick(int64_t now) {
  s_.tick(now);
  sync(now);
  if (state_ != State::Brewing || stop_asked_ || done_at_ < 0 || s_.state() != MState::Ready || !s_.done()) return;
  if (k_ + 1 >= (int)pours_.size()) return;
  const int64_t home_ok = home_at_ >= 0 ? home_at_ + 500 : done_at_ + 5000;  // as after the handshake
  if (now >= std::max(home_ok, done_at_ + pause_ms_[k_])) next_pour(now);
}

float WaterRun::water_ml() const {
  const bool current = started_ && done_at_ < 0 && s_.water_ok();
  return poured_ + (current ? s_.water_ml() : 0.f);
}

}  // namespace xbp::machine
