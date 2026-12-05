#include "xbp/ota.hpp"

#include <cctype>
#include <cstdio>
#include <cstring>

#include "xbp/json_reader.hpp"

namespace xbp::ota {
using lib::JsonReader;
using Tok = JsonReader::Tok;

bool parse_version(const std::string &s, Version &v) {
  v = Version();
  const char *p = s.c_str();
  if (*p == 'v' || *p == 'V') ++p;  // tags are often "v1.2.3"
  int n[3];
  for (int i = 0; i < 3; ++i) {
    if (!isdigit((unsigned char)*p)) return false;
    long x = 0;
    while (isdigit((unsigned char)*p)) {
      x = x * 10 + (*p++ - '0');
      if (x > 99999) return false;
    }
    n[i] = (int)x;
    if (i < 2) {
      if (*p != '.') return false;
      ++p;
    }
  }
  if (*p == '-') v.suffix = p + 1;
  else if (*p) return false;
  v.major = n[0], v.minor = n[1], v.patch = n[2];
  return true;
}
namespace {
long read_number(const std::string &s, size_t &i) {
  long x = 0;
  while (i < s.size() && isdigit((unsigned char)s[i])) {
    if (x < 100000000) x = x * 10 + (s[i] - '0');
    ++i;
  }
  return x;
}
int compare_suffix(const std::string &a, const std::string &b) {
  if (a == b) return 0;
  if (a.empty()) return 1;  // 1.0.0 is newer than 1.0.0-rc1
  if (b.empty()) return -1;
  size_t i = 0, j = 0;
  while (i < a.size() && j < b.size()) {
    if (isdigit((unsigned char)a[i]) && isdigit((unsigned char)b[j])) {
      const long x = read_number(a, i), y = read_number(b, j);
      if (x != y) return x < y ? -1 : 1;
    } else {
      if (a[i] != b[j]) return (unsigned char)a[i] < (unsigned char)b[j] ? -1 : 1;
      ++i, ++j;
    }
  }
  return i < a.size() ? 1 : j < b.size() ? -1 : 0;
}
}  // namespace
int compare(const Version &a, const Version &b) {
  if (a.major != b.major) return a.major < b.major ? -1 : 1;
  if (a.minor != b.minor) return a.minor < b.minor ? -1 : 1;
  if (a.patch != b.patch) return a.patch < b.patch ? -1 : 1;
  return compare_suffix(a.suffix, b.suffix);
}

const Asset *Release::find(const std::string &name) const {
  for (const Asset &a : assets)
    if (a.name == name) return &a;
  return nullptr;
}

namespace {
// one release object, its opening brace already read
bool read_release(JsonReader &j, Release &r, std::string &err) {
  r = Release();
  for (;;) {
    Tok k = j.next();
    if (k == Tok::ObjEnd) break;
    if (k != Tok::Key) return err = "bad release reply", false;
    const std::string key = j.str();
    if (key == "tag_name") {
      if (j.next() != Tok::String) return err = "bad tag", false;
      r.tag = j.str();
    } else if (key == "draft" || key == "prerelease") {
      const Tok v = j.next();
      if (v != Tok::True && v != Tok::False) return err = "bad flag", false;
      (key == "draft" ? r.draft : r.prerelease) = v == Tok::True;
    } else if (key == "assets") {
      if (j.next() != Tok::ArrBegin) return err = "bad assets", false;
      for (;;) {
        Tok a = j.next();
        if (a == Tok::ArrEnd) break;
        if (a != Tok::ObjBegin) return err = "bad asset", false;
        Asset as;
        for (;;) {
          Tok f = j.next();
          if (f == Tok::ObjEnd) break;
          if (f != Tok::Key) return err = "bad asset", false;
          const std::string fk = j.str();
          if (fk == "name" || fk == "browser_download_url") {
            if (j.next() != Tok::String) return err = "bad asset", false;
            (fk == "name" ? as.name : as.url) = j.str();
          } else if (fk == "size") {
            if (j.next() != Tok::Number) return err = "bad asset", false;
            as.size = (uint32_t)j.num();
          } else if (!j.skip_value()) {
            return err = "bad asset", false;
          }
        }
        if (r.assets.size() < 32) r.assets.push_back(std::move(as));
      }
    } else if (!j.skip_value()) {
      return err = "bad release reply", false;
    }
  }
  if (r.tag.empty()) return err = "no tag", false;
  return true;
}
}  // namespace

bool parse_release(const std::string &json, Release &r, std::string &err) {
  r = Release();
  JsonReader j(json.data(), json.size());
  if (j.next() != Tok::ObjBegin) return err = "not a release", false;
  return read_release(j, r, err);
}

bool parse_release_list(const std::string &json, std::vector<Release> &list, std::string &err) {
  list.clear();
  JsonReader j(json.data(), json.size());
  if (j.next() != Tok::ArrBegin) return err = "not a release list", false;
  for (;;) {
    const Tok t = j.next();
    if (t == Tok::ArrEnd) break;
    if (t != Tok::ObjBegin) return err = "bad release list", false;
    Release r;
    if (!read_release(j, r, err)) return false;
    if (list.size() < 16) list.push_back(std::move(r));
  }
  return true;
}

const Release *pick_release(const std::vector<Release> &list, bool allow_pre) {
  const Release *best = nullptr;
  Version bv;
  for (const Release &r : list) {
    Version v;
    if (r.draft || (r.prerelease && !allow_pre) || !parse_version(r.tag, v)) continue;
    if (!best || compare(v, bv) > 0) best = &r, bv = v;
  }
  return best;
}

bool parse_manifest(const std::string &json, Manifest &m, std::string &err) {
  m = Manifest();
  if (json.size() > 4096) return err = "manifest too large", false;
  JsonReader j(json.data(), json.size());
  if (j.next() != Tok::ObjBegin) return err = "manifest is not JSON", false;
  for (;;) {
    Tok k = j.next();
    if (k == Tok::ObjEnd) break;
    if (k != Tok::Key) return err = "bad manifest", false;
    const std::string key = j.str();
    const Tok v = j.next();
    if (key == "schema" || key == "size") {
      if (v != Tok::Number || j.num() < 0 || j.num() > 4294967295.0) return err = "bad " + key, false;
      if (key == "schema") m.schema = (int)j.num();
      else m.size = (uint32_t)j.num();
    } else if (v == Tok::String) {
      if (key == "version") m.version = j.str();
      else if (key == "board") m.board = j.str();
      else if (key == "variant") m.variant = j.str();
      else if (key == "file") m.file = j.str();
      else if (key == "min_version") m.min_version = j.str();
      else if (key == "sha256") m.sha256 = j.str();
    } else if (v == Tok::ObjBegin || v == Tok::ArrBegin) {
      return err = "bad manifest", false;  // schema 1 has no nested values
    } else if (v == Tok::Error) {
      return err = "bad manifest", false;
    }
  }
  if (j.next() != Tok::End) return err = "bad manifest", false;
  if (m.schema != 1) return err = "unknown manifest schema", false;
  Version tmp;
  if (!parse_version(m.version, tmp)) return err = "bad version", false;
  if (!m.min_version.empty() && !parse_version(m.min_version, tmp)) return err = "bad min_version", false;
  if (m.file.empty() || m.file.find('/') != std::string::npos) return err = "bad file name", false;
  if (m.size < 1024 || m.size > 6u * 1024 * 1024) return err = "bad size", false;  // the slot is 6 MB
  if (m.sha256.size() != 64) return err = "bad sha256", false;
  for (char &c : m.sha256) {
    c = (char)tolower((unsigned char)c);
    if (!isxdigit((unsigned char)c)) return err = "bad sha256", false;
  }
  return true;
}

const char *verdict_name(Verdict v) {
  switch (v) {
    case Verdict::Newer: return "newer";
    case Verdict::NotNewer: return "up to date";
    case Verdict::WrongBoard: return "not for this panel";
    case Verdict::NeedsNewerBase: return "needs a newer version first";
    case Verdict::Draft: return "draft";
    case Verdict::PreRelease: return "pre-release";
    case Verdict::Bad: return "bad release";
  }
  return "?";
}

Verdict judge(const Release &r, const Manifest &m, const std::string &running, bool allow_pre, std::string &why) {
  if (r.draft) return why = "drafts are never installed", Verdict::Draft;
  if (r.prerelease && !allow_pre) return why = "pre-releases are not installed by this build", Verdict::PreRelease;
  if (m.board != kBoard || m.variant != kVariant) return why = "the release is for " + m.board + " / " + m.variant, Verdict::WrongBoard;
  if (!r.find(m.file)) return why = "the image named in the manifest is not in the release", Verdict::Bad;
  Version now, next, base;
  if (!parse_version(running, now) || !parse_version(m.version, next)) return why = "bad version", Verdict::Bad;
  if (compare(next, now) <= 0) return why = "already up to date", Verdict::NotNewer;
  if (!m.min_version.empty() && parse_version(m.min_version, base) && compare(now, base) < 0)
    return why = "install " + m.min_version + " first", Verdict::NeedsNewerBase;
  why.clear();
  return Verdict::Newer;
}

// ---- SHA-256
namespace {
constexpr uint32_t K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01,
    0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc,
    0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147,
    0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08,
    0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
    0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
inline uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
}  // namespace

void Sha256::reset() {
  static const uint32_t init[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                   0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
  memcpy(h_, init, sizeof h_);
  len_ = 0, total_ = 0;
}
void Sha256::block(const uint8_t *p) {
  uint32_t w[64];
  for (int i = 0; i < 16; ++i) w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
  for (int i = 16; i < 64; ++i) {
    const uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
    const uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
    w[i] = w[i - 16] + s0 + w[i - 7] + s1;
  }
  uint32_t a = h_[0], b = h_[1], c = h_[2], d = h_[3], e = h_[4], f = h_[5], g = h_[6], h = h_[7];
  for (int i = 0; i < 64; ++i) {
    const uint32_t t1 = h + (rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
    const uint32_t t2 = (rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
    h = g, g = f, f = e, e = d + t1, d = c, c = b, b = a, a = t1 + t2;
  }
  h_[0] += a, h_[1] += b, h_[2] += c, h_[3] += d, h_[4] += e, h_[5] += f, h_[6] += g, h_[7] += h;
}
void Sha256::update(const uint8_t *d, size_t n) {
  total_ += n;
  while (n) {
    const size_t k = n < 64 - len_ ? n : 64 - len_;
    memcpy(buf_ + len_, d, k);
    len_ += k, d += k, n -= k;
    if (len_ == 64) block(buf_), len_ = 0;
  }
}
void Sha256::finish(uint8_t out[32]) {
  const uint64_t bits = total_ * 8;
  const uint8_t one = 0x80, zero = 0;
  update(&one, 1);
  while (len_ != 56) update(&zero, 1);
  uint8_t l[8];
  for (int i = 0; i < 8; ++i) l[i] = (uint8_t)(bits >> (56 - 8 * i));
  update(l, 8);
  for (int i = 0; i < 8; ++i)
    out[4 * i] = (uint8_t)(h_[i] >> 24), out[4 * i + 1] = (uint8_t)(h_[i] >> 16), out[4 * i + 2] = (uint8_t)(h_[i] >> 8),
             out[4 * i + 3] = (uint8_t)h_[i];
}
std::string Sha256::hex(const uint8_t d[32]) {
  char b[65];
  for (int i = 0; i < 32; ++i) snprintf(b + 2 * i, 3, "%02x", d[i]);
  return b;
}

// ---- the image while it streams
void ImageCheck::begin(uint32_t size, const std::string &sha) {
  sha_.reset();
  want_ = size, got_ = 0, hash_ = sha, failed_ = false;
  memset(head_, 0, sizeof head_);
}
bool ImageCheck::feed(const uint8_t *d, size_t n, std::string &err) {
  if (failed_) return err = "image refused", false;
  if ((uint64_t)got_ + n > want_) return failed_ = true, err = "image larger than the manifest says", false;
  for (size_t i = 0; i < n && got_ + i < sizeof head_; ++i) head_[got_ + i] = d[i];
  const uint32_t before = got_;
  got_ += (uint32_t)n;
  sha_.update(d, n);
  if (before < sizeof head_ && got_ >= sizeof head_) {  // esp_image_header_t: magic 0xE9, chip id at 12 (ESP32-S3: 9)
    if (head_[0] != 0xE9) return failed_ = true, err = "not an ESP32 image", false;
    const uint16_t chip = (uint16_t)(head_[12] | head_[13] << 8);
    if (chip != 9) return failed_ = true, err = "image for another chip", false;
  }
  return true;
}
bool ImageCheck::end(std::string &err) {
  if (failed_) return err = "image refused", false;
  if (got_ != want_) return err = "image incomplete", false;
  uint8_t h[32];
  sha_.finish(h);
  if (Sha256::hex(h) != hash_) return err = "image hash does not match the manifest", false;
  return true;
}

std::string redirect_target(const std::string &from, const std::string &loc) {
  if (loc.empty() || loc.size() > 4000) return "";
  if (loc.rfind("https://", 0) == 0) return loc;
  if (loc[0] != '/' || loc.rfind("//", 0) == 0) return "";  // http://, a relative path or a scheme-relative host: refused
  if (from.rfind("https://", 0) != 0) return "";
  const size_t slash = from.find('/', 8);
  return (slash == std::string::npos ? from : from.substr(0, slash)) + loc;
}

const char *rollback_reason(const BootHealth &h) {
  if (!h.essential) return "the display or the board did not start";
  if (!h.storage) return "the storage did not start";
  if (!h.ui) return "the pages did not start";
  return nullptr;
}

const char *install_blocker(const Quiet &q) {
  if (q.brew_locked || q.manual_locked) return "the machine may be running: check it first";
  if (q.brew_busy || q.manual_active || q.ble_running) return "a brew is running: update after it";
  return nullptr;
}

}  // namespace xbp::ota
