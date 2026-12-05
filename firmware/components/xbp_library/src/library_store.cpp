#include "xbp/library_store.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <initializer_list>

#include "xbp/crc32.hpp"
#include "xbp/record_codec.hpp"
#include "xbp/search_key.hpp"

namespace xbp::lib {
namespace {

constexpr char kSegMagic[4] = {'X', 'B', 'P', 'S'};
constexpr char kIdxMagic[4] = {'X', 'B', 'P', 'I'};
constexpr uint16_t kFormat = 1;
constexpr size_t kHeader = 20;

uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
uint32_t rd32(const uint8_t *p) { return rd16(p) | ((uint32_t)rd16(p + 2) << 16); }
void wr16(uint8_t *p, uint16_t v) { p[0] = v & 0xFF, p[1] = v >> 8; }
void wr32(uint8_t *p, uint32_t v) { wr16(p, v & 0xFFFF), wr16(p + 2, v >> 16); }
void put16(Bytes &b, uint16_t v) { b.push_back(v & 0xFF), b.push_back(v >> 8); }
void put32(Bytes &b, uint32_t v) { put16(b, v & 0xFFFF), put16(b, v >> 16); }

struct Header {
  uint16_t count = 0;
  uint32_t gen = 0;
};
// Magic, format, length and CRC all right.
bool valid(const Bytes &f, const char magic[4], Header &h) {
  if (f.size() < kHeader || std::memcmp(f.data(), magic, 4) != 0 || rd16(f.data() + 4) != kFormat) return false;
  if (rd32(f.data() + 12) != f.size() - kHeader) return false;
  uint32_t c = crc32_feed(0xFFFFFFFFu, f.data(), 16);
  c = ~crc32_feed(c, f.data() + kHeader, f.size() - kHeader);
  if (c != rd32(f.data() + 16)) return false;
  h.count = rd16(f.data() + 6), h.gen = rd32(f.data() + 8);
  return true;
}

}  // namespace

const char *err_name(Err e) {
  switch (e) {
    case Err::Ok: return "ok";
    case Err::ReadOnly: return "read-only";
    case Err::NotOpen: return "not open";
    case Err::NotFound: return "not found";
    case Err::Io: return "write failed";
    case Err::Damaged: return "damaged";
    case Err::Full: return "full";
    case Err::Invalid: return "invalid";
    case Err::NotEmpty: return "not empty";
  }
  return "?";
}

std::string Store::seg_path(int s) const {
  char b[16];
  std::snprintf(b, sizeof b, "seg_%03d.bin", s);
  return path(b);
}

Store::Got Store::load_checked(const std::string &base, const char magic[4], Bytes &file) {
  const std::string tmp = base + ".tmp", bak = base + ".bak", bad = base + ".bad";
  Bytes m, t;
  Header hm, ht;
  const bool has_m = fs_->read(base, m), has_t = fs_->read(tmp, t);
  const bool ok_m = has_m && valid(m, magic, hm), ok_t = has_t && valid(t, magic, ht);
  if (ok_t && (!ok_m || ht.gen > hm.gen)) {  // a complete newer copy: the write finished, the renames did not
    if (!ro_) {
      if (has_m) {
        const std::string &aside = ok_m ? bak : bad;
        if (fs_->exists(aside)) fs_->remove(aside);
        fs_->rename(base, aside);
      }
      fs_->rename(tmp, base);
    }
    ++st_.from_tmp;
    file = std::move(t);
    return Got::Tmp;
  }
  if (ok_m) {
    if (!ro_ && has_t) fs_->remove(tmp);  // torn or older: never complete, nothing to keep
    file = std::move(m);
    return Got::Main;
  }
  Bytes b;
  Header hb;
  const bool has_b = fs_->read(bak, b);
  if (has_b && valid(b, magic, hb)) {
    if (!ro_) {
      if (has_m) {  // keep the damaged copy for inspection
        if (fs_->exists(bad)) fs_->remove(bad);
        fs_->rename(base, bad);
      }
      if (has_t) fs_->remove(tmp);
      if (fs_->write(tmp, b.data(), b.size())) fs_->rename(tmp, base);
    }
    ++st_.from_bak;
    file = std::move(b);
    return Got::Bak;
  }
  if (!has_m && !has_t && !has_b) return Got::Missing;
  return Got::Damaged;
}

bool Store::write_checked(const std::string &base, const char magic[4], uint16_t count, uint32_t gen,
                          const Bytes &payload) {
  Bytes f;
  f.reserve(kHeader + payload.size());
  f.resize(kHeader);
  f.insert(f.end(), payload.begin(), payload.end());
  std::memcpy(f.data(), magic, 4);
  wr16(f.data() + 4, kFormat), wr16(f.data() + 6, count), wr32(f.data() + 8, gen);
  wr32(f.data() + 12, (uint32_t)payload.size());
  uint32_t c = crc32_feed(0xFFFFFFFFu, f.data(), 16);
  wr32(f.data() + 16, ~crc32_feed(c, payload.data(), payload.size()));
  const std::string tmp = base + ".tmp", bak = base + ".bak";
  bool ok = !fs_->exists(tmp) || fs_->remove(tmp);
  ok = ok && fs_->write(tmp, f.data(), f.size());
  if (ok && fs_->exists(base)) ok = (!fs_->exists(bak) || fs_->remove(bak)) && fs_->rename(base, bak);
  ok = ok && fs_->rename(tmp, base);
  if (!ok) ++st_.write_failures;
  return ok;
}

Err Store::load_segment(int s, std::vector<Bytes> &records) {
  records.clear();
  Bytes f;
  const Got g = load_checked(seg_path(s), kSegMagic, f);
  if (g == Got::Missing) {
    if (s < (int)segs_.size() && segs_[s].count) {
      segs_[s].damaged = true;
      return Err::Damaged;
    }
    return Err::Ok;
  }
  Header h;
  if (g == Got::Damaged || !valid(f, kSegMagic, h)) {
    if (s < (int)segs_.size()) segs_[s].damaged = true;
    return Err::Damaged;
  }
  size_t at = kHeader;
  for (int i = 0; i < h.count; ++i) {
    if (f.size() - at < 2) return Err::Damaged;
    const size_t n = rd16(f.data() + at);
    at += 2;
    if (f.size() - at < n) return Err::Damaged;
    records.emplace_back(f.begin() + at, f.begin() + at + n);
    at += n;
  }
  if (s >= (int)segs_.size()) segs_.resize(s + 1);
  // Read from another copy than the index knows (a backup after damage, a promoted .tmp): the rows follow.
  const bool moved = sync_rows_ && (segs_[s].gen != h.gen || segs_[s].count != h.count);
  segs_[s].gen = h.gen, segs_[s].count = h.count, segs_[s].damaged = false;
  if (h.gen >= next_gen_) next_gen_ = h.gen + 1;
  if (moved) {
    rows_from_segment(s, records);
    st_.index_rebuilt = true;
    if (!ro_) save_index();
  }
  return Err::Ok;
}

Err Store::save_segment(int s, const std::vector<Bytes> &records) {
  Bytes p;
  size_t n = 0;
  for (const Bytes &r : records) n += 2 + r.size();
  p.reserve(n);
  for (const Bytes &r : records) {
    put16(p, (uint16_t)r.size());
    p.insert(p.end(), r.begin(), r.end());
  }
  const uint32_t gen = next_gen_++;
  if (!write_checked(seg_path(s), kSegMagic, (uint16_t)records.size(), gen, p)) return Err::Io;
  if (s >= (int)segs_.size()) segs_.resize(s + 1);
  segs_[s].gen = gen, segs_[s].count = (uint16_t)records.size(), segs_[s].damaged = false;
  return Err::Ok;
}

void Store::rows_from_segment(int s, const std::vector<Bytes> &records) {
  rows_.erase(std::remove_if(rows_.begin(), rows_.end(), [s](const Row &r) { return r.seg == s; }), rows_.end());
  auto at = std::lower_bound(rows_.begin(), rows_.end(), s, [](const Row &r, int seg) { return r.seg < seg; });
  const size_t pos = at - rows_.begin();
  std::vector<Row, PsramAlloc<Row>> fresh;
  fresh.reserve(records.size());
  Recipe rec;
  for (size_t i = 0; i < records.size(); ++i) {
    if (!decode(records[i].data(), records[i].size(), rec)) {  // CRC fine but unreadable: a newer, unknown form
      ++st_.damaged;
      continue;
    }
    Row r;
    r.id = rec.id, r.revision = rec.revision, r.seg = (uint16_t)s, r.slot = (uint8_t)i, r.flags = rec.flags;
    r.kind = rec.kind, r.origin = rec.origin, r.grind = rec.grind, r.cup = rec.cup, r.n_pours = (uint8_t)rec.pours.size(), r.dose_dg = rec.dose_dg;
    const uint32_t w = rec.water_dml();
    r.water_dml = (uint16_t)std::min<uint32_t>(w, 0xFFFF);
    r.temp_dc = rec.pours.empty() ? 0 : rec.pours[0].temp_dc;
    r.color = rec.color, r.last_used = rec.last_used, r.use_count = rec.use_count;
    const std::string k = search_key(rec.name.c_str());
    r.name_off = (uint32_t)text_.size(), r.name_len = (uint16_t)rec.name.size();
    text_.insert(text_.end(), rec.name.begin(), rec.name.end());
    r.key_off = (uint32_t)text_.size(), r.key_len = (uint16_t)std::min<size_t>(k.size(), 0xFFFF);
    text_.insert(text_.end(), k.begin(), k.begin() + r.key_len);
    fresh.push_back(r);
  }
  rows_.insert(rows_.begin() + pos, fresh.begin(), fresh.end());
  compact_text();
}

void Store::compact_text() {
  size_t live = 0;
  for (const Row &r : rows_) live += r.name_len + r.key_len;
  if (text_.size() < 4096 || text_.size() < 2 * live) return;
  std::vector<char, PsramAlloc<char>> t;
  t.reserve(live + live / 4);
  for (Row &r : rows_) {
    const uint32_t n = (uint32_t)t.size();
    t.insert(t.end(), text_.begin() + r.name_off, text_.begin() + r.name_off + r.name_len);
    const uint32_t k = (uint32_t)t.size();
    t.insert(t.end(), text_.begin() + r.key_off, text_.begin() + r.key_off + r.key_len);
    r.name_off = n, r.key_off = k;
  }
  text_.swap(t);
}

bool Store::save_index() {
  Bytes p;
  p.reserve(2 + segs_.size() * 6 + rows_.size() * 64 + text_.size());
  put16(p, (uint16_t)segs_.size());
  for (const Seg &s : segs_) put32(p, s.gen), put16(p, s.count);
  for (size_t i = 0; i < rows_.size(); ++i) {
    const Row &r = rows_[i];
    p.insert(p.end(), r.id.b.begin(), r.id.b.end());
    put32(p, r.revision), put16(p, r.seg), p.push_back(r.slot), p.push_back(r.flags);
    p.push_back((uint8_t)r.kind), p.push_back((uint8_t)r.origin), p.push_back(r.grind), p.push_back(r.cup), p.push_back(r.n_pours);
    put16(p, r.dose_dg), put16(p, r.water_dml), put16(p, r.temp_dc);
    put32(p, r.color), put32(p, r.last_used), put16(p, r.use_count);
    const std::string_view n = name(i), k = key(i);
    put16(p, (uint16_t)n.size()), p.insert(p.end(), n.begin(), n.end());
    put16(p, (uint16_t)k.size()), p.insert(p.end(), k.begin(), k.end());
  }
  return write_checked(path("index.bin"), kIdxMagic, (uint16_t)rows_.size(), next_gen_ - 1, p);
}

bool Store::parse_index(const Bytes &f) {
  Header h;
  if (!valid(f, kIdxMagic, h)) return false;
  const uint8_t *p = f.data() + kHeader, *end = f.data() + f.size();
  auto need = [&](size_t n) { return (size_t)(end - p) >= n; };
  if (!need(2)) return false;
  const uint16_t nseg = rd16(p);
  p += 2;
  if (nseg > kMaxSegments || !need((size_t)nseg * 6)) return false;
  segs_.assign(nseg, Seg());
  for (Seg &s : segs_) s.gen = rd32(p), s.count = rd16(p + 4), p += 6;
  rows_.clear(), text_.clear();
  rows_.reserve(h.count);
  for (int i = 0; i < h.count; ++i) {
    if (!need(16 + 29 + 4)) return false;
    Row r;
    std::memcpy(r.id.b.data(), p, 16), p += 16;
    r.revision = rd32(p), r.seg = rd16(p + 4), r.slot = p[6], r.flags = p[7], p += 8;
    if (p[0] > (uint8_t)Kind::WaterOnly || p[1] > (uint8_t)Origin::Starter) return false;
    r.kind = (Kind)p[0], r.origin = (Origin)p[1], r.grind = p[2], r.cup = p[3], r.n_pours = p[4], p += 5;
    r.dose_dg = rd16(p), r.water_dml = rd16(p + 2), r.temp_dc = rd16(p + 4), p += 6;
    r.color = rd32(p), r.last_used = rd32(p + 4), r.use_count = rd16(p + 8), p += 10;
    if (r.seg >= nseg) return false;
    for (int part = 0; part < 2; ++part) {
      if (!need(2)) return false;
      const uint16_t n = rd16(p);
      p += 2;
      if (!need(n)) return false;
      (part ? r.key_off : r.name_off) = (uint32_t)text_.size();
      (part ? r.key_len : r.name_len) = n;
      text_.insert(text_.end(), p, p + n);
      p += n;
    }
    rows_.push_back(r);
  }
  if (h.gen >= next_gen_) next_gen_ = h.gen + 1;
  return p == end;
}

bool Store::rebuild_index() {
  segs_.clear(), rows_.clear(), text_.clear();
  std::vector<Bytes> recs;
  for (int s = 0; s < kMaxSegments; ++s) {
    const std::string b = seg_path(s);
    if (!fs_->exists(b) && !fs_->exists(b + ".tmp") && !fs_->exists(b + ".bak")) break;  // segments are never removed
    segs_.resize(s + 1);
    if (load_segment(s, recs) != Err::Ok) {
      segs_[s].damaged = true;
      ++st_.damaged;
      continue;
    }
    rows_from_segment(s, recs);
  }
  return true;
}

Err Store::open(Fs &fs, const std::string &dir, bool read_only) {
  fs_ = &fs, dir_ = dir, ro_ = read_only;
  st_ = Status();
  st_.read_only = read_only;
  next_gen_ = 1;
  importing_ = false, import_seg_ = 0;
  chunk_.clear(), import_ids_.clear();
  segs_.clear(), rows_.clear(), text_.clear();
  rows_.reserve(kSegmentRecipes * 4);
  text_.reserve(16 * 1024);
  if (!ro_ && !fs.mkdir(dir)) return Err::Io;
  sync_rows_ = false;
  struct On {
    bool &b;
    ~On() { b = true; }
  } on{sync_rows_};

  if (fs.exists(path("import.pending"))) {  // a migration that did not finish: the library stays empty
    st_.import_rolled_back = true;
    if (!ro_) {
      remove_library_files();
      if (!fs.remove(path("import.pending"))) return Err::Io;
    }
    st_.open = true;
    return Err::Ok;
  }

  Bytes idx;
  const Got gi = load_checked(path("index.bin"), kIdxMagic, idx);
  const bool have_index = (gi == Got::Main || gi == Got::Tmp || gi == Got::Bak) && parse_index(idx);
  if (have_index) {
    // Cheap check: each segment's header generation against the index; a mismatch reloads that segment only.
    std::vector<Bytes> recs;
    const int known = (int)segs_.size();
    for (int s = 0; s < kMaxSegments; ++s) {
      const std::string b = seg_path(s);
      const bool exists = fs.exists(b), tmp = fs.exists(b + ".tmp");
      if (s >= known && !exists && !tmp && !fs.exists(b + ".bak")) break;
      bool stale = tmp || s >= known;
      if (!stale) {
        Bytes head;
        stale = !exists || !fs.read_prefix(b, kHeader, head) || head.size() < kHeader ||
                std::memcmp(head.data(), kSegMagic, 4) != 0 || rd32(head.data() + 8) != segs_[s].gen ||
                rd16(head.data() + 6) != segs_[s].count;
        if (!exists && segs_[s].count == 0) stale = false;
      }
      if (!stale) continue;
      if (load_segment(s, recs) == Err::Ok) rows_from_segment(s, recs);
      else ++st_.damaged;  // the index rows stay listed; opening or saving them reports "damaged"
      st_.index_rebuilt = true;
    }
    for (const Seg &s : segs_)
      if (s.gen >= next_gen_) next_gen_ = s.gen + 1;
  } else {
    rebuild_index();
    st_.index_rebuilt = gi != Got::Missing || !segs_.empty();
  }
  if (!ro_ && st_.index_rebuilt) save_index();
  st_.open = true;
  return Err::Ok;
}

int Store::find(const Id &id) const {
  for (size_t i = 0; i < rows_.size(); ++i)
    if (rows_[i].id == id) return (int)i;
  return -1;
}

Err Store::load(const Id &id, Recipe &out) {
  if (!st_.open) return Err::NotOpen;
  const int i = find(id);
  if (i < 0) return Err::NotFound;
  std::vector<Bytes> recs;
  if (Err e = load_segment(rows_[i].seg, recs); e != Err::Ok) return e;
  const int j = find(id);  // the segment may have come from its backup: look again
  if (j < 0) return Err::NotFound;
  const Row r = rows_[j];
  if (r.slot >= recs.size() || !decode(recs[r.slot].data(), recs[r.slot].size(), out) || out.id != id)
    return Err::Damaged;
  return Err::Ok;
}

Err Store::put(Recipe &r) {
  if (!st_.open) return Err::NotOpen;
  if (ro_) return Err::ReadOnly;
  if (r.id.empty()) return Err::Invalid;
  std::vector<uint8_t> enc;
  if (!encode(r, enc)) return Err::Invalid;
  const int i = find(r.id);
  int s;
  size_t slot;
  uint32_t rev;
  std::vector<Bytes> recs;
  if (i >= 0) {
    s = rows_[i].seg;
    if (Err e = load_segment(s, recs); e != Err::Ok) return e;
    const int j = find(r.id);
    if (j < 0) return put(r);  // only in its segment's damaged newest copy: saved again as a new recipe
    slot = rows_[j].slot, rev = rows_[j].revision + 1;
  } else {
    s = -1;
    for (size_t k = 0; k < segs_.size(); ++k)
      if (!segs_[k].damaged && segs_[k].count < kSegmentRecipes) {
        s = (int)k;
        break;
      }
    if (s < 0) {
      if (segs_.size() >= (size_t)kMaxSegments) return Err::Full;
      s = (int)segs_.size();
    } else if (Err e = load_segment(s, recs); e != Err::Ok) {
      return e;
    }
    slot = recs.size();
    rev = r.revision ? r.revision : 1;
  }
  Recipe saved = r;
  saved.revision = rev;
  enc.clear();
  encode(saved, enc);
  if (slot < recs.size()) recs[slot].assign(enc.begin(), enc.end());
  else recs.emplace_back(enc.begin(), enc.end());
  if (Err e = save_segment(s, recs); e != Err::Ok) return e;
  rows_from_segment(s, recs);
  save_index();  // if this fails the segment is saved; the next open sees the newer generation and rebuilds
  r.revision = rev;
  return Err::Ok;
}

Err Store::remove(const Id &id) {
  if (!st_.open) return Err::NotOpen;
  if (ro_) return Err::ReadOnly;
  const int i = find(id);
  if (i < 0) return Err::NotFound;
  const int s = rows_[i].seg;
  std::vector<Bytes> recs;
  if (Err e = load_segment(s, recs); e != Err::Ok) return e;
  const int j = find(id);
  if (j < 0) return Err::NotFound;
  const size_t slot = rows_[j].slot;
  if (slot >= recs.size()) return Err::Damaged;
  recs.erase(recs.begin() + slot);
  if (Err e = save_segment(s, recs); e != Err::Ok) return e;
  rows_from_segment(s, recs);
  save_index();
  return Err::Ok;
}

void Store::remove_library_files() {
  for (int s = 0; s < kMaxSegments; ++s)
    for (const char *ext : {"", ".tmp", ".bak", ".bad"})
      if (fs_->exists(seg_path(s) + ext)) fs_->remove(seg_path(s) + ext);
  for (const char *ext : {"", ".tmp", ".bak", ".bad"})
    if (fs_->exists(path("index.bin") + ext)) fs_->remove(path("index.bin") + ext);
}

Err Store::import_begin() {
  if (!st_.open) return Err::NotOpen;
  if (ro_) return Err::ReadOnly;
  if (!rows_.empty()) return Err::NotEmpty;
  static const uint8_t kMark[] = {'x', 'b', 'p'};
  if (!fs_->write(path("import.pending"), kMark, sizeof kMark)) return Err::Io;
  st_.open = false;  // until import_end(): a failure leaves the store closed, and the next open rolls back
  importing_ = true;
  import_seg_ = 0;
  chunk_.clear();
  import_ids_.clear();
  return Err::Ok;
}

Err Store::import_add(const Recipe &r) {
  if (!importing_) return Err::NotOpen;
  if (r.id.empty()) return Err::Invalid;
  for (const Id &k : import_ids_)
    if (k == r.id) return Err::Invalid;
  if (import_seg_ >= kMaxSegments) return Err::Full;
  std::vector<uint8_t> enc;
  if (!encode(r, enc)) return Err::Invalid;
  chunk_.emplace_back(enc.begin(), enc.end());
  import_ids_.push_back(r.id);
  if ((int)chunk_.size() == kSegmentRecipes) {
    if (save_segment(import_seg_, chunk_) != Err::Ok) return Err::Io;
    rows_from_segment(import_seg_++, chunk_);
    chunk_.clear();
  }
  return Err::Ok;
}

Err Store::import_end() {
  if (!importing_) return Err::NotOpen;
  if (!chunk_.empty()) {
    if (save_segment(import_seg_, chunk_) != Err::Ok) return Err::Io;
    rows_from_segment(import_seg_++, chunk_);
    chunk_.clear();
  }
  if (!save_index() || !fs_->remove(path("import.pending"))) return Err::Io;
  importing_ = false;
  import_ids_.clear();
  import_ids_.shrink_to_fit();
  st_.open = true;
  return Err::Ok;
}

void Store::import_abort() {
  if (!importing_) return;
  importing_ = false;
  chunk_.clear();
  import_ids_.clear();
  remove_library_files();  // the migration only ever wrote into an empty library
  if (fs_->remove(path("import.pending"))) {
    segs_.clear(), rows_.clear(), text_.clear();
    st_.open = true;
  }  // else (power gone, write error) the store stays closed: the next open rolls back
}

Err Store::import_all(const std::vector<Recipe> &recipes) {
  if (Err e = import_begin(); e != Err::Ok) return e;
  for (const Recipe &r : recipes)
    if (Err e = import_add(r); e != Err::Ok) {
      import_abort();
      return e;
    }
  if (Err e = import_end(); e != Err::Ok) {
    import_abort();
    return e;
  }
  return Err::Ok;
}

Err Store::remove_flagged(uint8_t flag, int &removed) {
  removed = 0;
  if (!st_.open) return Err::NotOpen;
  if (ro_) return Err::ReadOnly;
  bool changed = false;
  for (int s = 0; s < (int)segs_.size(); ++s) {
    bool any = false;
    for (const Row &r : rows_) any = any || (r.seg == s && (r.flags & flag));
    if (!any) continue;
    std::vector<Bytes> recs;
    if (Err e = load_segment(s, recs); e != Err::Ok) return e;
    std::vector<Bytes> keep;
    keep.reserve(recs.size());
    Recipe rec;
    int here = 0;
    for (const Bytes &b : recs) {
      if (decode(b.data(), b.size(), rec) && (rec.flags & flag)) {
        ++here;
        continue;
      }
      keep.push_back(b);  // unflagged, or unreadable: kept
    }
    if (!here) continue;
    if (Err e = save_segment(s, keep); e != Err::Ok) return e;
    rows_from_segment(s, keep);
    removed += here;
    changed = true;
  }
  if (changed) save_index();  // if this fails, the next open sees the newer segments and rebuilds the index
  return Err::Ok;
}

void Store::search(const char *query, std::vector<int> &out) const {
  out.clear();
  const std::string q = search_key(query);
  std::vector<std::pair<int, int>> hits;
  hits.reserve(rows_.size());
  for (size_t i = 0; i < rows_.size(); ++i) {
    const int s = match_score(key(i), q);
    if (s >= 0) hits.push_back({s, (int)i});
  }
  std::stable_sort(hits.begin(), hits.end(), [this](const auto &a, const auto &b) {
    return ranks_before(a.first, key((size_t)a.second), b.first, key((size_t)b.second));
  });
  out.reserve(hits.size());
  for (const auto &h : hits) out.push_back(h.second);
}

}  // namespace xbp::lib
