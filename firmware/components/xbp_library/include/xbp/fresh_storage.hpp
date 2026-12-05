// Fresh-install storage (ADR-038). Portable: the firmware feeds it raw partition blocks and the LittleFS mount;
// the host tests feed it buffers and an in-memory file system.
//
// Two decisions, both made before anything is written:
//
// 1. Partition: may the data partition be formatted? Only when nothing on it can be anyone's data:
//    - Blank: every byte is 0xFF, as a full flash erase (the web installer) leaves it.
//    - InterruptedInit: a first format by this firmware was cut by a power loss. Before its first format the
//      firmware writes a FreshMark into the LAST block (LittleFS's format touches only blocks 0 and 1). So:
//      blocks 2 .. n-2 all 0xFF, and the last block is exactly a valid FreshMark followed by 0xFF. Or, when the cut
//      came while the mark itself was being written: blocks 0 .. n-2 all 0xFF and the last block a torn mark (each
//      byte keeps every 1-bit of the mark), followed by 0xFF.
//    - InUse: anything else, including any file system that fails to mount. Never formatted (ADR-014): the panel
//      keeps the read-only recovery path.
//
// 2. Library: once the partition is mounted read-write and the store is open, what does the first start do?
//    - Existing: the marker file is there, or the store already has recipes.
//    - Migrated: a Rev 3 library file was found and migrated, all or nothing (as before).
//    - StartedEmpty: no Rev 3 library file exists at all: an empty library is started and the marker written,
//      so a later start never "migrates" again.
//    - Failed: a Rev 3 file exists but could not be read or migrated. Nothing is marked; the caller falls back to
//      the read-only library exactly as before, and the next start tries again.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

#include "xbp/fs.hpp"
#include "xbp/library_store.hpp"
#include "xbp/rev3_import.hpp"

namespace xbp::lib {

// ---- 1. partition ------------------------------------------------------------------------------------------------

enum class Medium : uint8_t { Blank, InterruptedInit, InUse };
const char *medium_name(Medium m);

// The record written at the start of the last block before the first format: 16-byte magic, format version,
// block size, block count, CRC-32 of the first 28 bytes. 32 bytes; the rest of the block stays 0xFF.
constexpr size_t kFreshMarkSize = 32;
std::array<uint8_t, kFreshMarkSize> fresh_mark(uint32_t block_size, uint32_t block_count);

// Feed every block in any order (each exactly once); result() is only meaningful after all were fed.
class MediumScan {
 public:
  MediumScan(uint32_t block_size, uint32_t block_count) : bs_(block_size), n_(block_count) {}
  void block(uint32_t index, const uint8_t *data);
  Medium result() const;
  uint32_t blocks_seen() const { return seen_; }
  bool mark_exact() const { return last_is_mark_; }  // the last block holds exactly a complete mark

 private:
  uint32_t bs_, n_, seen_ = 0;
  bool all_blank_ = true;     // every byte so far is 0xFF
  bool first_blank_ = true;   // blocks 0 and 1
  bool middle_blank_ = true;  // blocks 2 .. n-2
  bool last_is_mark_ = false;
  bool last_is_torn_mark_ = false;
};

// The raw data partition, below the file system (esp_partition on the panel, a RAM flash model in the tests).
class RawPartition {
 public:
  virtual ~RawPartition() = default;
  virtual uint32_t size() const = 0;
  virtual bool read(uint32_t offset, uint8_t *out, size_t n) = 0;
  virtual bool write(uint32_t offset, const uint8_t *data, size_t n) = 0;  // into erased bytes only
  virtual bool erase(uint32_t offset, size_t n) = 0;                       // whole blocks
};

struct FreshInit {
  bool scanned = false;
  Medium medium = Medium::InUse;
  bool formatted = false;
  bool mark_cleared = false;
};

// Called only after the file system failed to mount. Reads every block (writes nothing) and classifies the
// partition. Blank: writes the fresh-init mark into the last block, then formats. InterruptedInit: formats again.
// InUse, a read error, or a failed mark write: nothing at all is written. After a successful format the mark is
// erased. `format` formats the partition as LittleFS (which writes blocks 0 and 1 only).
FreshInit init_blank_partition(RawPartition &part, uint32_t block_size, const std::function<bool()> &format);

// ---- 2. library --------------------------------------------------------------------------------------------------

struct FirstBoot {
  enum class Outcome : uint8_t { Existing, Migrated, StartedEmpty, Failed } outcome = Outcome::Failed;
  const char *source = "none";  // "/library.json", "/library.json.bak", "flash", "none"
  size_t file_bytes = 0;
  Rev3Report rev3;
  Err store_err = Err::Ok;
};
const char *outcome_name(FirstBoot::Outcome o);

// `disk`: the mounted partition (Rev 3 files at its root). `store`: already opened read-write on `lib_dir`.
// `marker`: the marker file path (inside lib_dir). Writes only the store and the marker (via a .tmp copy).
FirstBoot first_boot(Fs &disk, Store &store, const std::string &marker);

}  // namespace xbp::lib
