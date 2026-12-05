// B02 FreeSolo: the manual pages' session (see manual.hpp for the rules).
#include "xbp/manual.hpp"

#include <cstdio>
#include <cstring>

namespace xbp::machine {
namespace {
enum Job : uint8_t { JNone, JOpen, JTare, JPour, JStop, JQuit, JGrind, JSet };
uint32_t bits(float v) {
  uint32_t u;
  std::memcpy(&u, &v, 4);
  return u;
}
bool brewing(uint32_t a) { return a == 16 || a == 30 || a == 35; }
constexpr uint32_t kGrinding = 34, kDone = 36, kGrindEnd = 16;
constexpr uint16_t kGrinderStopped = 40507;
constexpr int64_t kSilenceMs = 10000;  // the machine streams the weight at ~10 Hz while linked
}  // namespace

const char *mstate_name(MState s) {
  switch (s) {
    case MState::Off: return "off";
    case MState::Connecting: return "connecting";
    case MState::Working: return "working";
    case MState::Ready: return "ready";
    case MState::Pouring: return "pouring";
    case MState::Grinding: return "grinding";
    case MState::Stopping: return "stopping";
    case MState::Failed: return "failed";
    case MState::Unknown: return "unknown";
  }
  return "?";
}

uint8_t pattern_wire(int p) { return p == 1 ? 0 : p == 3 ? 1 : 2; }
float temp_wire(float c) { return c <= 39.f ? 20.f : c >= 96.f ? 98.f : c; }
Bytes frame_brewer_enter(const BrewParams &p) { return frame_u32(8007, {p.pattern, bits(temp_wire(p.temp_c) * 10.f)}); }
Bytes frame_brewer_pour(const BrewParams &p) {
  const float t = temp_wire(p.temp_c);
  return frame_u32(4506, {bits(p.flow_ml_s * 10.f), bits(p.volume_ml * 10.f), bits(t * 10.f), 0, p.pattern});
}

ManualSession::ManualSession(Link &link, Ledger &ledger, Latch &latch, Timeouts t)
    : link_(link), ledger_(ledger), latch_(latch), to_(t) {}

void ManualSession::unlatch() {
  run_ = Module::None;
  if (!latched_) return;
  latched_ = !latch_.clear();  // not cleared: the next start restores Unknown (the safe side)
}

bool ManualSession::record(const char *action, int64_t now, const std::string &note) {
  LedgerEntry e;
  e.seq = ++seq_;
  e.t_ms = now;
  e.action = action;
  e.state = State::Ready;
  e.note = note;
  return ledger_.append(e);
}

Result ManualSession::open(Module m, int grind_size, int rpm, int64_t now) {
  if (m == Module::None) return Result::Invalid;
  if (state_ != MState::Off && state_ != MState::Failed) return Result::Busy;
  if (m == Module::Grinder && (grind_size < 1 || grind_size > 80 || rpm < 60 || rpm > 120)) return Result::Invalid;
  module_ = m, grind_size_ = grind_size, rpm_ = rpm;
  enter_sent_ = false;
  reason_.clear();
  weight_ok_ = water_ok_ = done_ = entered_ = closing_ = pour_asked_ = false;
  weight_g_ = water_ml_ = 0, activity_ = 0, pour_t0_ = pour_t1_ = -1;
  weight_alt_ok_ = start_w_ok_ = false, weight_alt_g_ = water_raw_ = start_w_ = 0;
  asm_.reset();
  qn_ = qi_ = 0;
  q_[qn_++] = {frame_u32(code::Handshake, {185, 1}), code::Handshake, 0, false};
  if (m == Module::Scale) q_[qn_++] = {frame(8003), 8003, 4, false};
  if (m == Module::Grinder) q_[qn_++] = {frame_u32(8006, {(uint32_t)grind_size, (uint32_t)rpm}), 8006, 2, false};
  job_ = JOpen;
  if (!link_.open()) {
    state_ = MState::Failed, reason_ = "link failed";
    return Result::LinkFailed;
  }
  state_ = MState::Connecting;
  deadline_ = now + to_.connect_ms;
  return Result::Ok;
}

Result ManualSession::tare(int64_t now) {
  if (module_ != Module::Scale) return Result::Invalid;
  if (state_ != MState::Ready) return Result::NotReady;
  qn_ = qi_ = 0;
  q_[qn_++] = {frame(8500), 8500, 0, false};
  job_ = JTare;
  begin(now);
  return Result::Ok;
}

Result ManualSession::pour(const BrewParams &p, int64_t now) {
  if (module_ != Module::Brewer) return Result::Invalid;
  if (state_ != MState::Ready) return Result::NotReady;
  if (p.volume_ml < 30 || p.volume_ml > 500 || p.temp_c < 39 || p.temp_c > 96 || p.flow_ml_s < 3.0f ||
      p.flow_ml_s > 3.5f || p.pattern > 2)
    return Result::Invalid;
  char note[64];
  snprintf(note, sizeof note, "manual pour %.0f ml %.0f C flow %.1f pattern %u", p.volume_ml, p.temp_c, p.flow_ml_s,
           (unsigned)p.pattern);
  if (!latch_.set(std::string("pending ") + note)) return Result::LedgerFailed;  // the lock first, or nothing goes
  latched_ = true, run_ = Module::Brewer;
  if (!record("pour", now, note)) return unlatch(), Result::LedgerFailed;
  ++pours_;
  qn_ = qi_ = 0;
  q_[qn_++] = {frame_brewer_enter(p), 8007, 3, false};
  q_[qn_++] = {frame_brewer_pour(p), 4506, 35, true};
  done_ = false, water_ok_ = false, water_ml_ = 0, water_raw_ = 0, pour_t0_ = pour_t1_ = -1;
  start_w_ok_ = weight_ok_, start_w_ = weight_g_;
  pour_asked_ = true;
  job_ = JPour;
  begin(now);
  return Result::Ok;
}

Result ManualSession::grind(uint32_t limit_ms, int64_t now) {
  if (module_ != Module::Grinder) return Result::Invalid;
  if (state_ != MState::Ready) return Result::NotReady;
  if (limit_ms < 1000 || limit_ms > 120000) return Result::Invalid;
  char note[64];
  snprintf(note, sizeof note, "manual grind size %d rpm %d limit %u ms", grind_size_, rpm_, (unsigned)limit_ms);
  if (!latch_.set(std::string("pending ") + note)) return Result::LedgerFailed;  // the lock first, or nothing goes
  latched_ = true, run_ = Module::Grinder;
  if (!record("grind", now, note)) return unlatch(), Result::LedgerFailed;
  grind_limit_ms_ = limit_ms;
  auto_stopped_ = false;
  pour_t0_ = pour_t1_ = -1;
  qn_ = qi_ = 0;
  q_[qn_++] = {frame_u32(3500, {1000, (uint32_t)grind_size_, (uint32_t)rpm_}), 3500, kGrinding, true};
  job_ = JGrind;
  begin(now);
  return Result::Ok;
}

Result ManualSession::set_grinder(int grind_size, int rpm, int64_t now) {
  if (module_ != Module::Grinder) return Result::Invalid;
  if (grind_size < 1 || grind_size > 80 || rpm < 60 || rpm > 120) return Result::Invalid;
  if (state_ != MState::Ready) return Result::NotReady;
  if (grind_size == grind_size_ && rpm == rpm_) return Result::Ok;
  grind_size_ = grind_size, rpm_ = rpm;
  qn_ = qi_ = 0;
  q_[qn_++] = {frame_u32(8006, {(uint32_t)grind_size, (uint32_t)rpm}), 8006, 0, false};
  job_ = JSet;
  begin(now);
  return Result::Ok;
}

Result ManualSession::stop(int64_t now) {
  if (module_ != Module::Brewer && module_ != Module::Grinder) return Result::Invalid;
  const MState run = module_ == Module::Brewer ? MState::Pouring : MState::Grinding;
  if (state_ != run && state_ != MState::Unknown) return Result::NotReady;
  if (!linked_) return Result::NotReady;
  const uint16_t c = module_ == Module::Brewer ? 4507 : 3505;
  char note[32];
  snprintf(note, sizeof note, "manual stop %u", (unsigned)c);
  if (!record("stop", now, note)) return Result::LedgerFailed;
  qn_ = qi_ = 0;
  q_[qn_++] = {frame(c), c, module_ == Module::Brewer ? 1u : 0u, true};
  job_ = JStop;
  state_ = MState::Stopping;
  write_next(now);
  return Result::Ok;
}

void ManualSession::close(int64_t now) {
  const bool calm = state_ == MState::Ready || state_ == MState::Working;
  if (calm && linked_ && (entered_ || enter_sent_) && job_ != JPour && job_ != JGrind && job_ != JStop) {
    waiting_ = false, hold_ = false;
    const uint16_t q = module_ == Module::Scale ? 8014 : module_ == Module::Grinder ? 8012 : 8013;
    qn_ = qi_ = 0;
    q_[qn_++] = {frame(q), q, 1, false};
    job_ = JQuit;
    closing_ = true;
    begin(now);
    return;
  }
  release(now);  // nothing entered, connecting, pouring or unknown: nothing is written
  // Unknown outlives the page (audit P0, Native): the machine may still pour or grind, so leaving does not clear it.
  if (state_ != MState::Failed && state_ != MState::Unknown) state_ = MState::Off;
}

void ManualSession::acknowledge(int64_t now) {
  if (state_ != MState::Unknown) return;
  reason_.clear();
  state_ = linked_ ? MState::Ready : MState::Off;
  unlatch();  // the owner checked the machine
  (void)now;
}

void ManualSession::boot() {
  std::string why;
  if (state_ != MState::Off || !latch_.load(why)) return;
  latched_ = true;
  module_ = Module::None, run_ = Module::None;
  reason_ = "before restart: " + (why.empty() ? std::string("?") : why);
  state_ = MState::Unknown;
}

void ManualSession::begin(int64_t now) {
  state_ = MState::Working;
  write_next(now);
}

void ManualSession::write_next(int64_t now) {
  if (qi_ >= qn_) return;
  cur_ = q_[qi_++];
  if (!link_.write(cur_.frame)) {
    if (cur_.water) unknown(now, "write failed");
    else fail(now, "write failed");
    return;
  }
  ++sent_;
  if (cur_.want == 8003 || cur_.want == 8006 || cur_.want == 8007) enter_sent_ = true;
  if (cur_.want == 8014 || cur_.want == 8012 || cur_.want == 8013) enter_sent_ = false;
  waiting_ = true;
  deadline_ = now + to_.echo_ms;
}

void ManualSession::confirmed(int64_t now) {
  waiting_ = false;
  if (cur_.want == code::Handshake) {  // let the machine wake up to Home first
    hold_ = true;
    hold_until_ = now + 5000;
    hold_send_ = 0;
    return;
  }
  if (qi_ < qn_) return write_next(now);
  finish(now);
}

void ManualSession::finish(int64_t now) {
  switch (job_) {
    case JOpen:
      entered_ = module_ != Module::Brewer;
      state_ = MState::Ready;
      break;
    case JTare: state_ = MState::Ready; break;
    case JPour:
      entered_ = true;
      state_ = MState::Pouring;
      pour_t0_ = now;
      break;
    case JStop:
      state_ = MState::Ready;
      if (pour_t0_ >= 0 && pour_t1_ < 0) pour_t1_ = now;
      unlatch();  // a confirmed stop
      break;
    case JGrind:
      state_ = MState::Grinding;
      pour_t0_ = now;
      break;
    case JSet: state_ = MState::Ready; break;
    case JQuit:
      entered_ = false;
      release(now);
      state_ = MState::Off;
      break;
    default: state_ = MState::Ready; break;
  }
  job_ = JNone;
}

void ManualSession::on_link(bool up, int64_t now) {
  if (up) {
    if (state_ != MState::Connecting) return;
    linked_ = true;
    last_heard_ = now;
    begin(now);
    return;
  }
  const bool was = linked_;
  linked_ = false;
  if (!was && state_ != MState::Connecting) return;
  if (state_ == MState::Pouring || state_ == MState::Grinding || state_ == MState::Stopping || (waiting_ && cur_.water)) {
    unknown(now, "link lost");
  } else if (closing_ || state_ == MState::Off) {
    state_ = MState::Off;
  } else if (state_ != MState::Failed && state_ != MState::Unknown) {
    fail(now, "link lost");
  }
}

void ManualSession::on_notify(const uint8_t *d, size_t n, int64_t now) {
  asm_.feed(d, n, [&](const Frame &f) { on_frame(f, now); });
}

void ManualSession::on_frame(const Frame &f, int64_t now) {
  if (f.dir != kFromMachine) return;
  last_heard_ = now;  // only a whole frame from the machine (length and CRC checked) counts as hearing it (audit P0)
  if (f.code == code::Weight && f.payload.size() >= 4) weight_g_ = f.f32(0), weight_ok_ = true;
  if (f.code == code::Water && f.payload.size() >= 4)
    water_raw_ = f.f32(0), water_ml_ = water_raw_ / 1000.f, water_ok_ = true;
  if (f.code == code::WeightAlt && f.payload.size() >= 4) weight_alt_g_ = f.f32(0), weight_alt_ok_ = true;
  if (f.code == code::Activity && f.payload.size() >= 4) {
    const uint32_t a = f.u32(0);
    activity_ = a;
    if (hold_ && a == kActivityHome && !hold_send_) hold_send_ = now + 500;
    if (state_ == MState::Unknown && run_end(f)) return;
    if (state_ == MState::Unknown || state_ == MState::Off || state_ == MState::Failed) return;
    const bool grind_job = module_ == Module::Grinder &&
                           (job_ == JGrind || state_ == MState::Grinding || state_ == MState::Stopping);
    if (a == kGrinding && !grind_job) return unknown(now, "grinding reported");  // not asked for from the panel
    if (a == kGrindEnd && grind_job && job_ != JGrind) return end_grind(now);   // its end (xbloom-py)
    const bool pour_job = module_ == Module::Brewer &&
                          (job_ == JPour || state_ == MState::Pouring || state_ == MState::Stopping);
    if (brewing(a) && !pour_job) return unknown(now, "brewing reported");
    if (a == kDone && (state_ == MState::Pouring || state_ == MState::Stopping)) {
      done_ = state_ == MState::Pouring;
      if (pour_t1_ < 0) pour_t1_ = now;
      entered_ = false;  // the machine goes home by itself after Done
      enter_sent_ = false;
      waiting_ = false;
      job_ = JNone;
      state_ = MState::Ready;
      unlatch();  // the pour's own end
      return;
    }
  }
  if (f.code == kGrinderStopped && module_ == Module::Grinder && state_ == MState::Grinding) return end_grind(now);
  if (f.code == kGrinderStopped && state_ == MState::Unknown && run_end(f)) return;
  if (!waiting_) return;
  const bool echo = f.code == cur_.want;
  if (echo) {
    const size_t n = f.payload.size();
    if (const uint32_t r = refusal(f)) return refused(now, refusal_text(r));
    if (n != 0 && n != 4 && n < 16) {  // a shape never seen: after the pour, the grind or the stop it proves nothing
      if (cur_.water) return unknown(now, "an unexpected reply to " + std::to_string(cur_.want));
      return refused(now, "an unexpected reply");
    }
  }
  const bool act = cur_.alt && f.code == code::Activity && f.payload.size() >= 4 && f.u32(0) == cur_.alt;
  if (echo || act) confirmed(now);
}

// While Unknown, with the link still up: the locked run's own end (the same evidence as when it is watched).
bool ManualSession::run_end(const Frame &f) {
  if (!linked_ || run_ == Module::None) return false;
  const bool grind_end = run_ == Module::Grinder && (f.code == kGrinderStopped ||
                                                     (f.code == code::Activity && f.u32(0) == kGrindEnd));
  const bool pour_end = run_ == Module::Brewer && f.code == code::Activity && f.u32(0) == kDone;
  if (!grind_end && !pour_end) return false;
  if (pour_end) done_ = true, entered_ = enter_sent_ = false;
  waiting_ = false, job_ = JNone;
  reason_.clear();
  state_ = MState::Ready;
  unlatch();
  return true;
}

void ManualSession::refused(int64_t now, const char *why) {
  std::string r = "refused: ";
  r += why ? why : "?";
  if (job_ == JStop) return unknown(now, r);  // the stop did not take: whatever ran may still run
  fail(now, r);                               // nothing after it; fail() quits an entered module once
}

void ManualSession::tick(int64_t now) {
  if (state_ == MState::Connecting && now > deadline_) {
    release(now);
    state_ = MState::Failed, reason_ = "no connection";
    return;
  }
  if (hold_ && ((hold_send_ && now >= hold_send_) || now > hold_until_)) {
    hold_ = false;
    if (qi_ < qn_) write_next(now);
    else finish(now);
    return;
  }
  if (waiting_ && now > deadline_) {
    char why[40];
    snprintf(why, sizeof why, "no reply to %u", (unsigned)cur_.want);
    if (job_ == JQuit) {  // leaving anyway: nothing is re-sent
      waiting_ = false;
      release(now);
      state_ = MState::Off;
    } else if (cur_.water) {
      unknown(now, why);
    } else {
      fail(now, why);
    }
    return;
  }
  if (state_ == MState::Grinding && !waiting_ && pour_t0_ >= 0 && now - pour_t0_ >= (int64_t)grind_limit_ms_) {
    auto_stopped_ = true;  // a safety stop, once: the machine normally ends a grind itself (B02w6), not always (S6b)
    if (stop(now) != Result::Ok) unknown(now, "could not stop the grind");
    return;
  }
  if (linked_ && now - last_heard_ > kSilenceMs) {
    if (state_ == MState::Pouring || state_ == MState::Grinding || state_ == MState::Stopping || (waiting_ && cur_.water))
      unknown(now, "the machine went silent");
    else if (state_ != MState::Unknown) fail(now, "the machine went silent");
    release(now);
  }
}

void ManualSession::write_quit_once(int64_t now) {
  (void)now;
  if (!linked_ || !(entered_ || enter_sent_)) return;
  const uint16_t q = module_ == Module::Scale ? 8014 : module_ == Module::Grinder ? 8012 : 8013;
  if (link_.write(frame(q))) ++sent_;
  entered_ = enter_sent_ = false;
}

void ManualSession::fail(int64_t now, const std::string &why) {
  waiting_ = false;
  hold_ = false;
  if (job_ != JQuit) write_quit_once(now);  // the machine may have entered late: leave it able to take commands
  qn_ = qi_ = 0;
  job_ = JNone;
  release(now);
  state_ = MState::Failed;
  reason_ = why;
  unlatch();  // Failed means nothing ran: refused, or no reply before any water or motor
}

void ManualSession::unknown(int64_t now, const std::string &why) {
  (void)now;
  waiting_ = false;
  hold_ = false;
  qn_ = qi_ = 0;
  job_ = JNone;
  state_ = MState::Unknown;
  reason_ = why;
  if (latch_.set(why)) latched_ = true;  // saved with its reason (if this write fails, a pending lock stays saved)
}

void ManualSession::release(int64_t now) {
  (void)now;
  if (linked_ || state_ == MState::Connecting) link_.release();
  linked_ = false;
  closing_ = false;
}

void ManualSession::end_grind(int64_t now) {
  if (pour_t1_ < 0) pour_t1_ = now;
  if (waiting_ && job_ == JStop) waiting_ = false;  // the stop's echo may follow; it is not needed any more
  job_ = JNone;
  state_ = MState::Ready;
  unlatch();  // the grind's own end
}

int64_t ManualSession::pour_ms(int64_t now) const {
  if (pour_t0_ < 0) return -1;
  return (pour_t1_ >= 0 ? pour_t1_ : now) - pour_t0_;
}

}  // namespace xbp::machine
