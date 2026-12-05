#include "xbp/search_key.hpp"

#include <vector>

#include "xbp/arabic_shape.hpp"

namespace xbp::lib {
namespace {

constexpr uint32_t kDrop = 0, kSep = ' ';

bool invisible(uint32_t c) {
  return c == 0x061C || (c >= 0x200B && c <= 0x200F) || (c >= 0x202A && c <= 0x202E) ||
         (c >= 0x2060 && c <= 0x2064) || (c >= 0x2066 && c <= 0x2069) || c == 0xFEFF || c == 0xFE0E ||
         c == 0xFE0F || c == 0x20E3 || (c >= 0x1F3FB && c <= 0x1F3FF) || (c >= 0xE0020 && c <= 0xE007F) ||
         c == 0xFFFD;
}
bool mark(uint32_t c) {
  return (c >= 0x0300 && c <= 0x036F) || (c >= 0x0610 && c <= 0x061A) || (c >= 0x064B && c <= 0x065F) ||
         c == 0x0670 || (c >= 0x06D6 && c <= 0x06ED) || c == 0x0640;  // tatweel too: it only stretches a word
}
bool separator(uint32_t c) {
  if (c < 0x80) return !((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'));
  return (c >= 0x80 && c <= 0xBF) || c == 0xD7 || c == 0xF7 || c == 0x060C || c == 0x061B || c == 0x061F ||
         (c >= 0x066A && c <= 0x066D) || c == 0x06D4 || (c >= 0x2000 && c <= 0x200A) ||
         (c >= 0x2010 && c <= 0x205F) || c == 0x3000;
}
uint32_t latin_fold(uint32_t c) {
  if (c >= 'A' && c <= 'Z') return c + 32;
  if (c >= 0xC0 && c <= 0xDE && c != 0xD7) c += 32;
  if (c >= 0xE0 && c <= 0xFF) {
    static const char kBase[] = "aaaaaa\0ceeeeiiii\0nooooo\0ouuuuy\0y";  // à..ÿ; \0 = keep as is
    const char b = kBase[c - 0xE0];
    return b ? (uint32_t)b : c;
  }
  if (c == 0x178) return 'y';
  if ((c >= 0x100 && c <= 0x12F) || (c >= 0x132 && c <= 0x137) || (c >= 0x14A && c <= 0x177)) return c | 1;
  if ((c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17E)) return (c & 1) ? c + 1 : c;
  return c;
}
uint32_t fold(uint32_t c) {
  if (invisible(c) || mark(c)) return kDrop;
  if (c == '\t' || c == '\n' || c == '\r' || separator(c)) return kSep;
  switch (c) {
    case 0x0622: case 0x0623: case 0x0625: case 0x0671: case 0x0672: case 0x0673: return 0x0627;  // alef forms
    case 0x0629: return 0x0647;  // taa marbuta → haa
    case 0x0649: case 0x0626: case 0x06CC: return 0x064A;  // alef maqsura, yeh with hamza, Persian yeh → yeh
    case 0x0624: return 0x0648;  // waw with hamza → waw
    case 0x06A9: return 0x0643;  // Persian keheh → kaf
  }
  if (c >= 0x0660 && c <= 0x0669) return '0' + (c - 0x0660);
  if (c >= 0x06F0 && c <= 0x06F9) return '0' + (c - 0x06F0);
  return latin_fold(c);
}

}  // namespace

std::string search_key(const char *s) {
  std::vector<uint32_t> cp;
  for (uint32_t c; s && (c = xbp::text::utf8_next(s)) != 0;) cp.push_back(c);
  std::string out;
  out.reserve(cp.size() + 8);
  int prev = 0;  // 0 nothing or a separator, 1 digit, 2 other
  char buf[4];
  for (size_t i = 0; i < cp.size();) {
    uint32_t c;
    if (const size_t e = xbp::text::emoji_cluster_len(cp.data(), i, cp.size())) {
      c = (cp[i] >= '0' && cp[i] <= '9') ? cp[i] : kSep;  // a keycap keeps its digit; other emoji separate
      i += e;
    } else {
      c = fold(cp[i++]);
    }
    if (c == kDrop) continue;
    if (c == kSep) {
      prev = 0;
      continue;
    }
    const int kind = (c >= '0' && c <= '9') ? 1 : 2;
    if (!out.empty() && kind != prev) out += ' ';
    out.append(buf, xbp::text::utf8_put(c, buf));
    prev = kind;
  }
  return out;
}

int match_score(std::string_view name, std::string_view query) {
  int total = 0;
  for (size_t a = 0; a < query.size();) {
    size_t b = query.find(' ', a);
    if (b == std::string_view::npos) b = query.size();
    const std::string_view t = query.substr(a, b - a);
    a = b + 1;
    if (t.empty()) continue;
    int best = -1;
    for (size_t x = 0; x < name.size() && best < 3;) {
      size_t y = name.find(' ', x);
      if (y == std::string_view::npos) y = name.size();
      const std::string_view w = name.substr(x, y - x);
      x = y + 1;
      if (w == t) best = 3;
      else if (best < 2 && w.size() > t.size() && w.compare(0, t.size(), t) == 0) best = 2;
    }
    if (best < 0 && name.find(t) != std::string_view::npos) best = 1;
    if (best < 0) return -1;
    total += best;
  }
  return total;
}

bool ranks_before(int score_a, std::string_view key_a, int score_b, std::string_view key_b) {
  if (score_a != score_b) return score_a > score_b;
  if (key_a.size() != key_b.size()) return key_a.size() < key_b.size();
  return key_a < key_b;
}

}  // namespace xbp::lib
