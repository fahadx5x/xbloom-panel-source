// B02 FreeSolo: the manual Scale, Brewer and Grinder pages over the real link. Portable C++17 (host-tested against a
// scripted machine). Only frames proven on the owner's machine (docs/BLE_PROTOCOL.md, "Verified") are ever written:
//
//   handshake 8100 {185, 1}                          (B02 phase B)
//   Scale:   enter 8003, tare 8500, quit 8014         (S1, S2)
//   Grinder: enter 8006 [size, rpm], quit 8012        (S3; also re-sent when the size or speed changes)
//            grind 3500 [1000, size, rpm], stop 3505   (S6b: the burrs are set first, 40505 counting to 40526, then
//            Grinding 34; the machine ends it itself when the dose is used up (B02w6, owner PASSED: 40507 or 16,
//            then Home). The owner's stop and a time limit that writes 3505 once are kept as safety stops)
//   Brewer:  8007 [pattern, f32 temp x10], then pour 4506 [f32 flow x10, f32 volume x10, f32 temp x10, 0, pattern]
//            (S4, S5); stop 4507 (the brewer's stop in the same reference; offered while pouring, never automatic)
//
// Rules:
//   - Every frame is written once and waits for its echo (3 s); nothing is ever re-sent.
//   - An echo is read before it counts (audit 2026-11-23, P0 B05): refusal bits in a long reply (machine_wire's
//     refusal()) refuse the step; a reply shape never seen on the owner's machine (proven: no payload, or one 4-byte
//     value such as 3500's 72/88, 3505's 90, 4506's f32 30.0; or 16 bytes and more without refusal bits) is refused
//     too. A refused step is never followed by the next one. A refused start or enter ends Failed (the quit goes once);
//     a refused stop ends Unknown (the water or the motor may still run).
//   - After the handshake the machine wakes: Starting (29), then Home (1) about 2 s later. Nothing else is written
//     until Home (+0.5 s), or 5 s at most: a module enter sent while it is still starting is ignored (seen live on
//     2026-11-22 from the Scale page; every proven run S1-S6b had sent it after Home).
//   - The machine is "heard" (the 10 s silence guard) only on a whole, valid frame from it; bytes that do not make a
//     frame do not keep a pour or a grind looking alive (audit P0).
//   - A missing echo before any water ends Failed and releases the link. A missing echo of the pour or the stop, or a
//     link loss while pouring, ends Unknown: nothing more is written until the owner has looked at the machine.
//   - Grinding (activity 34) that was not asked for, or brewing (16, 30, 35) when no pour was asked, ends Unknown at
//     once. (16 right after a grind is its end, per xbloom-py's live note, not a fault.)
//   - A pour, a grind and a stop are written to the ledger first; if that fails, they are not sent.
//   - Temperatures are the page's (39-96 C); the card's ends mean room temperature and boiling and go out as 20 and 98
//     (the protocol's RT / BP values, as xbloom-py's spec.brew_temp_display_to_wire).
//   - Leaving a page quits the module once if its enter was sent (confirmed or not: the machine may have entered
//     late, and then it ignores everything else; seen live 2026-11-22), then releases the link. A failure after the
//     enter was sent writes the same quit once before releasing. After Done the machine is home by itself: no quit.
//     Leaving while pouring or grinding, or when Unknown, writes nothing: the machine is left to its own buttons.
//   - The lock (audit 2026-11-23, P0; the owner, 2026-11-23): before a pour or a grind is written, a pending lock is
//     saved on the panel (Latch); if it cannot be saved, nothing is sent. It is saved again with the reason on any
//     Unknown, so a power cut after the command and before its reply comes back as Unknown at boot (boot()). It is
//     lifted only by reliable evidence that nothing runs: the run's own end (Done 36 for a pour, 40507 or 16 for a
//     grind; also while Unknown, if the link is still up), a confirmed stop, an explicit refusal of the command, or
//     acknowledge() by the owner. A reply of an unexpected shape to the pour, the grind or the stop is Unknown.
//     Leaving the page keeps Unknown. While locked no page opens a module, no recipe loads, no update installs.
#pragma once
#include <cstdint>
#include <string>

#include "xbp/machine_ctl.hpp"
#include "xbp/machine_wire.hpp"

namespace xbp::machine {

enum class Module : uint8_t { None, Grinder, Brewer, Scale };
enum class MState : uint8_t {
  Off,         // no link
  Connecting,  // opening the link
  Working,     // a frame written, its echo awaited (handshake, enter, tare, quit)
  Ready,       // linked, module entered (the brewer: linked)
  Pouring,     // the pour was echoed; the machine pours until Done (36)
  Grinding,    // the grind was echoed; it runs until its own end, the owner's stop or the time limit
  Stopping,    // stop written, its echo awaited
  Failed,      // nothing ran: refused, no reply, link lost before any water
  Unknown,     // the machine may be running: nothing is written until acknowledge()
};
const char *mstate_name(MState s);

struct BrewParams {
  float volume_ml = 250, temp_c = 85, flow_ml_s = 3.0f;  // temp_c as on the page: 39 (room) .. 96 (boiling)
  uint8_t pattern = 2;  // on the wire: 0 centred, 1 circular, 2 spiral (2 proven in S4 and S5)
};
// The UI's pattern numbering (xBloom's: 1 centred, 2 spiral, 3 circular) to the wire's.
uint8_t pattern_wire(int xbloom_pattern);
float temp_wire(float page_c);  // 39 or below: 20 (room); 96 or above: 98 (boiling); else as is
Bytes frame_brewer_enter(const BrewParams &p);
Bytes frame_brewer_pour(const BrewParams &p);

// The lock's store on the panel (a small file); in the host tests, a string that outlives the session.
// Latch: the same interface as the recipe controller's (machine_ctl.hpp).

class ManualSession {
 public:
  ManualSession(Link &link, Ledger &ledger, Latch &latch, Timeouts t = {});

