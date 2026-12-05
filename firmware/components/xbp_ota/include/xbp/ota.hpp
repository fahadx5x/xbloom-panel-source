// B7 (N8): software update over Wi-Fi, the checks (Rev 3's D50). Portable C++, host-tested: the GitHub "latest
// release" reply, the release manifest, the version rule and the image check while it streams. Nothing here touches
// the flash: the panel service writes the inactive slot and switches the boot slot only after every check passed.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace xbp::ota {

constexpr const char *kManifestName = "xbloom-panel-manifest.json";
constexpr const char *kBoard = "crowpanel-advance-43";
constexpr const char *kVariant = "native";

// ---- versions: "MAJOR.MINOR.PATCH" with an optional "-suffix" (Native's batch tag, e.g. 0.9.2-b6)
struct Version {
  int major = 0, minor = 0, patch = 0;
  std::string suffix;
};
bool parse_version(const std::string &s, Version &v);
// <0, 0, >0 by the numbers; the suffix only breaks a tie between two releases with the same numbers. A final release
// ranks above its candidates (1.0.0 > 1.0.0-rc2), and a suffix's number counts by value (rc2 < rc10, s9 < s13).
int compare(const Version &a, const Version &b);

// ---- the GitHub "latest release" reply (api.github.com/repos/<owner>/<repo>/releases/latest)
struct Asset {
  std::string name, url;
  uint32_t size = 0;
};
struct Release {
  std::string tag;
  bool draft = false, prerelease = false;
  std::vector<Asset> assets;
  const Asset *find(const std::string &name) const;
};
bool parse_release(const std::string &json, Release &r, std::string &err);
// The release list (api.github.com/repos/<owner>/<repo>/releases): the pre-release channel. GitHub's "latest" never
// returns a pre-release, so a build that accepts release candidates reads the list and picks from it.
bool parse_release_list(const std::string &json, std::vector<Release> &list, std::string &err);
// The release to offer: the highest version (by its tag) among those this build may install. Never a draft; a
// pre-release only when allow_pre. nullptr: none.
const Release *pick_release(const std::vector<Release> &list, bool allow_pre);

// ---- the manifest (schema 1)
struct Manifest {
  int schema = 0;
  std::string version, board, variant, file, min_version, sha256;  // sha256: 64 lowercase hex
  uint32_t size = 0;
};
bool parse_manifest(const std::string &json, Manifest &m, std::string &err);

enum class Verdict : uint8_t { Newer, NotNewer, WrongBoard, NeedsNewerBase, Draft, PreRelease, Bad };
const char *verdict_name(Verdict v);
// Whether this release is for this panel and newer than what runs. allow_pre: a build that accepts pre-releases.
Verdict judge(const Release &r, const Manifest &m, const std::string &running, bool allow_pre, std::string &why);

// ---- SHA-256 (FIPS 180-4), small and portable
class Sha256 {
 public:
  Sha256() { reset(); }
  void reset();
  void update(const uint8_t *d, size_t n);
  void finish(uint8_t out[32]);
  static std::string hex(const uint8_t d[32]);

 private:
  void block(const uint8_t *p);
  uint32_t h_[8];
  uint8_t buf_[64];
  size_t len_ = 0;
  uint64_t total_ = 0;
};

// ---- the image while it streams: header, size, hash. A failure at any point means the boot slot is not changed.
class ImageCheck {
 public:
  void begin(uint32_t expected_size, const std::string &sha256_hex);
  bool feed(const uint8_t *d, size_t n, std::string &err);  // false: stop, the image is refused
  bool end(std::string &err);                               // every byte arrived and the hash matches
  uint32_t received() const { return got_; }

 private:
  Sha256 sha_;
  uint32_t want_ = 0, got_ = 0;
  std::string hash_;
  uint8_t head_[16] = {};
  bool failed_ = false;
};

// F1 (priority 2): the machine side of the panel at the moment an update would switch the boot slot and restart.
struct Quiet {
  bool brew_busy = false;      // a recipe or water run from loading to its end, or Unknown
  bool brew_locked = false;    // a recipe run's lock (saved before Execute; restored after a restart)
  bool manual_active = false;  // a manual page holds the machine
  bool manual_locked = false;  // a manual pour or grind's lock
  bool ble_running = false;    // Bluetooth is up (a scan, a link)
};
// nullptr: the update may install now; otherwise the reason it waits (nothing is changed).
const char *install_blocker(const Quiet &q);

// A redirect (GitHub's assets go to a signed storage address of about 1 KB, its query string required): the next URL
// from the reply's Location, kept whole. An absolute https address, or a path on the same host. Empty: refused (no
// location, a downgrade to http, or an address too long).
std::string redirect_target(const std::string &from, const std::string &location);

// The first start of an updated image (pending verify): what must have started for it to stay. nullptr: keep it (it
// confirms itself after 30 s of normal running); otherwise the reason it goes back to the image it replaced at once.
struct BootHealth {
  bool essential = false;  // board and display
  bool storage = false;    // the library and the small files
  bool ui = false;         // the pages
};
const char *rollback_reason(const BootHealth &h);

}  // namespace xbp::ota
