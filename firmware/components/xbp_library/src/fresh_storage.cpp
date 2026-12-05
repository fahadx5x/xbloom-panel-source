#include "xbp/fresh_storage.hpp"

#include <cstdio>
#include <cstring>
#include <vector>

#include "xbp/crc32.hpp"

namespace xbp::lib {

// ---- 1. partition ------------------------------------------------------------------------------------------------

namespace {
constexpr char kMagic[16] = {'X', 'B', 'P', 'N', '-', 'F', 'R', 'E', 'S', 'H', '-', 'I', 'N', 'I', 'T', '1'};
constexpr uint32_t kMarkVersion = 1;

void put32(uint8_t *p, uint32_t v) {
  for (int i = 0; i < 4; ++i) p[i] = (uint8_t)(v >> (8 * i));
}
bool all_ff(const uint8_t *p, size_t n) {
  for (size_t i = 0; i < n; ++i)
    if (p[i] != 0xFF) return false;
  return true;
}
}  // namespace

const char *medium_name(Medium m) {
  switch (m) {
    case Medium::Blank: return "blank";
    case Medium::InterruptedInit: return "interrupted first format";
    case Medium::InUse: return "in use";
  }
  return "?";
}

std::array<uint8_t, kFreshMarkSize> fresh_mark(uint32_t block_size, uint32_t block_count) {
  std::array<uint8_t, kFreshMarkSize> m;
  m.fill(0xFF);
  std::memcpy(m.data(), kMagic, sizeof kMagic);
  put32(m.data() + 16, kMarkVersion);
  put32(m.data() + 20, block_size);
  put32(m.data() + 24, block_count);
  put32(m.data() + 28, crc32(m.data(), 28));
  return m;
}

void MediumScan::block(uint32_t index, const uint8_t *data) {
  if (index >= n_) return;
  ++seen_;
  const bool blank = all_ff(data, bs_);
  all_blank_ = all_blank_ && blank;
  if (index < 2) first_blank_ = first_blank_ && blank;
  if (index >= 2 && index + 1 < n_) middle_blank_ = middle_blank_ && blank;
  if (index + 1 == n_ && bs_ >= kFreshMarkSize && all_ff(data + kFreshMarkSize, bs_ - kFreshMarkSize)) {
    const auto mark = fresh_mark(bs_, n_);
    last_is_mark_ = std::memcmp(data, mark.data(), kFreshMarkSize) == 0;
    // A torn mark write: NOR programming only clears bits, so every byte still has all of the mark's 1-bits
    // (some of its 0-bits may not have been cleared yet).
    bool superset = true;
    for (size_t i = 0; i < kFreshMarkSize; ++i) superset = superset && (data[i] & mark[i]) == mark[i];
    last_is_torn_mark_ = !last_is_mark_ && superset && !blank;
  }
}

Medium MediumScan::result() const {
  if (n_ < 4 || seen_ != n_) return Medium::InUse;  // incomplete scan or a partition too small: never format
  if (all_blank_) return Medium::Blank;
  if (middle_blank_ && last_is_mark_) return Medium::InterruptedInit;  // cut during or after the format
  // Cut while the mark itself was being written: the format had not started, so blocks 0-1 are blank too.
  if (middle_blank_ && first_blank_ && last_is_torn_mark_) return Medium::InterruptedInit;
  return Medium::InUse;
}

FreshInit init_blank_partition(RawPartition &part, uint32_t block_size, const std::function<bool()> &format) {
  FreshInit r;
  // A size that is not a whole number of blocks would leave a tail unread: never formatted.
  const uint32_t blocks = block_size && part.size() % block_size == 0 ? part.size() / block_size : 0;
  std::vector<uint8_t> buf(block_size);
  MediumScan scan(block_size, blocks);
  bool read_ok = blocks > 0;
  for (uint32_t i = 0; read_ok && i < blocks; ++i) {
    read_ok = part.read(i * block_size, buf.data(), block_size);
    if (read_ok) scan.block(i, buf.data());
  }
  r.scanned = true;
  r.medium = read_ok ? scan.result() : Medium::InUse;  // a read error is never "blank"
  if (r.medium == Medium::InUse) return r;             // never formatted (ADR-014)

  const uint32_t last = (blocks - 1) * block_size;
  if (!scan.mark_exact()) {
    // Provenance first: a power cut during the format leaves this mark, so the next start can tell that the
    // half-written blocks 0 and 1 are this code's own. Written over a blank block, or over a torn mark (programming
    // the mark again clears the remaining bits; no erase needed). Nothing is formatted unless it is written.
    const auto mark = fresh_mark(block_size, blocks);
    if (!part.write(last, mark.data(), mark.size())) return r;
  }
  if (!format()) return r;
  r.formatted = true;
  // The file system is whole (and not mounted yet), so the mark is no longer needed. If the power goes before this
  // erase, the mark stays in a block the file system treats as free: it mounts, and the mark is never read again.
  r.mark_cleared = part.erase(last, block_size);
  return r;
}

// ---- 2. library --------------------------------------------------------------------------------------------------

const char *outcome_name(FirstBoot::Outcome o) {
  switch (o) {
    case FirstBoot::Outcome::Existing: return "existing library";
    case FirstBoot::Outcome::Migrated: return "migrated from Rev 3";
    case FirstBoot::Outcome::StartedEmpty: return "new empty library";
    case FirstBoot::Outcome::Failed: return "not usable";
  }
  return "?";
}

namespace {
// The marker is written as a whole new file, then renamed: a power cut leaves either no marker (the next start
// decides again, with the same result) or the complete one.
bool write_marker(Fs &fs, const std::string &marker, const std::string &text) {
  const std::string tmp = marker + ".tmp";
  if (fs.exists(tmp) && !fs.remove(tmp)) return false;
  if (!fs.write(tmp, (const uint8_t *)text.data(), text.size())) return false;
  return fs.rename(tmp, marker);
}
}  // namespace

FirstBoot first_boot(Fs &disk, Store &store, const std::string &marker) {
  FirstBoot fb;
  if (disk.exists(marker) || store.size() > 0) {
    fb.outcome = FirstBoot::Outcome::Existing;
    fb.source = "flash";
    return fb;
  }

  // Rev 3 migration, unchanged in substance: library.json, else its .bak, all or nothing.
  const bool test_mode = disk.exists("/hwtest_kept");
  bool rev3_present = false;
  for (const char *src : {"/library.json", "/library.json.bak"}) {
    if (!disk.exists(src)) continue;
    rev3_present = true;
    Bytes file;
    if (!disk.read(src, file)) continue;  // present but unreadable: never treated as "absent"
    fb.file_bytes = file.size();
    if ((fb.store_err = store.import_begin()) != Err::Ok) return fb;  // Failed
    const bool parsed = import_rev3(file.data(), file.size(), [&](Recipe &r) {
      if (test_mode) r.set(kTestData, true);
      return (fb.store_err = store.import_add(r)) == Err::Ok;
    }, fb.rev3);
    fb.store_err = parsed ? store.import_end() : Err::Invalid;
    if (fb.store_err != Err::Ok) {
      store.import_abort();
      continue;
    }
    fb.source = src;
    char note[200];
    const int n = std::snprintf(note, sizeof note,
                                "migrated from Rev 3 %s: %d recipes%s\nRev 3 file not changed; Native writes only in "
                                "/xbpn/lib\n",
                                src, fb.rev3.imported, test_mode ? ", all flagged test data (Rev 3 test mode)" : "");
    write_marker(disk, marker, std::string(note, n > 0 ? (size_t)n : 0));  // best effort, as before (recipes > 0)
    fb.outcome = FirstBoot::Outcome::Migrated;
    return fb;
  }
  if (rev3_present) return fb;  // Failed: a Rev 3 library exists but could not be migrated; nothing marked

  // No Rev 3 library at all: a new panel (or one whose Rev 3 never saved a library). Start empty, and mark it so
  // a later start never migrates.
  if (!write_marker(disk, marker, "new library: no Rev 3 library on this partition\n")) {
    fb.store_err = Err::Io;
    return fb;  // Failed: nothing could be written; the read-only path takes over
  }
  fb.outcome = FirstBoot::Outcome::StartedEmpty;
  return fb;
}

}  // namespace xbp::lib
