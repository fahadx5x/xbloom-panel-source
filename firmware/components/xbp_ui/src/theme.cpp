#include "theme.hpp"

#if XBP_HAVE_FONTS
extern "C" {
extern const lv_font_t th_m20, th_m22, th_m26, th_b26, th_b32, th_b40, in_r44, in_m64, in_b120;
}
#endif

namespace xbp::ui::th {

bool have_private_fonts() {
#if XBP_HAVE_FONTS
  return true;
#else
  return false;
#endif
}

const lv_font_t *font(F f) {
  switch (f) {
#if XBP_HAVE_FONTS
    case F::M20: return &th_m20;
    case F::M22: return &th_m22;
    case F::M26: return &th_m26;
    case F::B26: return &th_b26;
    case F::B32: return &th_b32;
    case F::B40: return &th_b40;
    case F::NumR44: return &in_r44;
    case F::NumM64: return &in_m64;
    case F::NumB120: return &in_b120;
#else
    case F::M20:
    case F::M22: return &lv_font_montserrat_20;
    case F::M26:
    case F::B26:
    case F::B32:
    case F::B40:
    case F::NumR44:
    case F::NumM64:
    case F::NumB120: return &lv_font_montserrat_28;
#endif
    case F::Sym16: return &lv_font_montserrat_16;
    case F::Sym20: return &lv_font_montserrat_20;
  }
  return &lv_font_montserrat_20;
}

}  // namespace xbp::ui::th
