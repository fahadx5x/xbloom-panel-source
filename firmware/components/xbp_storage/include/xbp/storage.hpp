// N3 storage on the panel (ADR-014).
//
// Read-only stage (approved by the owner 2026-11-19):
//   - The LittleFS partition "spiffs" is mounted at /data with read_only = true and format_if_mount_failed = false.
//     A failed mount leaves the partition exactly as it is; the panel then starts with demo data. (The one
//     exception, with the read-write build only: a blank partition on a new panel, ADR-038; see start().)
//   - The Rev 3 file /library.json (else its .bak) is read and migrated into a library store kept in RAM (PSRAM).
//     The UI shows that store. Nothing is written to flash.
#pragma once
#include <cstddef>
#include <cstdint>

#include "esp_err.h"
#include "sdkconfig.h"
#include "xbp/fresh_storage.hpp"
#include "xbp/library_store.hpp"
#include "xbp/rev3_import.hpp"

namespace xbp::storage {

struct MountInfo {
  bool mounted = false;
  esp_err_t err = ESP_OK;
  size_t total = 0, used = 0;
  int64_t us = 0;
};

struct LoadInfo {
  bool ok = false;
  const char *source = "none";  // "/library.json", "/library.json.bak", "synthetic", "none"
  size_t file_bytes = 0;
  lib::Rev3Report rev3;
  lib::Err store_err = lib::Err::Ok;
  int64_t read_us = 0, parse_us = 0, open_us = 0;  // parse: read the JSON and write the RAM store (streamed)
  size_t ram_bytes = 0;  // RAM file system + index text
};

esp_err_t mount_readonly();
const MountInfo &mount_info();

// Migrates the Rev 3 library from the mounted partition into the RAM store. false: nothing usable.
bool load_rev3();
const LoadInfo &load_info();

lib::Store &library();
bool library_ready();

// N3 W1 (owner approved 2026-11-19), only with CONFIG_XBP_LIBRARY_WRITE (off by default):
//   - the partition is mounted read-write, still never formatted;
//   - the Native library lives in /xbpn/lib; Rev 3's files are only ever read;
//   - the first start migrates the Rev 3 file once (a marker file records it; never again, even if every recipe is
//     later removed). When Rev 3's test-mode marker /hwtest_kept is present, every migrated recipe is flagged
//     kTestData: test data by provenance, never by name;
//   - if the mount or the library cannot be used, the panel falls back to the read-only RAM library.
// Without the switch, start() is mount_readonly() + load_rev3(), exactly the read-only stage.
//
// ADR-038 (fresh install), with the switch: if the read-write mount fails, the partition is scanned (read only).
// It is formatted only when it is Blank or InterruptedInit (lib::MediumScan); anything else is left as it is and the
// read-only path follows. After a successful mount, lib::first_boot() decides the library: existing, migrated from
// Rev 3, or a new empty library when no Rev 3 library exists.
bool start();
struct FreshInfo {
  bool scanned = false;  // the read-write mount failed and the partition was scanned
  lib::Medium medium = lib::Medium::InUse;
  bool formatted = false;
  int64_t scan_us = 0;
  lib::FirstBoot::Outcome library = lib::FirstBoot::Outcome::Failed;  // after a read-write mount
};
const FreshInfo &fresh_info();
bool writable();           // the library on screen is the one on flash, and saves are allowed
const char *mode_name();   // "flash (read-write)", "RAM (read-only)", ...
lib::Err save(lib::Recipe &r);        // insert or update, timed
lib::Err remove(const lib::Id &id);   // timed; a recipe in the account keeps a hidden marker (B4, D34)
lib::Id new_id();                     // a new recipe's id: 128 random bits (hardware RNG)
bool reopen_flash();       // opens the flash library again, as a restart would
struct SaveStats {
  uint32_t saves = 0, failures = 0, max_us = 0;
  uint64_t total_us = 0;
};
const SaveStats &save_stats();
// N4 (B1): the machine command ledger, /xbpn/ledger.txt, one line per entry. Each line is flushed and synced before
// the command it records is sent; past 16 KB the file becomes ledger.old (the older one is dropped).
bool ledger_append(const char *line);  // false: not written (read-only build or a write error): send nothing

// B2/B3: small Native files in /xbpn (settings, schedules, history). `name` is a plain file name. A write replaces
// the file safely (a power cut leaves the old or the new copy whole); only with the read-write mount.
bool small_read(const char *name, std::string &out);
bool small_write(const char *name, const std::string &data);

void print_status();  // console "lib"

}  // namespace xbp::storage
