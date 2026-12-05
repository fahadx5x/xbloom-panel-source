// Glyph hook of the generated fonts (tools/fonts/gen_fonts.py): marks are stored centred on 0 with no advance;
// here they are centred over the glyph drawn right after them, which is their base once LVGL has reversed the
// right-to-left run.
#include "lvgl.h"
#include "xbp/arabic_shape.hpp"

extern "C" bool xbp_font_glyph_dsc(const lv_font_t *f, lv_font_glyph_dsc_t *d, uint32_t letter, uint32_t next) {
  if (!lv_font_get_glyph_dsc_fmt_txt(f, d, letter, next)) return false;
  // Our fonts are 8 bpp with rows packed: LVGL blends them straight from flash (static_bitmap) and needs the stride.
  d->stride = d->box_w;
  const bool mark = xbp::text::is_mark(letter) || (letter >= 0xFC5E && letter <= 0xFC63);
  if (mark && next) {
    lv_font_glyph_dsc_t base;
    if (lv_font_get_glyph_dsc_fmt_txt(f, &base, next, 0)) d->ofs_x += (int16_t)(base.adv_w / 2);
  }
  return true;
}
