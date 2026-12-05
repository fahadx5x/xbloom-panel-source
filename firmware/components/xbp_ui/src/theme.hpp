// Design tokens of the approved Rev 3 design (values from the Rev 3 design record and its theme, re-entered here;
// UI_UX_SPEC.md). 800x480, dark theme modelled on the official xBloom app.
#pragma once
#include <cstdint>

#include "lvgl.h"

namespace xbp::ui::th {

// ---- spacing (8-point grid)
constexpr int W = 800, H = 480;
constexpr int SB = 36;        // status bar
constexpr int TABBAR_H = 56;  // tab bar
constexpr int M = 24;         // screen margin
constexpr int G = 16;         // gap between blocks
constexpr int R = 20;         // card radius
constexpr int R_SM = 14;      // small card / button radius
constexpr int CONTENT_H = H - SB - TABBAR_H;

// ---- colours
constexpr uint32_t BG = 0x000000;
constexpr uint32_t TABBAR = 0x1C1C1E;
constexpr uint32_t SEG_BG = 0x2C2C2E;
constexpr uint32_t CARD = 0x1C1C1E;
constexpr uint32_t TEXT = 0xFFFFFF;
constexpr uint32_t MUTED = 0x8E8E93;
constexpr uint32_t SUB = 0xAEAEB2;
constexpr uint32_t DIM = 0x8E8E93;
constexpr uint32_t CHEVRON = 0x636366;
constexpr uint32_t GREEN = 0x34C759;
constexpr uint32_t AMBER = 0xE2B25C;
constexpr uint32_t BT_BLUE = 0x4A90E2;  // a softer Bluetooth blue (0x0082FC flickered on the panel, 2026-11-27): a machine saved, the link closed (the owner, 2026-11-27)
constexpr uint32_t ACCENT = 0xE6C3A0;
constexpr uint32_t FAV_PANEL = 0x4A413B;
constexpr uint32_t NEXT_TEXT = 0xE8E0D8;
constexpr uint32_t GRINDER_BG = 0x2A1E16, GRINDER_FG = 0xC4976E;
constexpr uint32_t BREWER_BG = 0x161B2A, BREWER_FG = 0x7887C8;
constexpr uint32_t SCALE_BG = 0x1A2622, SCALE_FG = 0x7CC4AE;
constexpr uint32_t DEMO_BADGE_BG = 0x9A7A3A, DEMO_BADGE_FG = 0x1A1408;
// Recipe screen (N3), as Rev 3: page base, heart, stats box, pour bars, card ink, pattern icons
constexpr uint32_t BG_MOD = 0x111111, RED = 0xFF453A, HEART_OFF = 0x5A5A5E, STAT_BG = 0x2C2C2E, STAT_BORDER = 0x3A3A3C;
constexpr uint32_t BAR = 0x3A3A3A, CARD_INK = 0x2A2A2A, PATTERN_ICON = 0xDDDDDD, START_INK = 0x111111;

inline lv_color_t hex(uint32_t c) { return lv_color_hex(c); }
inline lv_color_t darken(uint32_t c, uint8_t lvl) { return lv_color_darken(lv_color_hex(c), lvl); }

// ---- fonts (Thmanyah Sans, D26; Inter for large numerals). Fall back to LVGL's Montserrat when the private font
// files are not on the build machine, so the build never depends on them.
enum class F : uint8_t { M20, M22, M26, B26, B32, B40, NumR44, NumM64, NumB120, Sym16, Sym20 };
const lv_font_t *font(F f);
bool have_private_fonts();

}  // namespace xbp::ui::th
