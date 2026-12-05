// Arabic shaping for LVGL (UI_UX_SPEC.md, ADR-011).
//
// LVGL draws one glyph per code point and reorders right-to-left runs (LV_USE_BIDI), but it does not join letters.
// shape() rewrites logical-order text so that each Arabic letter becomes the presentation form for its position
// (isolated, final, initial, medial), lam + alef becomes the lam-alef ligature, and shadda + a vowel becomes one
// combined mark. Everything else passes through unchanged. The generated Thmanyah fonts have a glyph for every form
// shape() can emit (tools/fonts/gen_fonts.py reads the same table).
//
// Also: emoji clusters become one placeholder (U+066D, until EMOJI-01), Arabic-Indic numbers are stored reversed
// and a Latin number with a separator gets a leading LRO, so LVGLs simple BiDi shows both in reading order.
// Portable, no allocation: the caller gives the output buffer (always terminated, never overrun).
#pragma once
#include <cstddef>
#include <cstdint>

namespace xbp::text {

// Returns the bytes written (excluding the terminating 0). `out` is always terminated when cap > 0.
size_t shape(const char *utf8, char *out, size_t cap);

// Helpers, exposed for tests and for the font's mark placement.
bool is_mark(uint32_t cp);          // Arabic combining marks (transparent to joining)
uint32_t shadda_combo(uint32_t a, uint32_t b);  // shadda + vowel in either order -> FC5E..FC63, else 0

// Length in code points of the emoji cluster starting at c[i] (flag pair, keycap, pictograph with modifiers and
// ZWJ continuations), 0 if c[i] does not start one. The search key (xbp_library) uses the same rule as drawing.
size_t emoji_cluster_len(const uint32_t *c, size_t i, size_t n);

// UTF-8 decode/encode used by the shaper.
uint32_t utf8_next(const char *&s);
size_t utf8_put(uint32_t cp, char *out);

}  // namespace xbp::text
