// The recipe library on flash (STORAGE_FORMAT.md §3, ADR-014). Portable, host-tested with power cuts.
//
// Files in `dir`:
//   seg_NNN.bin  up to 32 records each; the records are the truth.
//   index.bin    one row per recipe (id, revision, segment, slot, flags, list summary, name, search key), so
//                opening and the list never read every recipe.
//   import.pending  present only while a migration is being written.
// Every file: 20-byte header (magic, format, count, generation, payload length, CRC-32) + payload.
//
// Safety rules:
//   - A file is written as name.tmp (flushed and closed), then name → name.bak, then name.tmp → name.
//   - On opening, each file is read from the newest valid copy (main, or a complete .tmp with a higher
//     generation, else .bak). A damaged main copy is kept as name.bad and counted in Status; nothing is ever
//     formatted, and nothing is repaired without being reported.
//   - The index is checked against each segment's generation; a stale index is rebuilt from the segments.
//   - An interrupted migration (import.pending still there) is rolled back to an empty library; the source
//     file is never touched by this store.
//   - read_only: nothing is written, renamed or removed; recovery picks the copy to read and reports it.
#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "xbp/fs.hpp"
#include "xbp/psram_alloc.hpp"
#include "xbp/recipe.hpp"

namespace xbp::lib {

constexpr int kSegmentRecipes = 32;
constexpr int kMaxSegments = 32;  // 1,024 recipes: the 500-recipe stress test fits with room

enum class Err : uint8_t { Ok, ReadOnly, NotOpen, NotFound, Io, Damaged, Full, Invalid, NotEmpty };
const char *err_name(Err e);

struct Status {
  bool open = false, read_only = false;
  bool index_rebuilt = false;      // index missing, damaged or stale: rebuilt from the segments
  bool import_rolled_back = false;
  int from_tmp = 0;                // complete newer copies promoted
  int from_bak = 0;                // main copy damaged or missing, backup used (reported to the owner)
  int damaged = 0;                 // no valid copy at all: those recipes are listed but cannot be opened or saved
  int write_failures = 0;
};

// One recipe as the list needs it (kept in PSRAM).
struct Row {
  Id id;
  uint32_t revision = 0;
  uint16_t seg = 0;
  uint8_t slot = 0;
  uint8_t flags = 0;  // RecipeFlag
  Kind kind = Kind::Grind;
  Origin origin = Origin::Created;
  uint8_t grind = 0, cup = 0, n_pours = 0;
  uint16_t dose_dg = 0, water_dml = 0, temp_dc = 0;  // temp: first pour
  uint32_t color = 0, last_used = 0;
  uint16_t use_count = 0;
  uint32_t name_off = 0, key_off = 0;
  uint16_t name_len = 0, key_len = 0;
};

class Store {
 public:
  Err open(Fs &fs, const std::string &dir, bool read_only);
  const Status &status() const { return st_; }
  size_t size() const { return rows_.size(); }
  const Row &row(size_t i) const { return rows_[i]; }
  std::string_view name(size_t i) const { return {text_.data() + rows_[i].name_off, rows_[i].name_len}; }
  std::string_view key(size_t i) const { return {text_.data() + rows_[i].key_off, rows_[i].key_len}; }
  int find(const Id &id) const;  // row index or -1

  Err load(const Id &id, Recipe &out);
  // Insert (new id) or update. On success r.revision is the saved revision (old + 1 for an update).
  Err put(Recipe &r);
  Err remove(const Id &id);
  // Migration into an empty library as one step (rolled back if interrupted). Streamed: begin, add each recipe,
  // end; only one segment of records is held at a time. abort() leaves the library empty again.
  Err import_begin();
  Err import_add(const Recipe &r);
  Err import_end();
  void import_abort();
  Err import_all(const std::vector<Recipe> &recipes);  // begin + add + end, abort on any failure
  // Removes every recipe whose flags include `flag` (kTestData before the account is linked). Segment by segment,
  // each save atomic; a record that cannot be read is kept, never removed blindly.
  Err remove_flagged(uint8_t flag, int &removed);

  // Rows matching the query, best first (ties keep the stored order). Empty query: all rows.
  void search(const char *query, std::vector<int> &out) const;

  size_t text_bytes() const { return text_.capacity(); }

 private:
  struct Seg {
    uint32_t gen = 0;
    uint16_t count = 0;
    bool damaged = false;
  };
  enum class Got : uint8_t { Main, Tmp, Bak, Missing, Damaged };

  std::string path(const char *name) const { return dir_ + "/" + name; }
  std::string seg_path(int s) const;
  Got load_checked(const std::string &base, const char magic[4], Bytes &file);
  bool write_checked(const std::string &base, const char magic[4], uint16_t count, uint32_t gen,
                     const Bytes &payload);
  Err load_segment(int s, std::vector<Bytes> &records);
  Err save_segment(int s, const std::vector<Bytes> &records);
  void rows_from_segment(int s, const std::vector<Bytes> &records);
  bool rebuild_index();
  bool parse_index(const Bytes &file);
  bool save_index();
  void compact_text();
  void remove_library_files();

  Fs *fs_ = nullptr;
  std::string dir_;
  bool ro_ = true;
  bool sync_rows_ = true;  // off while open() rebuilds rows itself
  Status st_;
  uint32_t next_gen_ = 1;
  std::vector<Seg> segs_;
  std::vector<Row, PsramAlloc<Row>> rows_;
  std::vector<char, PsramAlloc<char>> text_;
  // migration in progress
  bool importing_ = false;
  int import_seg_ = 0;
  std::vector<Bytes> chunk_;
  std::vector<Id, PsramAlloc<Id>> import_ids_;
};

}  // namespace xbp::lib
