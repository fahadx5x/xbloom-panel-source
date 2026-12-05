#include "xbp/storage.hpp"

#include <cctype>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>

#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include "esp_heap_caps.h"
#include "esp_littlefs.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "sdkconfig.h"
#include "xbp/fresh_storage.hpp"
#include "xbp/fs.hpp"
#include "xbp/record_codec.hpp"

namespace xbp::storage {
namespace {
constexpr const char *TAG = "storage";
constexpr const char *kLabel = "spiffs";
constexpr const char *kMount = "/data";

MountInfo g_mount;
LoadInfo g_load;
lib::RamFs g_ram;
lib::Store g_store;
bool g_ready = false;
const char *g_mode = "RAM (read-only)";
bool g_flash = false;  // the store on screen is the flash library (saves allowed)
bool g_rw = false;     // the partition is mounted read-write (CONFIG_XBP_LIBRARY_WRITE)

int64_t now() { return esp_timer_get_time(); }

// Replaces the RAM library through the store's own streamed migration (one recipe in memory at a time; holding
// 500 decoded recipes at once took internal RAM down to 9 KB on the panel, 2026-11-19). A RAM library is never
// saved: writing is off until the flash library is opened again.
bool begin_fill() {
  g_ready = false;
  g_flash = false;
  g_mode = "RAM (read-only)";
  g_ram.clear();
  return g_store.open(g_ram, "/lib", false) == lib::Err::Ok && g_store.import_begin() == lib::Err::Ok;
}
bool add(lib::Recipe &r) { return (g_load.store_err = g_store.import_add(r)) == lib::Err::Ok; }
bool end_fill(bool ok) {
  if (ok) g_load.store_err = g_store.import_end();
  if (!ok || g_load.store_err != lib::Err::Ok) {
    g_store.import_abort();
    return false;
  }
  const int64_t t0 = now();
  if (g_store.open(g_ram, "/lib", false) != lib::Err::Ok) return false;  // as a restart would: index, then rows
  g_load.open_us = now() - t0;
  g_load.ram_bytes = g_ram.bytes() + g_store.text_bytes();
  g_ready = true;
  return true;
}


}  // namespace

esp_err_t mount_readonly() {
  esp_vfs_littlefs_conf_t c = {};
  c.base_path = kMount;
  c.partition_label = kLabel;
  c.format_if_mount_failed = false;  // never: a failed mount leaves the owner's data as it is
  c.read_only = true;                // N3 read-only stage: the VFS has no write, rename or remove at all
  c.dont_mount = false;
  c.grow_on_mount = false;           // growing writes to the partition
  const int64_t t0 = now();
  g_mount.err = esp_vfs_littlefs_register(&c);
  g_mount.us = now() - t0;
  g_mount.mounted = g_mount.err == ESP_OK;
  if (g_mount.mounted) esp_littlefs_info(kLabel, &g_mount.total, &g_mount.used);
  ESP_LOGI(TAG, "LittleFS '%s' read-only at %s: %s in %lld ms (%u of %u KB used)", kLabel, kMount,
           esp_err_to_name(g_mount.err), g_mount.us / 1000, (unsigned)(g_mount.used / 1024),
           (unsigned)(g_mount.total / 1024));
  return g_mount.err;
}

const MountInfo &mount_info() { return g_mount; }

bool load_rev3() {
  g_load = LoadInfo();
  if (!g_mount.mounted) return false;
  lib::PosixFs disk(kMount);  // reads only: the mount itself is read-only
  for (const char *src : {"/library.json", "/library.json.bak"}) {
    lib::Bytes file;
    int64_t t0 = now();
    if (!disk.read(src, file)) continue;
    g_load.read_us = now() - t0;
    g_load.file_bytes = file.size();
    t0 = now();
    if (!begin_fill()) return false;
    const bool ok = end_fill(lib::import_rev3(file.data(), file.size(), add, g_load.rev3));
    g_load.parse_us = now() - t0;  // read the JSON, convert and write into the RAM store, all streamed
    ESP_LOGI(TAG, "%s: %u bytes, %s (%d recipes)", src, (unsigned)file.size(), ok ? "migrated" : g_load.rev3.error.c_str(),
             g_load.rev3.imported);
    if (ok) {
      g_load.source = src;
      return g_load.ok = true;
    }
  }
  return false;
}


// ---- N3 W1: the library on flash --------------------------------------------------------------------------------
namespace {
constexpr const char *kLibDir = "/xbpn/lib";
constexpr const char *kMigrated = "/xbpn/lib/migrated.txt";  // the migration ran once: never again automatically
const char *g_dir = kLibDir;  // the flash library on screen
SaveStats g_saves;

// The flash file system, with a test hook: restart the chip right after the n-th mutating operation, as a power cut
// at that point would leave it (each write is flushed and synced before it returns).
class CrashFs : public lib::Fs {
 public:
  explicit CrashFs(lib::Fs &inner) : in_(inner) {}
  bool read(const std::string &p, lib::Bytes &o) override { return in_.read(p, o); }
  bool read_prefix(const std::string &p, size_t n, lib::Bytes &o) override { return in_.read_prefix(p, n, o); }
  bool exists(const std::string &p) override { return in_.exists(p); }
  bool write(const std::string &p, const uint8_t *d, size_t n) override { return after(in_.write(p, d, n), "write", p); }
  bool rename(const std::string &a, const std::string &b) override { return after(in_.rename(a, b), "rename", a); }
  bool remove(const std::string &p) override { return after(in_.remove(p), "remove", p); }
  bool mkdir(const std::string &p) override { return in_.mkdir(p); }
  int budget = 0;  // 0 = off

