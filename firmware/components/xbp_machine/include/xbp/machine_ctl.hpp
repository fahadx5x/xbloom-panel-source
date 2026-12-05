// N4 machine controller: the one arbiter that owns every command to the coffee machine (docs/BLE_PROTOCOL.md,
// "Engine rules"). Portable C++17; the BLE link and the ledger store are interfaces, so the host tests drive it
// against a scripted machine.
//
// Safety rules enforced here:
//   - The link is opened only for an intent and released within 5 s of a confirmed end (resting state: Released).
//   - A ledger entry is written before every command that can change the machine; if it cannot be written, the
//     command is not sent.
//   - Execute is written once per brew and never re-sent. A link loss or a missing confirmation after it makes the
//     state Unknown, which blocks new brews until a confirmed stop or the user acknowledges; idle or an end
//     reported while Unknown is recorded, not trusted (docs/BLE_PROTOCOL.md, "Recipe end evidence").
//   - Stop pre-empts everything and is allowed in any active state; it is written once per run (a repeat is
//     recorded, not re-sent).
//   - One brew at a time; pause / resume and water-only recipes stay locked until B02 proves them.
//   - B02 (2026-11-24): after the handshake echo the machine wakes, Starting (29) then Home (1) about 2 s later; the
//     next load frame waits for Home (+0.5 s), 5 s at most (a module enter sent while it was starting was ignored live).
//   - With a latch set (the panel's flash), the run is latched before Execute is written (nothing is written if the
//     latch cannot be saved), kept with the reason on Unknown, cleared on a confirmed end, a refused start or the
//     owner's acknowledgement; restore() brings a latched run back as Unknown after a restart.
#pragma once
#include <cstdint>
#include <functional>
#include <string>

#include "xbp/machine_wire.hpp"
#include "xbp/recipe.hpp"

namespace xbp::machine {

enum class State : uint8_t {
  Released,    // no link (resting)
  Connecting,  // opening the link for an intent
  Ready,       // linked, nothing loaded
  Loading,     // load frames in flight, each waits for its echo
  Armed,       // recipe loaded on the machine, not started
  Starting,    // Execute written, waiting for the machine to report brewing
  Brewing,
  Stopping,    // Stop (or Quit) written, waiting for the machine to confirm
  Completed,   // brew finished (confirmed)
  Stopped,     // stop confirmed
  Failed,      // nothing started: refused, no reply, not found
  Unknown,     // a command may have taken effect but the result is not known: nothing is re-sent
};
const char *state_name(State s);

enum class Result : uint8_t { Ok, Busy, NotReady, Invalid, Locked, LedgerFailed, LinkFailed };
const char *result_name(Result r);

struct Caps {  // what B02 has proven on the owner's machine; everything starts locked
  bool pause_resume = false;
  bool water_only = false;
};

class Link {
 public:
  virtual ~Link() = default;
  virtual bool open() = 0;     // starts connecting; the outcome arrives as Controller::on_link()
  virtual void release() = 0;  // drops the link (no-op if down)
  virtual bool write(const Bytes &frame) = 0;  // Write Command (without response)
};

struct LedgerEntry {
  uint32_t seq = 0;
  int64_t t_ms = 0;
  const char *action = "";  // "load", "start", "stop", "quit", "result"
  lib::Id recipe;
  State state = State::Released;
  std::string note;  // the evidence: "echo:8002", "activity:0x23", "link lost", ...
};
class Latch {  // a lock that survives a restart (the panel: a small file on LittleFS)
 public:
  virtual ~Latch() = default;
  virtual bool set(const std::string &why) = 0;  // false: not saved (then Execute is not written)
  virtual bool clear() = 0;
  virtual bool load(std::string &why) = 0;  // true: a lock is saved
};

class Ledger {
 public:
  virtual ~Ledger() = default;
  virtual bool append(const LedgerEntry &e) = 0;  // false: not stored (then nothing is sent)
};

struct Timeouts {
  int connect_ms = 15000;
  int echo_ms = 3000;       // each load frame, Execute, Stop
  int start_ms = 30000;     // Execute echoed, no brewing activity yet
  int stop_ms = 10000;
  int release_ms = 5000;    // after a confirmed end
  int brew_silence_ms = 120000;  // brewing with no word from the machine
};

class Controller {
 public:
  Controller(Link &link, Ledger &ledger, Caps caps = {}, Timeouts t = {});

  Result load(const lib::Recipe &r, int64_t now_ms);  // opens the link if needed; ends in Armed or Failed
  Result start(int64_t now_ms);                       // only from Armed
  Result stop(int64_t now_ms);                        // Armed: quit; Starting / Brewing / Unknown: stop
  Result pause(int64_t now_ms);                       // Locked until caps.pause_resume
  void acknowledge_unknown(int64_t now_ms);           // the user has looked at the machine
  void set_latch(Latch *l) { latch_ = l; }
  // B02 load-only test (the owner, 2026-11-25): Execute (8002) and the quit (8017) are never written. start() refuses;
  // stop() before the start writes nothing, records why and lets the link go (the machine keeps the loaded recipe and
  // waits for its own button: the owner cancels it there).
  void set_load_only(bool on) { load_only_ = on; }
  bool load_only() const { return load_only_; }
  bool restore(int64_t now);  // a latched run from before a restart comes back as Unknown; true if so