  Result open(Module m, int grind_size, int rpm, int64_t now);  // from Off, Failed or after acknowledge()
  Result tare(int64_t now);                                     // Scale, Ready
  Result pour(const BrewParams &p, int64_t now);                // Brewer, Ready: 8007 then 4506, each once
  Result stop(int64_t now);  // Brewer: 4507 once (Pouring or Unknown); Grinder: 3505 once (Grinding or Unknown)
  Result grind(uint32_t limit_ms, int64_t now);                 // Grinder, Ready: 3500 once; 3505 at the limit
  Result set_grinder(int grind_size, int rpm, int64_t now);     // Grinder, Ready: 8006 once with the new values
  void close(int64_t now);                                      // quit if entered, then release (Unknown stays)
  void acknowledge(int64_t now);                                // the owner looked at the machine (Unknown)
  void boot();  // at start: a saved lock comes back as Unknown ("before restart: ...")
  bool locked() const { return latched_ || state_ == MState::Unknown; }

  void on_link(bool up, int64_t now);
  void on_notify(const uint8_t *d, size_t n, int64_t now);
  void tick(int64_t now);

  MState state() const { return state_; }
  Module module() const { return module_; }
  const std::string &reason() const { return reason_; }
  bool linked() const { return linked_; }
  bool weight_ok() const { return weight_ok_; }
  float weight_g() const { return weight_g_; }
  bool water_ok() const { return water_ok_; }
  float water_ml() const { return water_ml_; }
  // Diagnostics only (the owner saw the panel's grams differ from the machine's screen, 2026-11-24): the second
  // weight code (10507, not shown anywhere) and the water reading as it came (40523 raw, before / 1000), and the scale
  // weight when the last pour started. Nothing on the pages reads these.
  bool weight_alt_ok() const { return weight_alt_ok_; }
  float weight_alt_g() const { return weight_alt_g_; }
  float water_raw() const { return water_raw_; }
  bool pour_start_weight_ok() const { return start_w_ok_; }
  float pour_start_weight_g() const { return start_w_; }
  uint32_t activity() const { return activity_; }
  bool done() const { return done_; }        // the last pour reported Done (36)
  int64_t pour_ms(int64_t now) const;        // since the pour or grind was echoed (frozen at its end), -1 none
  bool auto_stopped() const { return auto_stopped_; }  // the last grind was ended by the time limit
  uint32_t pours_sent() const { return pours_; }  // for tests: one per pour() call that passed its checks
  uint32_t frames_sent() const { return sent_; }

 private:
  struct Step {
    Bytes frame;
    uint16_t want = 0;     // its echo
    uint32_t alt = 0;      // or this activity
    bool water = false;    // the pour: a missing echo is Unknown, not Failed
  };
  void begin(int64_t now);
  void write_next(int64_t now);
  void confirmed(int64_t now);
  void on_frame(const Frame &f, int64_t now);
  void fail(int64_t now, const std::string &why);
  void unknown(int64_t now, const std::string &why);
  void end_grind(int64_t now);
  void refused(int64_t now, const char *why);
  void finish(int64_t now);
  void release(int64_t now);
  bool record(const char *action, int64_t now, const std::string &note);
  void unlatch();
  bool run_end(const Frame &f);  // the locked run's own end, seen while Unknown

  Link &link_;
  Ledger &ledger_;
  Latch &latch_;
  bool latched_ = false;
  Module run_ = Module::None;  // the pour or grind the lock is for
  Timeouts to_;
  Assembler asm_;
  MState state_ = MState::Off;
  Module module_ = Module::None;
  std::string reason_;
  Step q_[3];
  int qn_ = 0, qi_ = 0;
  uint8_t job_ = 0;  // what the queued frames do (manual.cpp)
  Step cur_;
  bool waiting_ = false;
  int64_t deadline_ = 0, last_heard_ = 0;
  int grind_size_ = 36, rpm_ = 90;
  uint32_t grind_limit_ms_ = 0;
  bool auto_stopped_ = false;
  bool hold_ = false;  // after the handshake: waiting for Home
  bool enter_sent_ = false;  // a module enter (8003, 8006, 8007) went out and no quit since
  void write_quit_once(int64_t now);
  int64_t hold_until_ = 0, hold_send_ = 0;
  bool linked_ = false, entered_ = false, closing_ = false, pour_asked_ = false;
  bool weight_ok_ = false, water_ok_ = false, done_ = false;
  float weight_g_ = 0, water_ml_ = 0;
  bool weight_alt_ok_ = false, start_w_ok_ = false;
  float weight_alt_g_ = 0, water_raw_ = 0, start_w_ = 0;
  uint32_t activity_ = 0, pours_ = 0, sent_ = 0, seq_ = 0;
  int64_t pour_t0_ = -1, pour_t1_ = -1;
};

}  // namespace xbp::machine
