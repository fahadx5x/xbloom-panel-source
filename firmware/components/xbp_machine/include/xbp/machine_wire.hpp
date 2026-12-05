// xBloom Studio BLE wire format (N4, docs/BLE_PROTOCOL.md). Portable C++17: no ESP-IDF, no BLE stack.
//
// A frame: 58 <dir> 01 <code LE16> <total length LE32> 01 <payload> <CRC-16/KERMIT LE16 over everything before it>.
// dir 01 = panel -> machine, 02 = machine -> panel. Which codes are verified on the machine and which come
// from the public references: BLE_PROTOCOL.md.
#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <vector>

#include "xbp/recipe.hpp"

namespace xbp::machine {

using Bytes = std::vector<uint8_t>;

namespace code {
enum : uint16_t {
  // panel -> machine
  Handshake = 8100,
  BypassDose = 8102,
  CupRange = 8104,
  RecipeGrind = 8001,
  RecipeNoGrind = 8004,
  Execute = 8002,     // starts the loaded brew: written once per brew, never re-sent
  QuitRecipe = 8017,  // drops a loaded recipe that has not started
  Pause = 40518,      // blocked: its meaning differs between references (BLE_PROTOCOL.md)
  Resume = 40524,     // blocked with Pause
  Stop = 40519,
  // machine -> panel
  Activity = 8023,  // u32 state
  Enjoy = 40512,    // brew complete
  Abandoned = 40513,
  MachineInfo = 40521,
  Sleeping = 8009,
  Awake = 8011,
  Weight = 20501,
  WeightAlt = 10507,
  Water = 40523,
  PourIndex = 40510,
  FaultNoWater = 40522,
  FaultNoBeans = 40517,
  FaultDoseWater = 8204,
  FaultGear = 8203,
};
}

constexpr uint8_t kToMachine = 1, kFromMachine = 2;
constexpr size_t kFrameMin = 12, kFrameMax = 1024;

uint16_t crc16_kermit(const uint8_t *d, size_t n);

Bytes frame(uint16_t code, const uint8_t *payload = nullptr, size_t n = 0, uint8_t dir = kToMachine);
Bytes frame_u32(uint16_t code, std::initializer_list<uint32_t> values, uint8_t dir = kToMachine);

struct Frame {
  uint8_t dir = 0;
  uint16_t code = 0;
  Bytes payload;
  uint32_t u32(size_t i = 0) const;  // 0 if absent
  float f32(size_t i = 0) const;
};
// A whole frame: header, declared length == n, CRC. false otherwise.
bool parse(const uint8_t *d, size_t n, Frame &out);

// The refusal field of a machine reply (payload bytes 12..14, big-endian); 0 = accepted.
uint32_t refusal(const Frame &reply);
const char *refusal_text(uint32_t refusal);  // short English reason, nullptr for 0
const char *fault_text(uint16_t code);        // nullptr if the code is not a fault

// Activity values (code 8023). The references agree on these sets (BLE_PROTOCOL.md).
bool activity_started(uint32_t a);   // 0x22, 0x10, 0x23, 0x3B
bool activity_finished(uint32_t a);  // 0x24, 0x41
bool activity_waiting(uint32_t a);   // 0x0C, 0x0F
// For the brew page: 1 grinding (0x22), 2 pouring (0x23), 3 waiting (0x0C, 0x0F), 4 another brewing activity
// (0x10, 0x3B), 0 anything else.
int activity_stage(uint32_t a);
constexpr uint32_t kActivityHome = 1;

// Reassembles machine notifications: the machine packs several frames into one notification and splits one frame
// across two. Only whole frames with a valid CRC come out; junk is skipped and counted.
class Assembler {
 public:
  void feed(const uint8_t *d, size_t n, const std::function<void(const Frame &)> &on_frame);
  void reset() { buf_.clear(); }
  size_t skipped() const { return skipped_; }

 private:
  Bytes buf_;
  size_t skipped_ = 0;
};

// ---- Recipe load ------------------------------------------------------------------------------------------------
struct LoadPlan {
  std::vector<Bytes> frames;  // handshake, coffee weight, cup range, recipe: in send order. None starts a brew.
  bool grinder = false;
  int dose_g = 0;
  int ratio_byte = 0;
  std::vector<int> wire_ml;  // per pour, after the firmware's total rule
};
// The machine commits a recipe only when trunc(float(ratio_byte / 10) * dose_g) equals the sum of the pour volumes
// on the wire; the volumes are spread to meet it. The recipe must have passed lib::check() first.
LoadPlan plan_load(const lib::Recipe &r);
bool uses_grinder(const lib::Recipe &r);
uint8_t pattern_wire(uint8_t api_pattern);  // 1 centred -> 0, 3 circular -> 1, 2 spiral -> 2

}  // namespace xbp::machine
