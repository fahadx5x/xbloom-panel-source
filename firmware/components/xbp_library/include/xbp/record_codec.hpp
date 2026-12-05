// Binary form of one recipe record (STORAGE_FORMAT.md §3). Little endian, versioned, bounds-checked.
// A record is stored inside a segment file, which carries the CRC; the codec itself only refuses malformed
// bytes (lengths over the limits, more than kMaxPours pours, invalid UTF-8, truncated data).
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

#include "xbp/recipe.hpp"

namespace xbp::lib {

constexpr uint8_t kRecordVersion = 1;
constexpr size_t kRecordMaxBytes = 1024;  // a full record (512-byte name, 9 named pours) is under 1 KB

// Appends the record to `out`. Returns false (nothing appended) if a field is over its limit.
bool encode(const Recipe &r, std::vector<uint8_t> &out);
// Decodes one record of exactly `n` bytes. Bytes after the fields this version knows are ignored, so a newer
// firmware can add fields without breaking an older reader.
bool decode(const uint8_t *p, size_t n, Recipe &out);

bool valid_utf8(const char *s, size_t n);

}  // namespace xbp::lib
