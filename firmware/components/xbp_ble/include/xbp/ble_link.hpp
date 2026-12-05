// N4 (B1): the BLE transport for the machine controller (NimBLE, central only), docs/BLE_PROTOCOL.md.
//
// On demand: the stack starts for an intent and stops after release, so the radio is off at rest. The link goes
// only to the machine pinned at setup (address and address type), never to the first device found.
//
// open() refuses while no machine is pinned. selftest() only starts and stops the stack (no scan,
// no connection) to measure its memory.
#pragma once
#include <cstdint>
#include <functional>
#include <vector>

#include "xbp/machine_ctl.hpp"

namespace xbp::ble {

struct Pin {
  uint8_t addr[6] = {};  // as printed, most significant byte first
  uint8_t type = 0;      // 0 public, 1 random
  bool set = false;
};

class NimbleLink : public machine::Link {
 public:
  void pin(const Pin &p) { pin_ = p; }
  bool open() override;     // false: no machine pinned, or the stack could not start
  void release() override;  // disconnects and stops the stack
  bool write(const machine::Bytes &frame) override;
  // Called on the controller's task: hands queued link events and notifications to the controller.
  void poll(machine::Controller &c, int64_t now_ms);
  // The same for any session (B02 FreeSolo's manual pages).
  void poll(const std::function<void(bool up)> &on_link, const std::function<void(const uint8_t *, size_t)> &on_notify);

 private:
  Pin pin_;
};

struct SelfTest {
  bool started = false, synced = false, stopped = false;
  uint32_t internal_before = 0, internal_running = 0, internal_after = 0;
  uint32_t psram_before = 0, psram_running = 0, psram_after = 0;
  uint32_t sync_ms = 0;
  uint32_t internal_min = 0;  // hold(): the lowest internal free seen while the stack ran
};
bool running();  // B6: the stack is up (it takes about 30 KB of internal RAM: HTTPS waits meanwhile)
SelfTest selftest();  // starts the stack, waits for host sync, stops it; no radio activity beyond that
// B6 measurement: as selftest(), but the stack stays up for hold_ms (no scan, no connection) while the rest of the
// panel works; internal RAM is sampled every 100 ms.
SelfTest hold(uint32_t hold_ms);

// B02 phase B step 1: listen for advertisements only. Never connects. Passive first (the panel sends nothing); if no
// candidate is heard, an active pass sends scan requests (still no connection) to read scan responses, which may
// carry the name or the service.
struct Seen {
  uint8_t addr[6] = {};  // most significant byte first
  uint8_t type = 0;      // 0 public, 1 random
  int8_t rssi = -127;    // the strongest heard
  bool service = false;  // advertises the xBloom service (BLE_PROTOCOL.md)
  bool connectable = false;
  char name[30] = {};
  bool candidate() const;  // the service, or a name containing "xbloom"
};
struct ScanResult {
  bool started = false, synced = false, active = false;
  int error = 0;   // ble_gap_disc's result (0 ok)
  int total = 0;   // distinct devices heard
  int n = 0;       // kept in seen[]
  Seen seen[40];
  uint32_t internal_min = 0;
};
// dedupe: the controller passes one report per device (Settings > Machine); off for the console's RSSI survey.
void scan(uint32_t ms, bool active, ScanResult &r, bool dedupe = false);

// B02 phase B step 2: connect to the given address, find FFE1/FFE2, turn notifications on (the CCCD write, the only
// write), and hand every notification to on_frame for ms. No frame is ever written to FFE1. Then disconnect and stop.
// No pairing or bonding (NimBLE security is off in this build); the address is not stored.
struct ListenResult {
  bool started = false;    // the stack was up and the connect was asked for
  bool linked = false;     // FFE1/FFE2 found and notifications on
  bool dropped = false;    // the machine ended the link before the time was up
  int disc_reason = 0;     // the disconnect reason, when there was one
  uint32_t link_ms = 0;    // from the connect call to the link being up
  int frames = 0, bytes = 0;
  uint32_t internal_min = 0;
  // read_info: Device Information, read only (manufacturer, model, firmware, hardware, software). The serial
  // number and system id are not read.
  char info[5][32] = {};
  // handshake: the one frame ever written, once, when the link is up (B02 phase B, the owner's yes)
  bool hello_sent = false;
  uint8_t hello[24] = {};
  uint8_t hello_len = 0;
  // seq: steps written in order, each once (B02, one owner-approved step at a time)
  int seq_sent = 0, seq_confirmed = 0;
  bool seq_stopped = false;
  // an operation seen during a sequence (activity 34 grinding, 16/30/35 brewing): the sequence stops at once and
  // nothing more is written; the machine is left to its own buttons
  uint32_t seq_abort_activity = 0;
  // the stop of a sequence that moves water (S5): written at most once
  bool seq_stop_sent = false;
  char seq_stop_why[24] = {};
  float seq_weight_rise = 0;  // the largest weight rise (g) seen after the pour was written
};
// One frame of an approved sequence. It is written gap_ms after the step before it was confirmed, and confirmed by
// its echo (the same code from the machine) or by an activity (8023) equal to alt_a or alt_b (0: none). A step not
// confirmed within 3 s stops the sequence: nothing after it is written, nothing is re-sent.
struct SeqStep {
  machine::Bytes frame;
  uint32_t gap_ms = 0;
  uint32_t alt_a = 0, alt_b = 0;
  // wait_act: the step is written only gap_ms after this activity is seen (e.g. 36 Done); if it is not seen within
  // wait_max_ms, the sequence's stop is written once (when it has one and brewing was allowed), else it just stops.
  uint32_t wait_act = 0, wait_max_ms = 0;
  // from this step on, brewing activities (16, 30, 35) are expected and no longer stop the sequence; 34 still does
  bool allow_brew = false;
  // from this step on, grinding (34) is expected and no longer stops the sequence; brewing still does
  bool allow_grind = false;
};
// The stop of a sequence that moves water: written once if the weight rises more than max_rise_g above its value when
// the pour was written, or if the awaited activity does not come in time. Never on activity 34 (then nothing is
// written and the machine is left to its own buttons).
struct SeqStop {
  machine::Bytes frame;
  float max_rise_g = 45.f;
};
ListenResult listen(const Pin &p, uint32_t ms, void (*on_frame)(const uint8_t *d, uint16_t n, uint32_t at_ms),
                    bool read_info = false, bool handshake = false, const std::vector<SeqStep> *seq = nullptr,
                    const SeqStop *stop = nullptr);

}  // namespace xbp::ble