 private:
  bool after(bool ok, const char *what, const std::string &p) {
    (void)what, (void)p;
    return ok;
  }
  lib::Fs &in_;
};
lib::PosixFs g_disk(kMount);
CrashFs g_cfs(g_disk);

bool open_flash() {
  g_ready = false;
  const int64_t t0 = now();
  if (!g_disk.mkdir("/xbpn") || g_store.open(g_cfs, g_dir, false) != lib::Err::Ok) return false;
  g_load.open_us = now() - t0;
  g_ready = true;
  return true;
}

FreshInfo g_fresh;

#if CONFIG_XBP_LIBRARY_WRITE
// ADR-038, a new panel. Called only after the read-write mount failed. The whole partition is read (never written)
// and classified. It is formatted only when nothing on it can be anyone's data: Blank (a full erase), or
// InterruptedInit (this code's own first format, cut by a power loss). Anything else stays exactly as it is and the
// read-only recovery path takes over (ADR-014). The decision and the write order are lib::init_blank_partition,
// the same code the host tests run against real LittleFS. Returns true when the partition was formatted.
class EspPartition : public lib::RawPartition {
 public:
  explicit EspPartition(const esp_partition_t *p) : p_(p) {}
  uint32_t size() const override { return p_->size; }
  bool read(uint32_t off, uint8_t *out, size_t n) override { return esp_partition_read(p_, off, out, n) == ESP_OK; }
  bool write(uint32_t off, const uint8_t *d, size_t n) override { return esp_partition_write(p_, off, d, n) == ESP_OK; }
  bool erase(uint32_t off, size_t n) override { return esp_partition_erase_range(p_, off, n) == ESP_OK; }

 private:
  const esp_partition_t *p_;
};

bool init_blank_partition() {
  const esp_partition_t *part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, kLabel);
  // Only the user data partition of partitions.csv, unencrypted: NVS, otadata, the bootloader and the app slots can
  // never be scanned or written here (the guard of rc4-test1's first-time init, kept when ADR-038 replaced it).
  constexpr uint32_t kDataAddr = 0xC10000, kDataSize = 0x3E0000;  // partitions.csv: "spiffs" (LittleFS)
  if (!part || part->address != kDataAddr || part->size != kDataSize || part->encrypted) {
    ESP_LOGE(TAG, "read-write mount failed; partition '%s' is not the expected data partition: left as it is", kLabel);
    return false;
  }
  constexpr uint32_t kBlock = 4096;  // the LittleFS block is one flash sector (esp_littlefs)
  EspPartition raw(part);
  const int64_t t0 = now();
  const lib::FreshInit fi = lib::init_blank_partition(raw, kBlock, [] {
    const esp_err_t e = esp_littlefs_format(kLabel);  // writes blocks 0 and 1 only
    if (e != ESP_OK) ESP_LOGE(TAG, "first format failed: %s", esp_err_to_name(e));
    return e == ESP_OK;
  });
  g_fresh.scanned = fi.scanned;
  g_fresh.medium = fi.medium;
  g_fresh.formatted = fi.formatted;
  g_fresh.scan_us = now() - t0;
  ESP_LOGW(TAG, "read-write mount failed; partition '%s' is %s: %s in %lld ms%s", kLabel, lib::medium_name(fi.medium),
           fi.formatted ? "formatted for a new panel" : "left exactly as it is", g_fresh.scan_us / 1000,
           fi.formatted && !fi.mark_cleared ? " (fresh-init mark not erased; harmless)" : "");
  return fi.formatted;
}
#endif
}  // namespace