  void on_link(bool up, int64_t now_ms);
  // B6: the link could not even start (GatedLink: no room within its wait). Connecting ends Failed with `why`.
  void link_failed(int64_t now_ms, const std::string &why);
  void on_notify(const uint8_t *d, size_t n, int64_t now_ms);
  void tick(int64_t now_ms);

  State state() const { return state_; }
  const std::string &reason() const { return reason_; }  // why Failed / Unknown, or the last fault
  const lib::Id &recipe() const { return recipe_; }
  uint32_t activity() const { return activity_; }
  // The pour the machine last reported (40510, 0-based as Rev 3 read it; to be confirmed at B02), -1 none yet.
  // For the brew page only: no rule depends on it.
  int pour_index() const { return pour_; }
  uint32_t executes_sent() const { return executes_; }  // for tests: never more than one per brew
  bool linked() const { return linked_; }
  // B02 first brew (2026-11-26): the machine reports one brewing activity for the whole run, pauses included; the
  // water poured (40523, ml x 1000, proven in S5) rises only while it pours. For the page's picture only.
  bool water_known() const { return water_ok_; }
  float water_ml() const { return water_ml_; }
  bool flowing(int64_t now_ms) const { return water_ok_ && last_rise_ >= 0 && now_ms - last_rise_ < 800; }

 private:
  void set(State s, int64_t now, const std::string &why = "");
  bool record(const char *action, int64_t now, const std::string &note);
  bool send(const Bytes &f, uint16_t wait_code, int64_t now);
  void on_frame(const Frame &f, int64_t now);
  void next_load_frame(int64_t now);
  void fail(int64_t now, const std::string &why);
  void lost(int64_t now, const std::string &why);
  void begin_stop(int64_t now);

  Link &link_;
  Ledger &ledger_;
  Caps caps_;
  Timeouts to_;
  Assembler asm_;
  State state_ = State::Released;
  std::string reason_;
  lib::Id recipe_;
  LoadPlan plan_;
  size_t next_ = 0;
  uint16_t waiting_ = 0;  // the code whose echo is awaited, 0 = none
  int64_t deadline_ = 0;  // for the state's current wait, 0 = none
  int64_t last_heard_ = 0;
  uint32_t activity_ = 0, seq_ = 0, executes_ = 0;
  int pour_ = -1;
  bool linked_ = false, pending_load_ = false, pending_stop_ = false;
  bool quit_ = false;  // Stopping is a quit of a recipe that never started
  Latch *latch_ = nullptr;
  bool load_only_ = false;
  bool latched_ = false;
  bool hold_ = false;  // Loading: waiting for Home after the handshake echo
  bool water_ok_ = false;
  float water_ml_ = 0;
  int64_t last_rise_ = -1;
  int64_t hold_until_ = 0, hold_send_ = 0;
  void unlatch();
};

// B6: a brew's link waits for room instead of failing at once. Bluetooth needs about 30 KB of internal RAM, which an
// HTTPS request in flight (or anything else) may hold for a moment: the open is held until `room` says Ready, at most
// wait_ms (inside the controller's connect window), then the brew ends Failed with kNoRoom. Nothing is re-sent: the
// user starts again by hand. One brew at a time stays the controller's rule.
class GatedLink : public Link {
 public:
  enum class Room : uint8_t { Ready, Wait };
  static constexpr const char *kNoRoom = "Bluetooth could not start: memory busy. Try again.";
  GatedLink(Link &inner, std::function<Room()> room, const int64_t &clock, uint32_t wait_ms = 10000)
      : inner_(inner), room_(std::move(room)), clock_(clock), wait_ms_(wait_ms) {}
  bool open() override {
    if (!room_ || room_() == Room::Ready) return waited_ms_ = 0, inner_.open();
    waiting_ = true, since_ = clock_;
    return true;  // Connecting: the controller's deadline still applies
  }
  void release() override {
    waiting_ = false;
    inner_.release();
  }
  bool write(const Bytes &f) override { return inner_.write(f); }
  // Every tick (the controller's task): opens once there is room, or gives up after wait_ms.
  void tick(Controller &c) {
    if (!waiting_) return;
    if (room_() == Room::Ready) {
      waiting_ = false;
      waited_ms_ = clock_ - since_;
      if (!inner_.open()) c.link_failed(clock_, "link failed");
    } else if (clock_ - since_ >= (int64_t)wait_ms_) {
      waiting_ = false;
      waited_ms_ = clock_ - since_;
      ++gave_up_;
      c.link_failed(clock_, kNoRoom);
    }
  }
  bool waiting() const { return waiting_; }
  int64_t waited_ms() const { return waited_ms_; }  // the last wait (0: opened at once)
  uint32_t gave_up() const { return gave_up_; }

 private:
  Link &inner_;
  std::function<Room()> room_;
  const int64_t &clock_;
  uint32_t wait_ms_;
  bool waiting_ = false;
  int64_t since_ = 0, waited_ms_ = 0;
  uint32_t gave_up_ = 0;
};

}  // namespace xbp::machine
