#include <algorithm>

#include "xbp/fs.hpp"

namespace xbp::lib {

RamFs::File *RamFs::find(const std::string &path) {
  for (File &f : files_)
    if (f.path == path) return &f;
  return nullptr;
}

bool RamFs::read(const std::string &path, Bytes &out) {
  const File *f = find(path);
  if (!f || f->dir) return false;
  out.assign(f->data.begin(), f->data.end());
  return true;
}

bool RamFs::read_prefix(const std::string &path, size_t n, Bytes &out) {
  const File *f = find(path);
  if (!f || f->dir) return false;
  out.assign(f->data.begin(), f->data.begin() + std::min(n, f->data.size()));
  return true;
}

bool RamFs::exists(const std::string &path) { return find(path) != nullptr; }

bool RamFs::write(const std::string &path, const uint8_t *data, size_t n) {
  File *f = find(path);
  if (f && f->dir) return false;
  if (!f) {
    files_.push_back(File{path, Bytes(), false});
    f = &files_.back();
  }
  f->data.assign(data, data + n);
  return true;
}

bool RamFs::rename(const std::string &from, const std::string &to) {
  File *f = find(from);
  if (!f || find(to)) return false;
  f->path = to;
  return true;
}

bool RamFs::remove(const std::string &path) {
  for (size_t i = 0; i < files_.size(); ++i)
    if (files_[i].path == path) {
      files_.erase(files_.begin() + i);
      return true;
    }
  return false;
}

bool RamFs::mkdir(const std::string &path) {
  if (File *f = find(path)) return f->dir;
  files_.push_back(File{path, Bytes(), true});
  return true;
}

void RamFs::clear() { files_.clear(); }

size_t RamFs::bytes() const {
  size_t n = 0;
  for (const File &f : files_) n += f.data.capacity();
  return n;
}

}  // namespace xbp::lib
