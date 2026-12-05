#include "xbp/arabic_shape.hpp"

#include <cstring>

namespace xbp::text {
namespace {

struct Forms {
  uint16_t base, isol, fina, init, medi;
};
const Forms kForms[] = {
#include "arabic_forms.inc"
};
constexpr size_t kMaxCp = 512;  // longest run shaped at once; longer input is shaped in pieces at word breaks

const Forms *forms(uint32_t cp) {
  for (const Forms &f : kForms)
    if (f.base == cp) return &f;
  return nullptr;
}
bool joins_both(uint32_t cp) {  // dual-joining letters, tatweel, ZWJ
  if (cp == 0x0640 || cp == 0x200D) return true;
  const Forms *f = forms(cp);
  return f && f->init != 0;
}
bool joins_to_prev(uint32_t cp) {  // can connect to the letter before it (dual or right joining)
  if (cp == 0x0640 || cp == 0x200D) return true;
  const Forms *f = forms(cp);
  return f && f->fina != 0;
}
// ---- emoji (EMOJI-01 interim): until the colour emoji pack (N3), each emoji cluster is drawn as one readable
// placeholder, U+066D ARABIC FIVE POINTED STAR, as Rev 3 did. The stored name keeps the original Unicode.
bool is_emoji_base(uint32_t c) {
  return (c >= 0x1F000 && c <= 0x1FAFF) || (c >= 0x2600 && c <= 0x27BF) || (c >= 0x2300 && c <= 0x23FF) ||
         (c >= 0x2B00 && c <= 0x2BFF) || c == 0x00A9 || c == 0x00AE || c == 0x203C || c == 0x2049 || c == 0x2122 ||
         c == 0x2139 || (c >= 0x2194 && c <= 0x21AA) || c == 0x3030 || c == 0x303D || c == 0x3297 || c == 0x3299;
}
bool is_regional(uint32_t c) { return c >= 0x1F1E6 && c <= 0x1F1FF; }
bool is_emoji_modifier(uint32_t c) {
  return c == 0xFE0F || c == 0xFE0E || c == 0x20E3 || (c >= 0x1F3FB && c <= 0x1F3FF) || (c >= 0xE0020 && c <= 0xE007F);
}
// Length (in code points) of the emoji cluster starting at c[i], 0 if none.
size_t emoji_len(const uint32_t *c, size_t i, size_t n) {
  size_t j = i;
  if (is_regional(c[j])) return (j + 1 < n && is_regional(c[j + 1])) ? 2 : 1;  // a flag is a pair
  const bool keycap = (c[j] >= '0' && c[j] <= '9') || c[j] == '#' || c[j] == '*';
  if (keycap) {  // 1 FE0F 20E3
    size_t k = j + 1;
    if (k < n && c[k] == 0xFE0F) ++k;
    return (k < n && c[k] == 0x20E3) ? k + 1 - i : 0;
  }
  if (!is_emoji_base(c[j])) return 0;
  ++j;
  for (;;) {
    while (j < n && is_emoji_modifier(c[j])) ++j;
    if (j + 1 < n && c[j] == 0x200D && (is_emoji_base(c[j + 1]) || is_regional(c[j + 1]))) {
      j += 2;  // ZWJ sequence continues
      continue;
    }
    break;
  }
  return j - i;
}
size_t replace_emoji(uint32_t *c, size_t n) {
  size_t w = 0;
  for (size_t i = 0; i < n;) {
    const size_t e = emoji_len(c, i, n);
    if (e) {
      c[w++] = 0x066D;
      i += e;
    } else {
      if (c[i] != 0xFE0F && c[i] != 0xFE0E) c[w++] = c[i];  // stray variation selectors draw nothing
      ++i;
    }
  }
  return w;
}

bool is_ar_digit(uint32_t cp) { return (cp >= 0x0660 && cp <= 0x0669) || (cp >= 0x06F0 && cp <= 0x06F9); }
bool is_num_sep(uint32_t cp) { return cp == ':' || cp == '.' || cp == ',' || cp == '/' || cp == 0x066B || cp == 0x066C; }
// LVGL treats Arabic-Indic digits as right-to-left letters and reverses them with the run, which turned ١٨ into ٨١
// (and ٢٣:٥٩ into ٩٥:٣٢). A number is stored reversed here, so LVGL's reversal restores it.
void reverse_ar_numbers(uint32_t *c, size_t n) {
  for (size_t i = 0; i < n;) {
    if (!is_ar_digit(c[i])) {
      ++i;
      continue;
    }
    size_t j = i + 1;
    while (j < n && (is_ar_digit(c[j]) || (is_num_sep(c[j]) && j + 1 < n && is_ar_digit(c[j + 1])))) ++j;
    for (size_t a = i, b = j - 1; a < b; ++a, --b) {
      const uint32_t t = c[a];
      c[a] = c[b];
      c[b] = t;
    }
    i = j;
  }
}
bool is_alef(uint32_t cp) { return cp == 0x0622 || cp == 0x0623 || cp == 0x0625 || cp == 0x0627; }
uint32_t lam_alef(uint32_t alef, bool final_form) {
  const uint32_t isol = alef == 0x0622 ? 0xFEF5 : alef == 0x0623 ? 0xFEF7 : alef == 0x0625 ? 0xFEF9 : 0xFEFB;
  return final_form ? isol + 1 : isol;
}
}  // namespace

bool is_mark(uint32_t cp) { return (cp >= 0x064B && cp <= 0x065F) || cp == 0x0670; }

uint32_t shadda_combo(uint32_t a, uint32_t b) {
  if (b == 0x0651) {
    const uint32_t t = a;
    a = b;
    b = t;
  }
  if (a != 0x0651) return 0;
  switch (b) {
    case 0x064C: return 0xFC5E;  // dammatan
    case 0x064D: return 0xFC5F;  // kasratan
    case 0x064E: return 0xFC60;  // fatha
    case 0x064F: return 0xFC61;  // damma
    case 0x0650: return 0xFC62;  // kasra
    case 0x0670: return 0xFC63;  // superscript alef
    default: return 0;
  }
}

size_t emoji_cluster_len(const uint32_t *c, size_t i, size_t n) { return i < n ? emoji_len(c, i, n) : 0; }

uint32_t utf8_next(const char *&s) {
  const uint8_t c = (uint8_t)*s;
  if (!c) return 0;
  int n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
  if (!n) {
    ++s;
    return 0xFFFD;
  }
  uint32_t cp = n == 1 ? c : n == 2 ? (c & 0x1F) : n == 3 ? (c & 0x0F) : (c & 0x07);
  for (int i = 1; i < n; ++i) {
    const uint8_t d = (uint8_t)s[i];
    if ((d & 0xC0) != 0x80) {
      s += i;
      return 0xFFFD;
    }
    cp = (cp << 6) | (d & 0x3F);
  }
  s += n;
  return cp;
}

size_t utf8_put(uint32_t cp, char *o) {
  if (cp < 0x80) {
    o[0] = (char)cp;
    return 1;
  }
  if (cp < 0x800) {
    o[0] = (char)(0xC0 | (cp >> 6));
    o[1] = (char)(0x80 | (cp & 0x3F));
    return 2;
  }
  if (cp < 0x10000) {
    o[0] = (char)(0xE0 | (cp >> 12));
    o[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
    o[2] = (char)(0x80 | (cp & 0x3F));
    return 3;
  }
  o[0] = (char)(0xF0 | (cp >> 18));
  o[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
  o[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
  o[3] = (char)(0x80 | (cp & 0x3F));
  return 4;
}

// LVGL's BiDi has no number class: in a right-to-left line "07:00" comes out as "00:07" and "1:15" as "15:1". One
// zero-width LRO (U+202D) in front of a Latin number that contains a separator keeps it in reading order (Rev 3's
// remedy). A mark after the number is avoided: LVGL then mis-copies the run (boxes, found 2026-11-18).
bool has_rtl_cp(const uint32_t *c, size_t n) {
  for (size_t i = 0; i < n; ++i)
    if ((c[i] >= 0x0590 && c[i] <= 0x08FF) || (c[i] >= 0xFB1D && c[i] <= 0xFEFF)) return true;
  return false;
}
size_t mark_latin_numbers(uint32_t *c, size_t n, size_t cap) {
  if (!has_rtl_cp(c, n)) return n;
  for (size_t i = 0; i < n; ++i) {
    const bool start = c[i] >= '0' && c[i] <= '9' && (i == 0 || !((c[i - 1] >= '0' && c[i - 1] <= '9') || is_num_sep(c[i - 1])));
    if (!start) continue;
    size_t k = i;
    while (k < n && c[k] >= '0' && c[k] <= '9') ++k;
    if (!(k + 1 < n && is_num_sep(c[k]) && c[k + 1] >= '0' && c[k + 1] <= '9')) continue;
    if (n + 1 > cap) return n;
    for (size_t m = n; m > i; --m) c[m] = c[m - 1];
    c[i] = 0x202D;
    ++n;
    i = k + 1;  // past the first group (the array moved one place)
  }
  return n;
}

size_t shape(const char *in, char *out, size_t cap) {
  if (!cap) return 0;
  size_t w = 0;
  auto put = [&](uint32_t cp) {
    char b[4];
    const size_t n = utf8_put(cp, b);
    if (w + n < cap) {
      memcpy(out + w, b, n);
      w += n;
    }
  };
  // decode into code points (bounded), shaping piece by piece for very long text
  uint32_t cps[kMaxCp];
  const char *s = in;
  while (*s) {
    size_t n = 0;
    while (*s && n < kMaxCp) cps[n++] = utf8_next(s);
    n = replace_emoji(cps, n);
    reverse_ar_numbers(cps, n);
    n = mark_latin_numbers(cps, n, kMaxCp);
    for (size_t i = 0; i < n; ++i) {
      const uint32_t cp = cps[i];
      if (is_mark(cp)) {  // shadda + vowel: one combined glyph
        if (i + 1 < n && shadda_combo(cp, cps[i + 1])) {
          put(shadda_combo(cp, cps[i + 1]));
          ++i;
        } else {
          put(cp);
        }
        continue;
      }
      const Forms *f = forms(cp);
      if (!f) {
        put(cp);
        continue;
      }
      // neighbours for joining, skipping marks
      size_t p = i, q = i + 1;
      uint32_t prev = 0, next = 0;
      while (p > 0) {
        if (!is_mark(cps[p - 1])) {
          prev = cps[p - 1];
          break;
        }
        --p;
      }
      while (q < n && is_mark(cps[q])) ++q;
      if (q < n) next = cps[q];
      const bool jp = prev && joins_both(prev) && f->fina;  // the letter before connects forward to this one
      // lam + alef: one ligature; marks between them are kept after it
      if (cp == 0x0644 && next && is_alef(next)) {
        put(lam_alef(next, jp));
        for (size_t k = i + 1; k < q; ++k) put(cps[k]);
        i = q;
        continue;
      }
      const bool jn = next && joins_to_prev(next) && f->init;  // this letter connects forward to the next one
      put(jp && jn ? f->medi : jp ? f->fina : jn ? f->init : f->isol);
    }
  }
  out[w] = 0;
  return w;
}

}  // namespace xbp::text
