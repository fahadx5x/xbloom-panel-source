#include "xbp/machine_ctl.hpp"

#include <cstdio>

#include "xbp/recipe_check.hpp"

namespace xbp::machine {

const char *state_name(State s) {
  switch (s) {
    case State::Released: return "released";
    case State::Connecting: return "connecting";
    case State::Ready: return "ready";
    case State::Loading: return "loading";
    case State::Armed: return "armed";
    case State::Starting: return "starting";
    case State::Brewing: return "brewing";
    case State::Stopping: return "stopping";
    case State::Completed: return "completed";
    case State::Stopped: return "stopped";
    case State::Failed: return "failed";
    case State::Unknown: return "unknown";
  }
  return "?";
}
const char *result_name(Result r) {
  switch (r) {
    case Result::Ok: return "ok";
    case Result::Busy: return "busy";
    case Result::NotReady: return "not ready";
    case Result::Invalid: return "invalid recipe";
    case Result::Locked: return "locked until B02";
    case Result::LedgerFailed: return "ledger not written";
    case Result::LinkFailed: return "link failed";
  }
  return "?";
}

namespace {
std::string hex(uint32_t v) {
  char b[16];
  std::snprintf(b, sizeof b, "0x%02X", (unsigned)v);
  return b;
}
uint16_t code_of(const Bytes &f) { return f.size() >= 5 ? (uint16_t)(f[3] | (f[4] << 8)) : 0; }
}  // namespace

Controller::Controller(Link &link, Ledger &ledger, Caps caps, Timeouts t)
    : link_(link), ledger_(ledger), caps_(caps), to_(t) {}

void Controller::set(State s, int64_t, const std::string &why) {
  state_ = s;
  reason_ = why;
}
bool Controller::record(const char *action, int64_t now, const std::string &note) {
  LedgerEntry e;
  e.seq = ++seq_;
  e.t_ms = now;
  e.action = action;
  e.recipe = recipe_;
  e.state = state_;
  e.note = note;
  return ledger_.append(e);
}
bool Controller::send(const Bytes &f, uint16_t wait_code, int64_t now) {
  if (!link_.write(f)) return false;
  waiting_ = wait_code;
  deadline_ = now + to_.echo_ms;
  return true;
}
void Controller::unlatch() {
  if (latched_ && latch_) latched_ = !latch_->clear();  // not cleared: the next start restores Unknown (safe side)
  else latched_ = false;
}
bool Controller::restore(int64_t now) {
  std::string why;
  if (!latch_ || !latch_->load(why)) return false;
  latched_ = true;
  set(State::Unknown, now, "before the restart: " + why);
  record("result", now, "unknown restored after a restart");
  return true;
}
void Controller::fail(int64_t now, const std::string &why) {
  hold_ = false;
  unlatch();  // fail() is reached only when nothing ran (before Execute, a refused start, a confirmed quit)
  set(State::Failed, now, why);
  waiting_ = 0;
  deadline_ = 0;
  pending_load_ = false;
  record("result", now, "failed: " + why);
  link_.release();
  linked_ = false;
  asm_.reset();
}
void Controller::lost(int64_t now, const std::string &why) {
  hold_ = false;
  if (latch_) latched_ = latch_->set("unknown: " + why) || latched_;
  set(State::Unknown, now, why);
  waiting_ = 0;
  deadline_ = 0;
  record("result", now, "unknown: " + why);
}

Result Controller::load(const lib::Recipe &r, int64_t now) {
  switch (state_) {
    case State::Connecting:
    case State::Loading:
    case State::Armed:
    case State::Starting:
    case State::Brewing:
    case State::Stopping:
    case State::Unknown:
      return Result::Busy;  // one brew at a time; Unknown first needs an end or the user's acknowledgement
    default:
      break;
  }
  if (lib::check(r) != lib::Problem::None) return Result::Invalid;
  if (lib::is_water_only(r) && !caps_.water_only) return Result::Locked;
  recipe_ = r.id;
  water_ok_ = false, water_ml_ = 0, last_rise_ = -1;
  plan_ = plan_load(r);
  pour_ = -1;
  activity_ = 0;
  next_ = 0;
  if (!record("load", now, "frames " + std::to_string(plan_.frames.size()))) return Result::LedgerFailed;
  if (linked_) {
    set(State::Loading, now);
    next_load_frame(now);
    return Result::Ok;
  }
  if (!link_.open()) {
    fail(now, "link could not be opened");
    return Result::LinkFailed;
  }
  pending_load_ = true;
  set(State::Connecting, now);
  deadline_ = now + to_.connect_ms;
  return Result::Ok;
}

void Controller::next_load_frame(int64_t now) {
  if (state_ != State::Loading) return;
  if (next_ >= plan_.frames.size()) {
    waiting_ = 0;
    deadline_ = 0;  // Armed holds the link until start or stop
    set(State::Armed, now);
    record("result", now, "armed");
    return;
  }
  const Bytes &f = plan_.frames[next_];
  if (!send(f, code_of(f), now)) fail(now, "write failed while loading");
}

Result Controller::start(int64_t now) {
  if (load_only_) {  // the load-only test: no Execute, ever
    record("start", now, "not sent: load-only test");
    return Result::Locked;
  }
  if (state_ != State::Armed) return state_ == State::Brewing || state_ == State::Starting ? Result::Busy : Result::NotReady;
  if (latch_ && !latch_->set("pending recipe start")) return Result::LedgerFailed;  // the latch first, or nothing
  latched_ = latch_ != nullptr;
  if (!record("start", now, "execute")) return unlatch(), Result::LedgerFailed;  // never send what is not recorded
  ++executes_;
  if (!send(frame(code::Execute), code::Execute, now)) {
    fail(now, "start not written");
    return Result::LinkFailed;
  }
  set(State::Starting, now);
  return Result::Ok;
}

void Controller::begin_stop(int64_t now) {
  pending_stop_ = false;
  if (!send(frame(code::Stop), code::Stop, now)) {
    lost(now, "stop could not be written");
    return;
  }
  set(State::Stopping, now);
}

Result Controller::stop(int64_t now) {
  switch (state_) {
    case State::Connecting:
      if (pending_stop_) return Result::Ok;  // already on its way
      if (!record("stop", now, "cancel before connect")) return Result::LedgerFailed;
      pending_load_ = false;
      link_.release();
      linked_ = false;
      deadline_ = 0;
      set(State::Released, now);
      return Result::Ok;
    case State::Loading:
    case State::Armed:  // not started: drop the loaded recipe
      if (load_only_) {  // no 8017 in the load-only test: let the link go; the owner cancels on the machine
        record("quit", now, "not sent: load-only test; the machine keeps the recipe until its own button");
        waiting_ = 0;
        deadline_ = 0;
        hold_ = false;
        link_.release();
        linked_ = false;
        asm_.reset();
        set(State::Released, now);
        return Result::Ok;
      }
      if (!record("quit", now, "quit recipe")) return Result::LedgerFailed;
      quit_ = true;
      if (!send(frame(code::QuitRecipe), code::QuitRecipe, now)) {
        fail(now, "quit not written");
        return Result::LinkFailed;
      }
      set(State::Stopping, now);
      return Result::Ok;
    case State::Stopping:  // one stop (or quit) on the wire per run; the repeat gets its own ledger line, no frame
      record("stop", now, "repeat: already stopping");
      return Result::Ok;
    case State::Starting:
    case State::Brewing:
    case State::Unknown:
      if (pending_stop_) {  // the first stop is waiting for the link
        record("stop", now, "repeat: waiting for the link");
        return Result::Ok;
      }
      if (!record("stop", now, linked_ ? "stop" : "stop after reconnect")) return Result::LedgerFailed;
      quit_ = false;
      if (linked_) {
        begin_stop(now);
        return Result::Ok;
      }
      if (!link_.open()) return Result::LinkFailed;
      pending_stop_ = true;
      deadline_ = now + to_.connect_ms;
      return Result::Ok;
    default:
      return Result::NotReady;
  }
}

Result Controller::pause(int64_t) { return Result::Locked; }  // until caps_.pause_resume is proven (B02)

void Controller::acknowledge_unknown(int64_t now) {
  if (state_ != State::Unknown) return;
  record("result", now, "acknowledged by the user");
  unlatch();
  pending_stop_ = false;
  deadline_ = 0;
  link_.release();
  linked_ = false;
  set(State::Released, now);
}

void Controller::link_failed(int64_t now, const std::string &why) {
  if (state_ == State::Connecting && !pending_stop_) {
    pending_load_ = false;
    linked_ = false;
    return fail(now, why);
  }
  on_link(false, now);
}

void Controller::on_link(bool up, int64_t now) {
  if (up) {
    linked_ = true;
    last_heard_ = now;
    asm_.reset();
    if (pending_stop_) {
      begin_stop(now);
    } else if (state_ == State::Connecting && pending_load_) {
      pending_load_ = false;
      set(State::Loading, now);
      next_load_frame(now);
    } else if (state_ == State::Connecting) {
      set(State::Ready, now);
    }
    return;
  }
  const bool was = linked_;
  linked_ = false;
  asm_.reset();
  switch (state_) {
    case State::Connecting:
      if (pending_stop_) break;  // still Unknown underneath; the connect deadline decides
      fail(now, "link lost while connecting");
      break;
    case State::Loading:
    case State::Armed:
      fail(now, "link lost before the start (nothing started)");
      break;
    case State::Starting:
    case State::Brewing:
    case State::Stopping:
      if (quit_ && state_ == State::Stopping) {
        fail(now, "link lost while quitting (nothing started)");
      } else {
        lost(now, "link lost after the start");
      }
      break;
    case State::Ready:
    case State::Completed:
    case State::Stopped:
      set(State::Released, now);
      deadline_ = 0;
      break;
    default:
      break;
  }
  (void)was;
}

void Controller::on_notify(const uint8_t *d, size_t n, int64_t now) {
  asm_.feed(d, n, [&](const Frame &f) { on_frame(f, now); });
}

void Controller::on_frame(const Frame &f, int64_t now) {
  if (f.dir != kFromMachine) return;
  last_heard_ = now;
  if (waiting_ && f.code == waiting_) {  // the echo of what was sent
    const uint32_t r = refusal(f);
    const char *why = refusal_text(r);
    waiting_ = 0;
    switch (state_) {
      case State::Loading:
        if (r) return fail(now, why);
        ++next_;
        if (f.code == code::Handshake) {  // let the machine wake to Home before the recipe frames
          hold_ = true, hold_until_ = now + 5000, hold_send_ = 0;
          return;
        }
        return next_load_frame(now);
      case State::Starting:
        if (r) return fail(now, std::string("start refused: ") + why);  // refused: nothing started
        deadline_ = now + to_.start_ms;
        record("result", now, "echo:8002");
        return;
      case State::Stopping:
        if (quit_) {
          quit_ = false;
          if (r) return fail(now, std::string("quit refused: ") + why);
          set(State::Ready, now);
          deadline_ = now + to_.release_ms;
          record("result", now, "quit confirmed");
          return;
        }
        if (r) return lost(now, std::string("stop refused: ") + why);
        deadline_ = now + to_.stop_ms;
        return;
      default:
        return;
    }
  }
  // Audit P0 batch 2: the end evidence follows docs/BLE_PROTOCOL.md "Recipe end evidence". An end counts only after
  // the run was seen (Brewing) or after a confirmed stop; in Unknown, idle and ends are recorded but reopen nothing.
  auto end = [&](State s, const std::string &note) {
    unlatch();  // a confirmed end
    set(s, now);
    deadline_ = now + to_.release_ms;
    record("result", now, note);
  };
  auto evidence = [&](const std::string &note) {
    record("result", now, std::string("evidence only (") + state_name(state_) + "): " + note);
  };
  switch (f.code) {
    case code::Activity: {
      const uint32_t prev = activity_;
      activity_ = f.u32();
      // Home (1) or Auto (65, the machine's Auto mode: seen as the idle state after the handshake in the first brew)
      if (hold_ && (activity_ == kActivityHome || activity_ == 0x41) && !hold_send_) hold_send_ = now + 500;
      const bool started = activity_started(activity_), finished = activity_finished(activity_);
      const bool idle_or_end = finished || activity_ == kActivityHome, news = activity_ != prev;
      const std::string note = "activity:" + hex(activity_);
      switch (state_) {
        case State::Starting:
        case State::Unknown:
          if (started && !waiting_) {
            set(State::Brewing, now);
            deadline_ = now + to_.brew_silence_ms;
            record("result", now, note);
          } else if (idle_or_end && news) {
            evidence(note);
          }
          return;
        case State::Brewing:
          if (finished) return end(State::Completed, note);  // 0x24, or 0x41 after the run was seen
          deadline_ = now + to_.brew_silence_ms;
          return;
        case State::Stopping:
          if (quit_ || !idle_or_end) return;
          if (!waiting_) return end(State::Stopped, note);  // the stop was echoed and the machine is idle
          if (news) evidence(note);                         // the stop's own echo comes first
          return;
        default:
          return;
      }
    }
    case code::Water:  // the page's picture: pouring while it rises (no rule depends on it)
      if (f.payload.size() >= 4) {
        const float ml = f.f32() / 1000.f;
        if (water_ok_ && ml > water_ml_ + 0.05f) last_rise_ = now;
        water_ml_ = ml, water_ok_ = true;
      }
      return;
    case code::PourIndex:  // shown on the brew page; also proof the machine is still talking
      pour_ = (int)f.u32();
      if (state_ == State::Brewing) deadline_ = now + to_.brew_silence_ms;
      return;
    case code::Enjoy:
      if (state_ == State::Brewing) end(State::Completed, "notify:40512");
      else if (state_ == State::Starting || state_ == State::Unknown) evidence("notify:40512");
      return;
    case code::Abandoned:
      if ((state_ == State::Stopping && !quit_) || state_ == State::Brewing || state_ == State::Starting)
        end(State::Stopped, "notify:40513");
      else if (state_ == State::Unknown) evidence("notify:40513");
      return;
    default:
      if (const char *fault = fault_text(f.code)) {
        reason_ = fault;
        record("result", now, std::string("fault: ") + fault);
      }
      if (state_ == State::Brewing) deadline_ = now + to_.brew_silence_ms;
      return;
  }
}

void Controller::tick(int64_t now) {
  if (hold_ && state_ == State::Loading && ((hold_send_ && now >= hold_send_) || now > hold_until_)) {
    hold_ = false;
    next_load_frame(now);
    return;
  }
  if (!deadline_ || now < deadline_) return;
  deadline_ = 0;
  switch (state_) {
    case State::Connecting:
      return fail(now, "machine not found");
    case State::Loading:
      if (hold_) return;  // waiting for Home (bounded by hold_until_)
      return fail(now, "no reply from the machine while loading");
    case State::Starting:
      return lost(now, waiting_ ? "no reply to the start" : "the machine did not report brewing");
    case State::Brewing:
      return lost(now, "no word from the machine while brewing");
    case State::Stopping:
      if (quit_) {
        quit_ = false;
        return fail(now, "no reply to the quit (nothing started)");
      }
      return lost(now, "stop not confirmed");
    case State::Unknown:
      if (pending_stop_) {
        pending_stop_ = false;
        reason_ = "could not reach the machine to stop it";
        link_.release();
      }
      return;
    case State::Ready:
    case State::Completed:
    case State::Stopped:
      link_.release();
      linked_ = false;
      asm_.reset();
      return set(State::Released, now);
    default:
      return;
  }
}

}  // namespace xbp::machine
