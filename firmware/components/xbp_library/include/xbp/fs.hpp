// The few file operations the library store needs (ADR-014). The firmware uses PosixFs over the LittleFS VFS
// mount; the host tests use an in-memory file system that can cut the power after any operation.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "xbp/psram_alloc.hpp"

namespace xbp::lib {

using Bytes = std::vector<uint8_t, PsramAlloc<uint8_t>>;

class Fs {
 public:
  virtual ~Fs() = default;
  virtual bool read(const std::string &path, Bytes &out) = 0;  // false: missing or unreadable
  // The first `n` bytes (fewer if the file is shorter). Opening the library reads only segment headers.
  virtual bool read_prefix(const std::string &path, size_t n, Bytes &out) = 0;
  virtual bool exists(const std::string &path) = 0;
  // Creates or truncates, writes everything, flushes to flash (fsync) and closes. false: not all written.
  virtual bool write(const std::string &path, const uint8_t *data, size_t n) = 0;
  virtual bool rename(const std::string &from, const std::string &to) = 0;  // `to` must not exist
  virtual bool remove(const std::string &path) = 0;
  virtual bool mkdir(const std::string &path) = 0;  // true if it exists afterwards
};

// stdio/POSIX over a mounted file system. Every path is `root` + path.
class PosixFs : public Fs {
 public:
  explicit PosixFs(std::string root) : root_(std::move(root)) {}
  bool read(const std::string &path, Bytes &out) override;
  bool read_prefix(const std::string &path, size_t n, Bytes &out) override;
  bool exists(const std::string &path) override;
  bool write(const std::string &path, const uint8_t *data, size_t n) override;
  bool rename(const std::string &from, const std::string &to) override;
  bool remove(const std::string &path) override;
  bool mkdir(const std::string &path) override;

 private:
  std::string root_;
};

// Files kept in RAM (PSRAM on the panel). N3 read-only stage: the Rev 3 library is migrated into a store on this,
// so the panel shows it with the real store code while nothing is written to flash.
class RamFs : public Fs {
 public:
  bool read(const std::string &path, Bytes &out) override;
  bool read_prefix(const std::string &path, size_t n, Bytes &out) override;
  bool exists(const std::string &path) override;
  bool write(const std::string &path, const uint8_t *data, size_t n) override;
  bool rename(const std::string &from, const std::string &to) override;
  bool remove(const std::string &path) override;
  bool mkdir(const std::string &path) override;
  void clear();
  size_t bytes() const;

 private:
  struct File {
    std::string path;
    Bytes data;
    bool dir = false;
  };
  File *find(const std::string &path);
  std::vector<File> files_;
};

}  // namespace xbp::lib