esp_err_t mount_rw() {
  esp_vfs_littlefs_conf_t c = {};
  c.base_path = kMount;
  c.partition_label = kLabel;
  c.format_if_mount_failed = false;  // never: a failed mount leaves the owner's data as it is
  c.read_only = false;
  c.dont_mount = false;
  c.grow_on_mount = false;
  const int64_t t0 = now();
  g_mount.err = esp_vfs_littlefs_register(&c);
  g_mount.us = now() - t0;
  g_mount.mounted = g_rw = g_mount.err == ESP_OK;
  if (g_mount.mounted) esp_littlefs_info(kLabel, &g_mount.total, &g_mount.used);
  ESP_LOGI(TAG, "LittleFS '%s' read-write at %s: %s in %lld ms (%u of %u KB used)", kLabel, kMount,
           esp_err_to_name(g_mount.err), g_mount.us / 1000, (unsigned)(g_mount.used / 1024),
           (unsigned)(g_mount.total / 1024));
  return g_mount.err;
}

bool start() {
#if CONFIG_XBP_LIBRARY_WRITE
  esp_err_t mounted = mount_rw();
  if (mounted != ESP_OK && init_blank_partition()) mounted = mount_rw();  // ADR-038: a new panel only
  if (mounted == ESP_OK) {
    g_load = LoadInfo();
    if (open_flash()) {
      const int64_t t0 = now();
      const lib::FirstBoot fb = lib::first_boot(g_disk, g_store, kMigrated);  // ADR-038
      g_fresh.library = fb.outcome;
      g_load.source = fb.source;
      g_load.file_bytes = fb.file_bytes;
      g_load.rev3 = fb.rev3;
      g_load.store_err = fb.store_err;
      g_load.parse_us = now() - t0;
      bool ok = fb.outcome != lib::FirstBoot::Outcome::Failed;
      if (ok && fb.outcome != lib::FirstBoot::Outcome::Existing) ok = open_flash();  // reopened as a restart would
      ESP_LOGI(TAG, "library: %s (%s) in %lld ms", lib::outcome_name(fb.outcome), fb.source, g_load.parse_us / 1000);
      if (ok) {
        g_flash = true;
        g_mode = "flash (read-write)";
        g_load.ok = true;
        return true;
      }
    }
    ESP_LOGE(TAG, "flash library not usable: falling back to the read-only RAM library");
    g_mode = "RAM (read-only, flash library not usable)";
    return load_rev3();  // the mount stays read-write, but nothing writes: g_flash is false
  }
  ESP_LOGE(TAG, "read-write mount failed (%s): trying read-only", esp_err_to_name(g_mount.err));
#endif
  if (mount_readonly() != ESP_OK) return false;
  return load_rev3();
}

bool writable() { return g_flash && g_ready; }
const char *mode_name() { return g_mode; }

lib::Err save(lib::Recipe &r) {
  if (!writable()) return lib::Err::ReadOnly;
  const int64_t t0 = now();
  const lib::Err e = g_store.put(r);
  const uint32_t us = (uint32_t)(now() - t0);
  ++g_saves.saves;
  if (e != lib::Err::Ok) ++g_saves.failures;
  g_saves.total_us += us;
  if (us > g_saves.max_us) g_saves.max_us = us;
  return e;
}
lib::Err remove(const lib::Id &id) {
  if (!writable()) return lib::Err::ReadOnly;
  const int64_t t0 = now();
  lib::Recipe r;
  lib::Err e;
  if (g_store.load(id, r) == lib::Err::Ok && !r.account_id.empty()) {
    // in the account: a hidden marker until the sync deletes it there (or, if shared, for good) - D34
    r.set(lib::kDeleted, true);
    ++r.revision;
    e = g_store.put(r);
  } else {
    e = g_store.remove(id);
  }
  const uint32_t us = (uint32_t)(now() - t0);
  ++g_saves.saves;
  if (e != lib::Err::Ok) ++g_saves.failures;
  g_saves.total_us += us;
  if (us > g_saves.max_us) g_saves.max_us = us;
  return e;
}
bool reopen_flash() {
  if (!g_rw || !open_flash()) return false;  // only after a read-write mount
  g_flash = true;
  g_mode = "flash (read-write)";
  return true;
}

