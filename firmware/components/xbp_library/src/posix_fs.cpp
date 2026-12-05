#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>

#include "xbp/fs.hpp"

#ifdef _WIN32
#include <direct.h>
#endif

namespace xbp::lib {

bool PosixFs::read(const std::string &path, Bytes &out) {
  FILE *f = std::fopen((root_ + path).c_str(), "rb");
  if (!f) return false;
  bool ok = std::fseek(f, 0, SEEK_END) == 0;
  const long n = ok ? std::ftell(f) : -1;
  ok = ok && n >= 0 && std::fseek(f, 0, SEEK_SET) == 0;
  if (ok) {
    out.resize((size_t)n);
    ok = n == 0 || std::fread(out.data(), 1, (size_t)n, f) == (size_t)n;
  }
  std::fclose(f);
  return ok;
}

bool PosixFs::read_prefix(const std::string &path, size_t n, Bytes &out) {
  FILE *f = std::fopen((root_ + path).c_str(), "rb");
  if (!f) return false;
  out.resize(n);
  const size_t got = n ? std::fread(out.data(), 1, n, f) : 0;
  const bool ok = got == n || !std::ferror(f);
  out.resize(got);
  std::fclose(f);
  return ok;
}

bool PosixFs::exists(const std::string &path) {
  struct stat st;
  return ::stat((root_ + path).c_str(), &st) == 0;
}

bool PosixFs::write(const std::string &path, const uint8_t *data, size_t n) {
  FILE *f = std::fopen((root_ + path).c_str(), "wb");
  if (!f) return false;
  bool ok = n == 0 || std::fwrite(data, 1, n, f) == n;
  ok = std::fflush(f) == 0 && ok;
#ifndef _WIN32
  ok = ::fsync(fileno(f)) == 0 && ok;
#endif
  ok = std::fclose(f) == 0 && ok;
  return ok;
}

bool PosixFs::rename(const std::string &from, const std::string &to) {
  return std::rename((root_ + from).c_str(), (root_ + to).c_str()) == 0;
}

bool PosixFs::remove(const std::string &path) { return std::remove((root_ + path).c_str()) == 0; }

bool PosixFs::mkdir(const std::string &path) {
#ifdef _WIN32
  const int r = ::_mkdir((root_ + path).c_str());
#else
  const int r = ::mkdir((root_ + path).c_str(), 0775);
#endif
  return r == 0 || errno == EEXIST || exists(path);
}

}  // namespace xbp::lib
