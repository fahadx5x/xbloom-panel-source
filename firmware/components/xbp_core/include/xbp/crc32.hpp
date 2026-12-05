// CRC-32 (IEEE 802.3, reflected 0xEDB88320; the same value as zlib.crc32 and Rev 3's "#crc" line).
// Table built at compile time, kept in flash. Portable, header only.
#pragma once
#include <cstddef>
#include <cstdint>

namespace xbp {
namespace detail {
struct Crc32Table {
  uint32_t t[256];
  constexpr Crc32Table() : t() {
    for (uint32_t i = 0; i < 256; ++i) {
      uint32_t c = i;
      for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
      t[i] = c;
    }
  }
};
inline constexpr Crc32Table kCrc32{};
}  // namespace detail

// Streaming form: start with 0xFFFFFFFF, feed pieces, finish with ~state.
inline uint32_t crc32_feed(uint32_t state, const void *data, size_t n) {
  const uint8_t *p = static_cast<const uint8_t *>(data);
  for (size_t i = 0; i < n; ++i) state = detail::kCrc32.t[(state ^ p[i]) & 0xFF] ^ (state >> 8);
  return state;
}
inline uint32_t crc32(const void *data, size_t n) { return ~crc32_feed(0xFFFFFFFFu, data, n); }

}  // namespace xbp
