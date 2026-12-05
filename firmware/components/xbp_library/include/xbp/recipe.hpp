// The recipe record (STORAGE_FORMAT.md §3). Portable, host-tested.
//
// Values are fixed point, so a record saves and loads to exactly the same bytes:
//   dose and volumes in 0.1 g / 0.1 ml, temperatures in 0.1 °C, flow in 0.1 ml/s.
// Account fields are kept exactly as received, so a later sync (N5) never resets something set in the app.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace xbp::lib {

constexpr int kMaxPours = 9;
constexpr size_t kNameMaxBytes = 512;   // the name as written: Arabic, emoji, digits, symbols
constexpr size_t kPourNameMax = 23;     // bytes, as Rev 3
constexpr size_t kAccountIdMax = 23;    // xBloom tableId
constexpr size_t kColorSrcMax = 9;      // the account's spelling of the colour ("#b0bde0")

struct Id {
  std::array<uint8_t, 16> b{};
  bool empty() const {
    for (uint8_t x : b)
      if (x) return false;
    return true;
  }
  bool operator==(const Id &o) const { return b == o.b; }
  bool operator!=(const Id &o) const { return b != o.b; }
};

enum class Origin : uint8_t { Created = 0, Shared = 1, Account = 2, Starter = 3 };
enum class Kind : uint8_t { Grind = 0, NoGrind = 1, WaterOnly = 2 };

enum PourFlag : uint8_t { kAgitateBefore = 1, kAgitateAfter = 2 };
struct Pour {
  uint16_t volume_dml = 600;  // 0.1 ml (0..240 ml)
  uint16_t temp_dc = 920;     // 0.1 °C (20..98)
  uint8_t flow_d = 30;        // 0.1 ml/s (3.0..3.5)
  uint8_t pattern = 2;        // 1 centred, 2 spiral, 3 circular (xBloom numbering)
  uint8_t pause_s = 0;        // 0..59
  uint8_t flags = 0;          // PourFlag
  std::string name;           // "" = Bloom / Pour n
  bool operator==(const Pour &o) const {
    return volume_dml == o.volume_dml && temp_dc == o.temp_dc && flow_d == o.flow_d && pattern == o.pattern &&
           pause_s == o.pause_s && flags == o.flags && name == o.name;
  }
};

enum RecipeFlag : uint8_t {
  kFavorite = 1,
  kGrinderOn = 2,
  kBypass = 4,
  kDirty = 8,      // changed on the panel since the account last matched it
  kDeleted = 16,   // removed on the panel; kept as a marker until the account delete is done
  kConflict = 32,  // both sides changed; the panel copy is kept
  // Test data by provenance (N3): set by the migration when the Rev 3 file came from Rev 3's test mode (its marker
  // /hwtest_kept was present). Never set from a name. Such recipes are never synced to the account or exposed as the
  // owner's library, and Store::remove_flagged(kTestData) removes exactly them before the real account is linked.
  kTestData = 64,
};

struct Recipe {
  Id id;                     // stable 128-bit id
  uint32_t revision = 1;     // grows on every change
  Origin origin = Origin::Created;
  Kind kind = Kind::Grind;
  uint8_t flags = kGrinderOn;
  std::string name;          // as written (UTF-8, ≤ kNameMaxBytes)
  std::string account_id;    // "" = not in the account
  std::string color_src;
  uint32_t color = 0xC9D5B8;
  uint16_t dose_dg = 150;    // 0.1 g
  uint8_t grind = 40;        // 1..80
  uint8_t rpm = 90;          // 60..120
  uint8_t cup = 3;           // 1 xPod, 2 Omni dripper, 3 other, 4 tea
  std::vector<Pour> pours;   // ≤ kMaxPours
  uint32_t last_used = 0;
  uint16_t use_count = 0;
  // Account fields, kept as received.
  int64_t created_ms = 0;
  int32_t subset_id = 0;
  uint8_t subset_type = 2, is_shortcut = 2, adapted_model = 1;
  uint16_t bypass_temp_dc = 850, bypass_volume_dml = 50;
  uint32_t base_hash = 0;    // content hash of the account copy when the two last matched; 0 = never
  // Where it came from in Rev 3 (kept for the sync in N5 and for tracing a migration).
  uint8_t legacy_kind = 0;
  uint32_t legacy_uid = 0;

  bool has(RecipeFlag f) const { return flags & f; }
  void set(RecipeFlag f, bool on) { flags = on ? (flags | f) : (flags & ~f); }
  uint32_t water_dml() const {
    uint32_t w = 0;
    for (const Pour &p : pours) w += p.volume_dml;
    return w;
  }
};

// Same values (everything a save must keep); used by the tests and by the importer's round-trip check.
bool same(const Recipe &a, const Recipe &b);

// Deterministic 128-bit id from bytes (two FNV-1a 64 lanes). Used for ids migrated from Rev 3.
Id derive_id(const void *data, size_t n);

}  // namespace xbp::lib