const SaveStats &save_stats() { return g_saves; }
bool ledger_append(const char *line) {
#if CONFIG_XBP_LIBRARY_WRITE
  if (!g_rw || !g_disk.mkdir("/xbpn")) return false;
  const std::string p = std::string(kMount) + "/xbpn/ledger.txt", old = std::string(kMount) + "/xbpn/ledger.old";
  struct stat st;
  if (stat(p.c_str(), &st) == 0 && st.st_size > 16 * 1024) {
    unlink(old.c_str());
    rename(p.c_str(), old.c_str());
  }
  FILE *f = fopen(p.c_str(), "a");
  if (!f) return false;
  bool ok = fputs(line, f) >= 0 && fflush(f) == 0 && fsync(fileno(f)) == 0;
  ok = fclose(f) == 0 && ok;
  return ok;
#else
  (void)line;
  return false;
#endif
}
// B2/B3: small Native files in /xbpn. Replaced in three steps (new copy synced, current -> .old, new -> current), so a
// power cut leaves a whole old or new copy; the reader takes the current file, else .new, else .old.
namespace {
bool small_name_ok(const char *name) {
  if (!name || !*name || strlen(name) > 40) return false;
  for (const char *p = name; *p; ++p)
    if (!(isalnum((unsigned char)*p) || *p == '_' || *p == '.')) return false;
  return true;
}
}  // namespace
bool small_read(const char *name, std::string &out) {
  if (!g_mount.mounted || !small_name_ok(name)) return false;
  const std::string base = std::string("/xbpn/") + name;
  for (const char *sfx : {"", ".new", ".old"}) {
    lib::Bytes b;
    if (g_disk.read(base + sfx, b) && !b.empty()) {
      out.assign((const char *)b.data(), b.size());
      return true;
    }
  }
  return false;
}
bool small_write(const char *name, const std::string &data) {
#if CONFIG_XBP_LIBRARY_WRITE
  if (!g_rw || !small_name_ok(name) || !g_disk.mkdir("/xbpn")) return false;
  const std::string p = std::string("/xbpn/") + name, n = p + ".new", o = p + ".old";
  if (g_disk.exists(n)) g_disk.remove(n);
  if (!g_disk.write(n, (const uint8_t *)data.data(), data.size())) return false;
  if (g_disk.exists(o)) g_disk.remove(o);
  if (g_disk.exists(p) && !g_disk.rename(p, o)) return false;
  if (!g_disk.rename(n, p)) return false;
  g_disk.remove(o);
  return true;
#else
  (void)name;
  (void)data;
  return false;
#endif
}
lib::Id new_id() {
  lib::Id id;
  do esp_fill_random(id.b.data(), id.b.size());
  while (id.empty() || g_store.find(id) >= 0);
  return id;
}

const LoadInfo &load_info() { return g_load; }
const FreshInfo &fresh_info() { return g_fresh; }
lib::Store &library() { return g_store; }
bool library_ready() { return g_ready; }

void print_status() {
  const MountInfo &m = g_mount;
  printf("[lib] littlefs: %s, %u of %u KB used, mount %lld ms | library: %s\n", esp_err_to_name(m.err),
         (unsigned)(m.used / 1024), (unsigned)(m.total / 1024), m.us / 1000, g_mode);
  if (g_fresh.scanned)
    printf("[lib] fresh-install check: %s, %s, scan %lld ms\n", lib::medium_name(g_fresh.medium),
           g_fresh.formatted ? "formatted" : "left as it is", g_fresh.scan_us / 1000);
  if (g_rw) printf("[lib] first start: %s\n", lib::outcome_name(g_fresh.library));
  const LoadInfo &l = g_load;
  printf("[lib] source %s (%u B) | read %.1f ms, migrate into the store %.1f ms, reopen %.1f ms\n", l.source,
         (unsigned)l.file_bytes, l.read_us / 1000.0, l.parse_us / 1000.0, l.open_us / 1000.0);
  const lib::Rev3Report &r = l.rev3;
  if (l.source[0] == '/')
    printf("[lib] rev3: crc %s, entries %d, imported %d, skipped %d, rounded %d, conflicts %d, HWTEST %d\n",
           r.crc_ok ? "ok" : "BAD", r.entries, r.imported, r.skipped, r.rounded, r.conflicts, r.hwtest);
  const lib::Status &s = g_store.status();
  int test = 0;
  for (size_t i = 0; i < g_store.size(); ++i) test += (g_store.row(i).flags & lib::kTestData) != 0;
  printf("[lib] saves %u (failures %u), avg %.1f ms, max %.1f ms | test-data recipes %d\n", (unsigned)g_saves.saves,
         (unsigned)g_saves.failures, g_saves.saves ? g_saves.total_us / 1000.0 / g_saves.saves : 0.0,
         g_saves.max_us / 1000.0, test);
  printf("[lib] store: %u recipes, %s, ram %u KB | psram free %u largest %u | internal free %u\n",
         (unsigned)g_store.size(), g_ready ? "ready" : lib::err_name(l.store_err), (unsigned)(l.ram_bytes / 1024),
         (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM), (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM),
         (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
  if (s.from_bak || s.from_tmp || s.damaged || s.index_rebuilt)
    printf("[lib] recovery: tmp %d, bak %d, damaged %d, index rebuilt %d\n", s.from_tmp, s.from_bak, s.damaged,
           (int)s.index_rebuilt);
}

}  // namespace xbp::storage
