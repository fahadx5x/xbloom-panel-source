// N2: the approved Rev 3 screens (status bar, Home, My Recipes, Schedule, tab bar), rebuilt as new light LVGL
// components. Geometry and colours follow the Rev 3 design record; see UI_UX_SPEC.md and the comparison images.
//
// Performance rules kept here (PERFORMANCE_BUDGET.md, UI_UX_SPEC.md "Rendering rules"):
// - every page is built once; tabs and filters show or hide, never rebuild;
// - icons, dot grids and the pressed dimming are drawn in draw callbacks, not as extra objects;
// - no shadows, no clip_corner, no per-object opacity (each would force an extra layer per frame);
// - text is shaped once when set, never per frame.
#include "xbp/ui.hpp"

#if defined(ESP_PLATFORM)
#include "esp_attr.h"
#define XBP_PSRAM_BSS EXT_RAM_BSS_ATTR  // large buffers used by the LVGL task only: PSRAM, so internal RAM stays for Bluetooth
#else
#define XBP_PSRAM_BSS
#endif

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "demo.hpp"
#include "theme.hpp"
#include "xbp/arabic_shape.hpp"
#include "xbp/library_store.hpp"
#include "xbp/recipe_check.hpp"
#include "xbp/scroll_guard.hpp"
#include "xbp/search_key.hpp"


namespace xbp::ui {
namespace {
using namespace th;
constexpr const char *kDemoMark = "";

Lang g_lang = Lang::Ar;
Tab g_tab = Tab::Home;  // Home opens first (the owner, 2026-11-26; was My Recipes, D07)
int g_shown_tab = -1;     // the tab whose page is shown; -1 after a build
Status g_st;

lv_obj_t *g_scr = nullptr, *g_pages[3] = {}, *g_tabs[3] = {}, *g_tab_lbl[3] = {};
lv_obj_t *g_time = nullptr, *g_link = nullptr, *g_dot = nullptr, *g_bt = nullptr;
lv_obj_t *g_sb_dev = nullptr;  // the machine name group: hidden on the recipe screen, as in Rev 3
lv_obj_t *g_sb_name = nullptr, *g_sb_chev = nullptr;  // its name and arrow: left out when the link's words need the room
lv_obj_t *g_wifi = nullptr;    // B2: the Wi-Fi icon (grey not set up, green connected, amber connecting or lost)
void sb_dev_cb(lv_event_t *);  // B2: a tap on the machine name opens Settings (as Rev 3)
const PlanHooks *g_ph = nullptr;  // B3: schedules, saver (nullptr: the N2 demo Schedule page)
void build_schedule_plan(lv_obj_t *p);  // B3 (plan_pages.inc)
void home_next_make(lv_obj_t *fav);
void manual_tile_cb(lv_event_t *);  // B3: Home's tiles open the manual pages (manual_pages.inc)
void home_favs_fill();
lv_obj_t *g_recipe_list = nullptr, *g_pill = nullptr, *g_chip_lbl[3] = {};
int g_chip = 0;  // 0 Created, 1 Shared, 2 Favorites (D20)
bool g_searching = false;  // N3 search mode: the field and keyboard replace the title row and the chips
lv_obj_t *g_title = nullptr, *g_sb_btn = nullptr, *g_add_btn = nullptr, *g_cap = nullptr;

// N3: the library shown (nullptr = the N2 demo set) and what My Recipes lists from it.
lib::Store *g_lib = nullptr;
const char *g_badge = kDemoMark;
lv_obj_t *g_mode_badge = nullptr, *g_mode_lbl = nullptr;  // the badge by the clock, when it shows the brewing mode
const char *g_data_label = nullptr;  // B3: Settings > Data
std::string g_query;
std::vector<int> g_view;  // source indices after the chip and the search, in the order shown

// Measurement switches (diag console "uiflags"): leave one element out of every recipe row to find what a frame
// costs. 0 in normal use.
uint32_t g_dbg = 0;
enum : uint32_t { DBG_NO_CUP_ICON = 1, DBG_NO_NUMBER = 2, DBG_NO_META = 4, DBG_NO_NAME = 8, DBG_NO_TILE_BG = 16, DBG_NO_CUP_NAME = 32,
                  DBG_N2_ROWS = 2048, DBG_DRAWN_ICONS = 4096 };
bool ar() { return g_lang == Lang::Ar; }
const char *L(const char *en, const char *a) { return ar() ? a : en; }
int mx(int x, int w, int total = W) { return ar() ? total - x - w : x; }  // mirror an x position for Arabic

// ---- basic objects
lv_obj_t *plain(lv_obj_t *parent) {
  lv_obj_t *o = lv_obj_create(parent);
  lv_obj_remove_style_all(o);
  lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
  return o;
}
lv_obj_t *box(lv_obj_t *parent, int x, int y, int w, int h, uint32_t bg, int radius) {
  lv_obj_t *o = plain(parent);
  lv_obj_set_pos(o, x, y);
  lv_obj_set_size(o, w, h);
  lv_obj_set_style_bg_color(o, hex(bg), 0);
  lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(o, radius, 0);
  return o;
}
void set_text(lv_obj_t *l, const char *utf8) {
  static char shaped[768];  // UI task only
  xbp::text::shape(utf8, shaped, sizeof shaped);
  lv_label_set_text(l, shaped);
}
bool has_rtl(const char *s);
// Text containing Arabic reads right to left (a leading "+" or number then sits on the right, as in Rev 3, whose
// Arabic screen was RTL throughout); other text keeps its container's direction.
lv_obj_t *label(lv_obj_t *parent, const char *t, F f, lv_color_t c) {
  lv_obj_t *l = lv_label_create(parent);
  lv_obj_set_style_text_font(l, font(f), 0);
  lv_obj_set_style_text_color(l, c, 0);
  if (has_rtl(t)) lv_obj_set_style_base_dir(l, LV_BASE_DIR_RTL, 0);
  set_text(l, t);
  return l;
}
bool has_rtl(const char *s) {
  while (*s) {
    const uint32_t c = xbp::text::utf8_next(s);
    if (c >= 0x0590 && c <= 0x08FF) return true;
  }
  return false;
}
// A recipe name: one or two lines with an ellipsis, its own direction, aligned to the reading side.
lv_obj_t *name_label(lv_obj_t *parent, const char *name, F f, lv_color_t c, int w, int lines) {
  lv_obj_t *l = label(parent, name, f, c);
  lv_obj_set_width(l, w);
  lv_obj_set_height(l, lv_font_get_line_height(font(f)) * lines);
  lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
  lv_obj_set_style_base_dir(l, has_rtl(name) ? LV_BASE_DIR_RTL : LV_BASE_DIR_LTR, 0);
  lv_obj_set_style_text_align(l, ar() ? LV_TEXT_ALIGN_RIGHT : LV_TEXT_ALIGN_LEFT, 0);
  return l;
}

// ---- pressed feedback: a dark veil drawn over the object and its children while pressed (no layer, no opacity)
void veil_cb(lv_event_t *e) {
  lv_obj_t *o = (lv_obj_t *)lv_event_get_current_target(e);
  if (!lv_obj_has_state(o, LV_STATE_PRESSED)) return;
  lv_draw_rect_dsc_t d;
  lv_draw_rect_dsc_init(&d);
  d.bg_color = lv_color_black();
  d.bg_opa = LV_OPA_30;
  d.radius = lv_obj_get_style_radius(o, LV_PART_MAIN);
  lv_area_t a;
  lv_obj_get_coords(o, &a);
  lv_draw_rect(lv_event_get_layer(e), &d, &a);
}
// The veil is drawn in a callback, not by a style, so LVGL does not redraw the object on its own when the pressed
// state changes: without this, a tap showed nothing until something else moved (90-260 ms, owner's test 2026-11-19).
void press_redraw_cb(lv_event_t *e) { lv_obj_invalidate((lv_obj_t *)lv_event_get_current_target(e)); }
void pressable(lv_obj_t *o, lv_event_cb_t cb, void *data) {
  lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_remove_flag(o, LV_OBJ_FLAG_PRESS_LOCK);  // sliding off cancels, a scroll never presses (Rev 3 finding)
  lv_obj_add_event_cb(o, veil_cb, LV_EVENT_DRAW_POST, nullptr);
  lv_obj_add_event_cb(o, press_redraw_cb, LV_EVENT_PRESSED, nullptr);
  lv_obj_add_event_cb(o, press_redraw_cb, LV_EVENT_RELEASED, nullptr);
  lv_obj_add_event_cb(o, press_redraw_cb, LV_EVENT_PRESS_LOST, nullptr);
  if (cb) lv_obj_add_event_cb(o, cb, LV_EVENT_CLICKED, data);
}

void guard_taps(lv_obj_t *o, void *data);  // safe taps that open a recipe (defined with the recipe screen)
void guard_scrolling(lv_obj_t *o);

// ---- drawn icons
enum class Dots : uint8_t { Grinder, Brewer, Scale };
struct DotsInfo {
  Dots kind;
  uint32_t color;
  int dot = 8, pitch = 13, top = 18;  // Home's tiles; the manual pages draw it larger (manual_pages.inc)
};
const char *const DOT_ROWS[3][5] = {
    {"x.x.x", ".x.x.", "x.x.x", ".x.x.", "x.x.x"},  // grinder
    {"..x..", ".xxx.", "xxxxx", "xxxxx", ".xxx."},  // brewer
    {"xxxxx", "xxxxx", "xxxxx", "xxxxx", "xxxxx"},  // scale
};
void dots_cb(lv_event_t *e) {  // 5x5 dots, 8 px, pitch 13, centred 18 px below the tile's top
  lv_obj_t *o = (lv_obj_t *)lv_event_get_current_target(e);
  const DotsInfo *di = (const DotsInfo *)lv_event_get_user_data(e);
  lv_area_t c;
  lv_obj_get_coords(o, &c);
  const int d = di->dot, pitch = di->pitch, size = 4 * pitch + d;
  const int x0 = c.x1 + (lv_area_get_width(&c) - size) / 2, y0 = c.y1 + di->top;
  lv_draw_rect_dsc_t r;
  lv_draw_rect_dsc_init(&r);
  r.bg_color = hex(di->color);
  r.radius = LV_RADIUS_CIRCLE;
  for (int row = 0; row < 5; ++row)
    for (int col = 0; col < 5; ++col) {
      if (DOT_ROWS[(int)di->kind][row][col] != 'x') continue;
      lv_area_t a = {x0 + col * pitch, y0 + row * pitch, x0 + col * pitch + d - 1, y0 + row * pitch + d - 1};
      lv_draw_rect(lv_event_get_layer(e), &r, &a);
    }
}
struct CupInfo {
  demo::Cup cup;
  lv_color_t color;
};
// A cup for Omni, a dripper cone otherwise, with its top-left at (x, y).
void cup_shape(lv_layer_t *layer, demo::Cup cup, int x, int y, lv_color_t color) {
  if (cup == demo::Omni) {
    lv_draw_rect_dsc_t r;
    lv_draw_rect_dsc_init(&r);
    r.bg_color = color;
    r.radius = 2;
    lv_area_t lip = {x, y + 4, x + 21, y + 7};
    lv_draw_rect(layer, &r, &lip);
    r.radius = 5;
    lv_area_t body = {x + 3, y, x + 18, y + 17};
    lv_draw_rect(layer, &r, &body);
  } else {
    lv_draw_line_dsc_t l;
    lv_draw_line_dsc_init(&l);
    l.color = color;
    l.width = 5;
    l.round_start = l.round_end = 1;
    const lv_point_precise_t p[4] = {{(lv_value_precise_t)(x + 2), (lv_value_precise_t)(y + 2)}, {(lv_value_precise_t)(x + 20), (lv_value_precise_t)(y + 2)},
                                     {(lv_value_precise_t)(x + 11), (lv_value_precise_t)(y + 18)}, {(lv_value_precise_t)(x + 2), (lv_value_precise_t)(y + 2)}};
    for (int k = 0; k < 3; ++k) {
      l.p1 = p[k];
      l.p2 = p[k + 1];
      lv_draw_line(layer, &l);
    }
  }
}
// N3: the two shapes are drawn once, in white, into small ARGB8888 images, and each tile blits one with its colour
// (recolour keeps the anti-aliasing alpha). Three thick anti-aliased lines per tile cost about 2.5 ms of every
// scrolling frame on the panel (measured 2026-11-19); the blit is a 26 x 24 copy.
constexpr int ICON_PAD = 2, ICON_W = 26, ICON_H = 24;  // the shapes reach 2.5 px outside their nominal box
LV_DRAW_BUF_DEFINE_STATIC(g_icon_omni, ICON_W, ICON_H, LV_COLOR_FORMAT_ARGB8888);
LV_DRAW_BUF_DEFINE_STATIC(g_icon_cone, ICON_W, ICON_H, LV_COLOR_FORMAT_ARGB8888);
bool g_icons_ready = false;
void make_icons(lv_obj_t *parent) {
  if (g_icons_ready) return;
  LV_DRAW_BUF_INIT_STATIC(g_icon_omni);
  LV_DRAW_BUF_INIT_STATIC(g_icon_cone);
  for (int k = 0; k < 2; ++k) {
    lv_obj_t *cv = lv_canvas_create(parent);
    lv_canvas_set_draw_buf(cv, k ? &g_icon_cone : &g_icon_omni);
    lv_canvas_fill_bg(cv, lv_color_white(), LV_OPA_TRANSP);
    lv_layer_t layer;
    lv_canvas_init_layer(cv, &layer);
    cup_shape(&layer, k ? demo::Other : demo::Omni, ICON_PAD, ICON_PAD, lv_color_white());
    lv_canvas_finish_layer(cv, &layer);
    lv_obj_delete(cv);
  }
  g_icons_ready = true;
}
void cup_cb(lv_event_t *e) {  // bottom-left of a recipe tile
  lv_obj_t *o = (lv_obj_t *)lv_event_get_current_target(e);
  const CupInfo *ci = (const CupInfo *)lv_event_get_user_data(e);
  lv_area_t c;
  lv_obj_get_coords(o, &c);
  const int x = c.x1 + 10, y = c.y2 - 8 - 20;
  lv_layer_t *layer = lv_event_get_layer(e);
  if (!g_icons_ready || (g_dbg & DBG_DRAWN_ICONS)) return cup_shape(layer, ci->cup, x, y, ci->color);
  lv_draw_image_dsc_t d;
  lv_draw_image_dsc_init(&d);
  d.src = ci->cup == demo::Omni ? &g_icon_omni : &g_icon_cone;
  d.recolor = ci->color;
  d.recolor_opa = LV_OPA_COVER;
  const lv_area_t a = {x - ICON_PAD, y - ICON_PAD, x - ICON_PAD + ICON_W - 1, y - ICON_PAD + ICON_H - 1};
  lv_draw_image(layer, &d, &a);
}
void search_icon_cb(lv_event_t *e) {  // a magnifier, centred in the button
  lv_obj_t *o = (lv_obj_t *)lv_event_get_current_target(e);
  lv_area_t c;
  lv_obj_get_coords(o, &c);
  const int cx = (c.x1 + c.x2) / 2 - 2, cy = (c.y1 + c.y2) / 2 - 2;
  lv_draw_arc_dsc_t a;
  lv_draw_arc_dsc_init(&a);
  a.color = hex(TEXT);
  a.width = 3;
  a.center.x = cx;
  a.center.y = cy;
  a.radius = 8;
  a.start_angle = 0;
  a.end_angle = 360;
  lv_draw_arc(lv_event_get_layer(e), &a);
  lv_draw_line_dsc_t l;
  lv_draw_line_dsc_init(&l);
  l.color = hex(TEXT);
  l.width = 3;
  l.round_end = 1;
  l.p1 = {(lv_value_precise_t)(cx + 6), (lv_value_precise_t)(cy + 6)};
  l.p2 = {(lv_value_precise_t)(cx + 11), (lv_value_precise_t)(cy + 11)};
  lv_draw_line(lv_event_get_layer(e), &l);
}

// Event user data must outlive the objects: one static slot per drawn item.
DotsInfo g_dots[3];
CupInfo g_cups[64];
int g_ncups = 0;

// ---- the recipes shown: the library (N3) or the demo set (N2), as the tiles and rows draw them
char g_name_buf[lib::kNameMaxBytes + 1];
int source_count() { return g_lib ? (int)g_lib->size() : demo::recipe_count(); }
// The name points into g_name_buf (library) or the demo data, until the next call.
demo::Recipe source_recipe(int i) {
  if (!g_lib) return demo::recipe(i);
  const lib::Row &r = g_lib->row((size_t)i);
  const std::string_view n = g_lib->name((size_t)i);
  const size_t len = std::min(n.size(), sizeof g_name_buf - 1);
  std::memcpy(g_name_buf, n.data(), len);
  g_name_buf[len] = 0;
  demo::Recipe d{};
  d.name = g_name_buf;
  d.color = r.color;
  d.cup = r.cup == 1 ? demo::XPod : r.cup == 2 ? demo::Omni : demo::Other;  // xBloom: 1 xPod, 2 Omni, 3 other
  d.pours = r.n_pours;
  d.water_ml = (uint16_t)((r.water_dml + 5) / 10);
  d.dose_g = (uint8_t)std::min(255, (r.dose_dg + 5) / 10);
  d.ratio = r.dose_dg ? (uint8_t)std::min<uint32_t>(255, (r.water_dml + r.dose_dg / 2u) / r.dose_dg) : 0;
  d.favorite = r.flags & lib::kFavorite;
  d.shared = r.origin == lib::Origin::Shared;
  return d;
}
bool source_listed(int i) { return !g_lib || !(g_lib->row((size_t)i).flags & lib::kDeleted); }

// ---- recipe tile: pastel card, pour count large at the bottom right, cup at the bottom left
lv_obj_t *recipe_tile(lv_obj_t *parent, const demo::Recipe &r, int w, int h, bool show_name) {
  lv_obj_t *t = plain(parent);
  lv_obj_set_size(t, w, h);
  lv_obj_set_style_bg_color(t, hex(r.color), 0);
  lv_obj_set_style_bg_opa(t, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(t, R_SM, 0);
  lv_obj_set_style_base_dir(t, LV_BASE_DIR_LTR, 0);
  if (g_dbg & DBG_NO_TILE_BG) lv_obj_set_style_bg_opa(t, LV_OPA_TRANSP, 0);
  char n[4];
  snprintf(n, sizeof n, "%d", r.pours);
  if (!(g_dbg & DBG_NO_NUMBER)) {
    lv_obj_t *num = label(t, n, F::NumM64, darken(r.color, 36));
    lv_obj_align(num, LV_ALIGN_BOTTOM_RIGHT, -6, h < 90 ? 10 : 14);  // the glyph's foot sits on the tile's edge
  }
  if (show_name) {
    lv_obj_t *nm = name_label(t, r.name, F::B26, darken(r.color, 110), w - 20, 2);
    lv_obj_set_pos(nm, 10, 6);
  } else if (!(g_dbg & DBG_NO_CUP_NAME)) {
    lv_obj_set_pos(label(t, demo::cup_name(r.cup), F::M20, darken(r.color, 110)), 8, 6);
  }
  if (!(g_dbg & DBG_NO_CUP_ICON) && g_ncups < (int)(sizeof g_cups / sizeof g_cups[0])) {
    CupInfo *ci = &g_cups[g_ncups++];
    *ci = {r.cup, darken(r.color, 70)};
    lv_obj_add_event_cb(t, cup_cb, LV_EVENT_DRAW_MAIN_END, ci);
  }
  return t;
}

// ---- status bar: machine name and link state on the reading side, clock in the middle, radios opposite
// The machine's link as words and a colour (Status::bt), for the status bar and Settings > Machine (the owner,
// 2026-11-27: on-demand Bluetooth: a saved machine with the link closed is ready, not a fault).
const char *bt_text(int s) {
  switch (s) {
    case 3: return L("Connected", "متصل");
    case 2: return L("Connecting...", "جارٍ الاتصال");
    case 1: return L("Ready to connect", "جاهز للاتصال");
    case 4: return L("Not connected", "غير متصل");
    default: return L("No machine configured", "لم تُعدّ ماكينة");
  }
}
uint32_t bt_color(int s) {
  static const uint32_t col[5] = {RED, BT_BLUE, AMBER, GREEN, SUB};
  return col[s < 0 ? 0 : s > 4 ? 4 : s];
}
void refresh_status() {
  if (!g_time) return;
  char b[16];
  if (g_st.hh >= 0) snprintf(b, sizeof b, "%02d:%02d", g_st.hh, g_st.mm);
  else snprintf(b, sizeof b, "--:--");
  lv_label_set_text(g_time, b);
  const char *t;
  uint32_t bt;
  uint32_t tc = SUB;  // the status text
  if (g_st.bt >= 0) {  // the machine's real link (the owner, 2026-11-27): green, yellow, blue, red; the text as well
    bt = bt_color(g_st.bt);
    t = bt_text(g_st.bt);
    tc = bt;
  } else {
    bt = g_st.link == 1 ? GREEN : AMBER;
    t = g_st.link == 1 ? L("Connected", "متصل") : g_st.link == 2 ? L("Unknown", "غير معروف") : L("Not set up", "غير مُعدّ");
  }
  set_text(g_link, t);
  if (g_sb_name && g_sb_chev) {  // the group never reaches the clock: a long state (English "No machine configured")
    // leaves out the name and its arrow rather than cut or overlap the words
    lv_point_t tw, nw, cw;
    lv_text_get_size(&tw, t, font(F::M20), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    lv_text_get_size(&nw, g_st.device, font(F::M20), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    lv_text_get_size(&cw, "00:00", font(F::B26), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    const int room = W / 2 - cw.x / 2 - M - 12;
    const int need = nw.x + 8 + 12 + 8 + 10 + 8 + tw.x;
    const bool show = need <= room;
    if (lv_obj_has_flag(g_sb_name, LV_OBJ_FLAG_HIDDEN) == show) {
      show ? lv_obj_remove_flag(g_sb_name, LV_OBJ_FLAG_HIDDEN) : lv_obj_add_flag(g_sb_name, LV_OBJ_FLAG_HIDDEN);
      show ? lv_obj_remove_flag(g_sb_chev, LV_OBJ_FLAG_HIDDEN) : lv_obj_add_flag(g_sb_chev, LV_OBJ_FLAG_HIDDEN);
    }
  }
  if (!lv_color_eq(lv_obj_get_style_text_color(g_link, LV_PART_MAIN), hex(tc))) lv_obj_set_style_text_color(g_link, hex(tc), 0);
  lv_obj_set_style_bg_color(g_dot, hex(bt), 0);
  lv_obj_set_style_text_color(g_bt, hex(bt), 0);
  if (g_mode_badge && g_st.mode >= 0) {
    static const uint32_t bg[3] = {AMBER, GREEN, RED}, fg[3] = {0x1A1408, 0x0B1F0F, 0xFFFFFF};
    static const char *txt[3] = {"xBloom", "xBloom", "NO MACHINE"};
    const int m = std::min(2, g_st.mode);
    lv_obj_set_style_bg_color(g_mode_badge, hex(bg[m]), 0);
    lv_obj_set_style_text_color(g_mode_lbl, hex(fg[m]), 0);
    lv_label_set_text(g_mode_lbl, txt[m]);
  }
  if (g_wifi)  // green: the internet answers; yellow: connecting or checking; red: connected, no internet; grey: off
    lv_obj_set_style_text_color(g_wifi, hex(g_st.wifi == 1 ? GREEN : g_st.wifi == 2 ? AMBER : g_st.wifi == 3 ? RED : SUB), 0);
}
void build_status(lv_obj_t *scr) {
  g_mode_badge = g_mode_lbl = nullptr;  // a new screen: the old badge is gone
  lv_obj_t *sb = box(scr, 0, 0, W, SB, BG, 0);
  lv_obj_set_style_base_dir(sb, LV_BASE_DIR_LTR, 0);
  g_time = label(sb, "--:--", F::B26, hex(TEXT));
  lv_obj_align(g_time, LV_ALIGN_CENTER, 0, 2);
  if (g_lib) {  // Production: no demo mark, only the brewing mode's badge
    lv_obj_t *badge = box(sb, 0, 0, 92, 18, DEMO_BADGE_BG, 2);
    if (g_lib) {  // a longer mark: same left edge as the N2 one, growing to the right, away from the clock
      lv_obj_set_width(badge, LV_SIZE_CONTENT);
      lv_obj_set_style_pad_hor(badge, 6, 0);
      // English: right of the clock, growing right; Arabic: left of the clock, growing left (the machine's name and
      // its link text sit on the right there: a long badge such as NO MACHINE must not run into them)
      if (ar()) lv_obj_align(badge, LV_ALIGN_RIGHT_MID, -(W / 2 + 90 - 46), 1);
      else lv_obj_align(badge, LV_ALIGN_LEFT_MID, W / 2 + 90 - 46, 1);
    } else {
      lv_obj_align(badge, LV_ALIGN_CENTER, 90, 1);
    }
    lv_obj_t *bl = lv_label_create(badge);
    lv_obj_set_style_text_font(bl, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(bl, hex(DEMO_BADGE_FG), 0);
    lv_label_set_text(bl, g_lib ? g_badge : kDemoMark);
    g_mode_badge = badge, g_mode_lbl = bl;
    lv_obj_center(bl);
  }
  g_bt = label(sb, LV_SYMBOL_BLUETOOTH, F::Sym20, hex(AMBER));
  lv_obj_align(g_bt, ar() ? LV_ALIGN_LEFT_MID : LV_ALIGN_RIGHT_MID, ar() ? M : -M, 2);
  lv_obj_t *wifi = g_wifi = label(sb, LV_SYMBOL_WIFI, F::Sym20, hex(SUB));
  lv_obj_align(wifi, ar() ? LV_ALIGN_LEFT_MID : LV_ALIGN_RIGHT_MID, ar() ? M + 34 : -M - 34, 2);
  lv_obj_t *dev = g_sb_dev = plain(sb);
  lv_obj_set_size(dev, LV_SIZE_CONTENT, SB);
  lv_obj_set_flex_flow(dev, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(dev, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(dev, 8, 0);
  lv_obj_set_style_base_dir(dev, ar() ? LV_BASE_DIR_RTL : LV_BASE_DIR_LTR, 0);
  lv_obj_align(dev, ar() ? LV_ALIGN_TOP_RIGHT : LV_ALIGN_TOP_LEFT, ar() ? -M : M, 0);
  pressable(dev, sb_dev_cb, nullptr);
  lv_obj_t *dn = g_sb_name = label(dev, g_st.device, F::M20, hex(TEXT));
  lv_obj_set_style_base_dir(dn, LV_BASE_DIR_LTR, 0);
  g_sb_chev = label(dev, ar() ? LV_SYMBOL_LEFT : LV_SYMBOL_RIGHT, F::Sym16, hex(TEXT));
  g_dot = plain(dev);
  lv_obj_set_size(g_dot, 10, 10);
  lv_obj_set_style_radius(g_dot, 5, 0);
  lv_obj_set_style_bg_opa(g_dot, LV_OPA_COVER, 0);
  g_link = label(dev, "", F::M20, hex(SUB));
  refresh_status();
}

// ---- tab bar
void tab_clicked(lv_event_t *e) { show_tab((Tab)(intptr_t)lv_event_get_user_data(e)); }
void build_tabs(lv_obj_t *scr) {
  lv_obj_t *bar = box(scr, 0, H - TABBAR_H, W, TABBAR_H, TABBAR, 0);
  lv_obj_set_style_base_dir(bar, LV_BASE_DIR_LTR, 0);  // tabs are placed with mx()
  const char *names[3] = {L("xBloom", "الرئيسية"), L("Recipes", "وصفاتي"), L("Schedule", "المواعيد")};
  // the owner (2026-11-26): the same order on the screen in both languages, left to right: Schedule, Home, My Recipes
  static const int slot[3] = {1, 2, 0};  // by Tab: Home in the middle, Recipes on the right, Schedule on the left
  for (int k = 0; k < 3; ++k) {
    lv_obj_t *b = plain(bar);
    lv_obj_set_size(b, W / 3, TABBAR_H);
    lv_obj_set_pos(b, slot[k] * (W / 3), 0);  // physical positions: not mirrored for Arabic
    pressable(b, tab_clicked, (void *)(intptr_t)k);
    g_tab_lbl[k] = label(b, names[k], F::B26, hex(MUTED));
    lv_obj_center(g_tab_lbl[k]);
    g_tabs[k] = b;
  }
}

// ---- Home: three module tiles, then favourites with the next schedule
lv_obj_t *g_home_favs = nullptr;
void home_favs_fill() {  // the favourite tiles (again after a favourite is saved)
  if (!g_home_favs) return;
  lv_obj_clean(g_home_favs);
  g_ncups = 0;  // the tiles' cup slots are only used here
  for (int i = 0, n = 0; i < source_count() && n < 12; ++i) {
    if (!source_listed(i)) continue;
    const demo::Recipe r = source_recipe(i);
    if (!r.favorite) continue;
    lv_obj_t *tile = recipe_tile(g_home_favs, r, 210, 122, true);
    pressable(tile, nullptr, nullptr);
    guard_taps(tile, (void *)(intptr_t)(i + 1));
    ++n;
  }
}
void build_home(lv_obj_t *p) {
  const int fav_h = 186, fav_y = CONTENT_H - 10 - fav_h, tile_y = 6, tile_h = fav_y - G - tile_y;
  const int tile_w = (W - 2 * M - 2 * G) / 3;
  struct {
    const char *en, *a;
    Dots d;
    uint32_t bg, fg;
  } tiles[3] = {{"Grinder", "المطحنة", Dots::Grinder, GRINDER_BG, GRINDER_FG},
                {"Brewer", "الصب", Dots::Brewer, BREWER_BG, BREWER_FG},
                {"Scale", "الميزان", Dots::Scale, SCALE_BG, SCALE_FG}};
  for (int k = 0; k < 3; ++k) {
    lv_obj_t *t = box(p, mx(M + k * (tile_w + G), tile_w), tile_y, tile_w, tile_h, tiles[k].bg, R);
    pressable(t, manual_tile_cb, (void *)(intptr_t)k);
    g_dots[k] = {tiles[k].d, tiles[k].fg};
    lv_obj_add_event_cb(t, dots_cb, LV_EVENT_DRAW_MAIN_END, &g_dots[k]);
    lv_obj_align(label(t, L(tiles[k].en, tiles[k].a), F::B40, hex(tiles[k].fg)), LV_ALIGN_BOTTOM_MID, 0, -8);
  }
  lv_obj_t *fav = box(p, M, fav_y, W - 2 * M, fav_h, FAV_PANEL, R);
  lv_obj_t *ft = label(fav, L("Favorite Recipes", "الوصفات المفضلة"), F::B26, hex(TEXT));
  lv_obj_align(ft, ar() ? LV_ALIGN_TOP_RIGHT : LV_ALIGN_TOP_LEFT, ar() ? -20 : 20, 6);
  if (g_ph) {
    home_next_make(fav);  // B3: the next real schedule
  } else if (demo::schedule_count()) {
    const demo::Schedule &s = demo::schedule(0);
    char b[64];
    snprintf(b, sizeof b, "%s %02d:%02d", L("Next", "الموعد القادم"), s.hh, s.mm);  // shape() keeps 07:00 in order
    lv_obj_t *nx = label(fav, b, F::M22, hex(NEXT_TEXT));
    lv_obj_set_style_base_dir(nx, ar() ? LV_BASE_DIR_RTL : LV_BASE_DIR_LTR, 0);
    lv_obj_align(nx, ar() ? LV_ALIGN_TOP_LEFT : LV_ALIGN_TOP_RIGHT, ar() ? 12 : -12, 12);
  }
  lv_obj_t *fr = plain(fav);
  lv_obj_set_pos(fr, 16, fav_h - 134);
  lv_obj_set_size(fr, W - 2 * M - 16, 126);
  lv_obj_add_flag(fr, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(fr, LV_DIR_HOR);
  lv_obj_set_scrollbar_mode(fr, LV_SCROLLBAR_MODE_OFF);
  lv_obj_set_flex_flow(fr, LV_FLEX_FLOW_ROW);
  lv_obj_set_style_pad_column(fr, 12, 0);
  lv_obj_set_style_base_dir(fr, ar() ? LV_BASE_DIR_RTL : LV_BASE_DIR_LTR, 0);
  guard_scrolling(fr);
  g_home_favs = fr;
  home_favs_fill();
}

// ---- My Recipes: title, search, + New, the Created / Shared / Favorites capsule, one column of rows.
// N3: the list is virtual. A fixed pool of row objects is placed at the rows in view and bound to their recipe
// when a row comes into view, so 500 recipes cost the same objects and memory as 14 (PERFORMANCE_BUDGET.md).
constexpr int ROW_H = 96, ROW_PITCH = ROW_H + 8, POOL = 6;  // the list shows at most 4 rows at once
struct Slot {
  lv_obj_t *row = nullptr, *tile = nullptr, *num = nullptr, *cup_name = nullptr, *name = nullptr, *meta = nullptr;
  CupInfo cup{};
  int bound = -1;  // position in g_view, -1 none
  // what the objects show now, so a bind changes only what differs
  uint32_t color = 0xFFFFFFFF;
  int pours = -1;
  int cup_kind = -1;
  int8_t name_rtl = -1;
};
// Comparison mode DBG_N2_ROWS: the N2 structure (one real row per recipe in a flex column), up to N2_ROWS rows,
// enough for the measured scroll range, so N2 and N3 lists can be compared on the same content and motion.
constexpr int N2_ROWS = 24;
Slot g_slot[N2_ROWS];
lv_obj_t *g_spacer = nullptr, *g_empty = nullptr;
uint32_t g_binds = 0, g_bind_us_total = 0, g_bind_us_max = 0;
int64_t (*g_clock)() = nullptr;

bool chip_match(const demo::Recipe &r) { return g_chip == 2 ? r.favorite : g_chip == 1 ? r.shared : !r.shared; }
void meta_line(const demo::Recipe &r, char *b, size_t n) {
  // While searching every library is listed together: a shared recipe says so at the start of its line.
  const char *tag = g_searching && r.shared ? L("Shared   |   ", "مشاركة   |   ") : "";
  if (ar()) snprintf(b, n, "%s%u مل   |   %u جم   |   %u صبات   |   1:%u", tag, r.water_ml, r.dose_g, r.pours, r.ratio);
  else snprintf(b, n, "%s%u ml   |   %u g   |   %u pours   |   1:%u", tag, r.water_ml, r.dose_g, r.pours, r.ratio);
}

void make_slot(lv_obj_t *list, Slot &s) {
  lv_obj_t *c = s.row = plain(list);
  lv_obj_set_size(c, W - 2 * M, ROW_H);
  lv_obj_set_flex_flow(c, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(c, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(c, 16, 0);
  lv_obj_set_style_radius(c, R_SM, 0);
  lv_obj_add_flag(c, LV_OBJ_FLAG_HIDDEN);
  pressable(c, nullptr, nullptr);
  guard_taps(c, &s);  // opens the recipe this slot shows at release time, only on a real tap
  lv_obj_t *t = s.tile = plain(c);
  lv_obj_set_size(t, 84, 84);
  lv_obj_set_style_bg_opa(t, (g_dbg & DBG_NO_TILE_BG) ? LV_OPA_TRANSP : LV_OPA_COVER, 0);
  lv_obj_set_style_radius(t, R_SM, 0);
  lv_obj_set_style_base_dir(t, LV_BASE_DIR_LTR, 0);
  if (!(g_dbg & DBG_NO_NUMBER)) {
    s.num = label(t, "0", F::NumM64, hex(TEXT));
    lv_obj_align(s.num, LV_ALIGN_BOTTOM_RIGHT, -6, 10);  // the glyph's foot sits on the tile's edge
  }
  if (!(g_dbg & DBG_NO_CUP_NAME)) {
    s.cup_name = label(t, "", F::M20, hex(TEXT));
    lv_obj_set_pos(s.cup_name, 8, 6);
  }
  if (!(g_dbg & DBG_NO_CUP_ICON)) lv_obj_add_event_cb(t, cup_cb, LV_EVENT_DRAW_MAIN_END, &s.cup);
  lv_obj_t *mid = plain(c);
  const int mid_w = W - 2 * M - 84 - 60;
  lv_obj_set_size(mid, mid_w, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(mid, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(mid, 2, 0);
  if (!(g_dbg & DBG_NO_NAME)) {
    s.name = label(mid, "", F::B26, hex(TEXT));
    lv_obj_set_width(s.name, mid_w);
    lv_obj_set_height(s.name, lv_font_get_line_height(font(F::B26)));
    lv_label_set_long_mode(s.name, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_align(s.name, ar() ? LV_TEXT_ALIGN_RIGHT : LV_TEXT_ALIGN_LEFT, 0);
  }
  if (!(g_dbg & DBG_NO_META)) {
    s.meta = label(mid, "", F::M22, hex(DIM));
    lv_obj_set_style_base_dir(s.meta, ar() ? LV_BASE_DIR_RTL : LV_BASE_DIR_LTR, 0);  // set once: fixed per language
    lv_obj_set_width(s.meta, mid_w);
    lv_label_set_long_mode(s.meta, LV_LABEL_LONG_MODE_CLIP);
  }
  label(c, ar() ? LV_SYMBOL_LEFT : LV_SYMBOL_RIGHT, F::Sym20, hex(CHEVRON));
}

// Binding runs in the frame's scroll step, so its time comes out of the drawing budget (a frame must be ready
// about 23.6 ms after the previous one, ADR-013). Every style call refreshes the object even when the value is the
// same, and the text direction is inherited and affects layout, so each property is set only when it changes.
void bind_slot(Slot &s, int pos) {
  const int64_t t0 = g_clock ? g_clock() : 0;
  const demo::Recipe r = source_recipe(g_view[(size_t)pos]);
  if (!(g_dbg & DBG_N2_ROWS)) lv_obj_set_y(s.row, pos * ROW_PITCH);
  if (r.color != s.color) {
    s.color = r.color;
    lv_obj_set_style_bg_color(s.tile, hex(r.color), 0);
    if (s.num) lv_obj_set_style_text_color(s.num, darken(r.color, 36), 0);
    if (s.cup_name) lv_obj_set_style_text_color(s.cup_name, darken(r.color, 110), 0);
  }
  char b[96];
  if (s.num && r.pours != s.pours) {
    s.pours = r.pours;
    snprintf(b, sizeof b, "%u", (unsigned)r.pours);
    lv_label_set_text(s.num, b);
  }
  if (s.cup_name && r.cup != s.cup_kind) set_text(s.cup_name, demo::cup_name(r.cup));
  s.cup_kind = r.cup;
  s.cup = {r.cup, darken(r.color, 70)};
  if (s.name) {
    const int8_t rtl = has_rtl(r.name) ? 1 : 0;
    if (rtl != s.name_rtl) {
      s.name_rtl = rtl;
      lv_obj_set_style_base_dir(s.name, rtl ? LV_BASE_DIR_RTL : LV_BASE_DIR_LTR, 0);
    }
    set_text(s.name, r.name);
  }
  if (s.meta) {
    meta_line(r, b, sizeof b);
    set_text(s.meta, b);
  }
  lv_obj_remove_flag(s.row, LV_OBJ_FLAG_HIDDEN);
  lv_obj_invalidate(s.tile);
  s.bound = pos;
  ++g_binds;
  if (g_clock) {
    const uint32_t us = (uint32_t)(g_clock() - t0);
    g_bind_us_total += us;
    if (us > g_bind_us_max) g_bind_us_max = us;
  }
}

// Places the pool on the rows in view: row `pos` always uses slot pos % POOL, so a window of POOL rows never
// shares a slot, and only rows that newly come into view are bound.
void update_window() {
  if (!g_recipe_list || (g_dbg & DBG_N2_ROWS)) return;
  const int n = (int)g_view.size();
  int first = (int)lv_obj_get_scroll_y(g_recipe_list) / ROW_PITCH - 1;
  if (first < 0) first = 0;
  for (int pos = first; pos < first + POOL; ++pos) {
    Slot &s = g_slot[pos % POOL];
    if (!s.row) continue;
    if (pos >= n) {
      if (s.bound != -1) lv_obj_add_flag(s.row, LV_OBJ_FLAG_HIDDEN), s.bound = -1;
    } else if (s.bound != pos) {
      bind_slot(s, pos);
    }
  }
}
void list_scroll_cb(lv_event_t *) { update_window(); }

// Rebuilds g_view from the chip and the search query; best matches first while searching. keep_scroll (after an
// edit, W2): the list stays where it was, and every row in view is bound again.
void refresh_view(bool keep_scroll = false) {
  const int32_t y0 = keep_scroll && g_recipe_list ? lv_obj_get_scroll_y(g_recipe_list) : 0;
  g_view.clear();
  const std::string q = lib::search_key(g_query.c_str());
  std::vector<std::pair<int, int>> hits;
  std::vector<std::string> demo_keys;  // the demo set has no index: its keys are made here (search only)
  if (!g_lib && !q.empty()) demo_keys.resize((size_t)source_count());
  // The search looks through every library at once: created, account and shared (no chip filter while searching).
  for (int i = 0; i < source_count(); ++i) {
    if (!source_listed(i)) continue;
    const demo::Recipe r = source_recipe(i);
    if (!g_searching && !chip_match(r)) continue;
    int score = 0;
    if (!q.empty()) {
      if (!g_lib) demo_keys[(size_t)i] = lib::search_key(r.name);
      score = lib::match_score(g_lib ? g_lib->key((size_t)i) : std::string_view(demo_keys[(size_t)i]), q);
      if (score < 0) continue;
    }
    hits.push_back({score, i});
  }
  if (!q.empty()) {
    auto key_of = [&](int i) { return g_lib ? g_lib->key((size_t)i) : std::string_view(demo_keys[(size_t)i]); };
    std::stable_sort(hits.begin(), hits.end(), [&](const auto &a, const auto &b) {
      return lib::ranks_before(a.first, key_of(a.second), b.first, key_of(b.second));
    });
  }
  g_view.reserve(hits.size());
  for (const auto &h : hits) g_view.push_back(h.second);
  if (!g_recipe_list) return;
  const int n = (int)g_view.size();
  if (g_dbg & DBG_N2_ROWS) {
    for (int k = 0; k < N2_ROWS; ++k)
      if (k < n) bind_slot(g_slot[k], k);
      else lv_obj_add_flag(g_slot[k].row, LV_OBJ_FLAG_HIDDEN);
    lv_obj_update_layout(g_recipe_list);
    lv_obj_scroll_to_y(g_recipe_list, 0, LV_ANIM_OFF);
    return;
  }
  lv_obj_set_height(g_spacer, n ? n * ROW_PITCH - 8 : 1);
  if (g_empty) {
    set_text(g_empty, q.empty() ? L("No recipes here yet", "لا توجد وصفات هنا") : L("No matching recipes", "لا توجد وصفات مطابقة"));
    lv_obj_set_style_base_dir(g_empty, ar() ? LV_BASE_DIR_RTL : LV_BASE_DIR_LTR, 0);
    n ? lv_obj_add_flag(g_empty, LV_OBJ_FLAG_HIDDEN) : lv_obj_remove_flag(g_empty, LV_OBJ_FLAG_HIDDEN);
  }
  for (Slot &s : g_slot)
    if (s.row) lv_obj_add_flag(s.row, LV_OBJ_FLAG_HIDDEN), s.bound = -1;
  lv_obj_update_layout(g_recipe_list);
  lv_obj_scroll_to_y(g_recipe_list, y0, LV_ANIM_OFF);  // LVGL keeps the scroll inside the new height
  update_window();
}

void apply_chip() {
  const int cell = (W - 2 * M - 8) / 3;
  lv_obj_set_x(g_pill, mx(4 + g_chip * cell, cell, W - 2 * M));
  for (int k = 0; k < 3; ++k) lv_obj_set_style_text_color(g_chip_lbl[k], hex(k == g_chip ? 0x000000 : MUTED), 0);
  refresh_view();
}
void chip_clicked(lv_event_t *e) {
  g_chip = (int)(intptr_t)lv_event_get_user_data(e);
  apply_chip();
}
void search_btn_cb(lv_event_t *);  // search (defined with the keyboard)
void ed_new_cb(lv_event_t *);      // the editor (W2), defined after the keyboard
void ed_edit_cb(lv_event_t *);
lib::Err (*g_save)(lib::Recipe &) = nullptr;

void build_recipes(lv_obj_t *p) {
  lv_obj_t *t = g_title = label(p, L("My Recipes", "وصفاتي"), F::B40, hex(TEXT));
  lv_obj_align(t, ar() ? LV_ALIGN_TOP_RIGHT : LV_ALIGN_TOP_LEFT, ar() ? -M : M,
               (56 - lv_font_get_line_height(font(F::B40))) / 2);
  lv_obj_t *sb = g_sb_btn = box(p, mx(W - M - 140 - 12 - 56, 56), 2, 56, 52, SEG_BG, 26);
  pressable(sb, search_btn_cb, nullptr);
  lv_obj_add_event_cb(sb, search_icon_cb, LV_EVENT_DRAW_MAIN_END, nullptr);
  lv_obj_t *add = g_add_btn = box(p, mx(W - M - 140, 140), 2, 140, 52, SEG_BG, 26);
  pressable(add, g_save ? ed_new_cb : nullptr, nullptr);  // W2: a new recipe (write builds only)
  lv_obj_center(label(add, L("+  New", "+  جديد"), F::B26, hex(TEXT)));

  lv_obj_t *cap = g_cap = box(p, M, 60, W - 2 * M, 52, SEG_BG, 26);
  const int cell = (W - 2 * M - 8) / 3;
  g_pill = box(cap, 4, 4, cell, 44, 0xFFFFFF, 22);
  const char *chips[3][2] = {{"Created", "أنشأتها"}, {"Shared", "المشاركة"}, {"Favorites", "المفضلة"}};
  for (int k = 0; k < 3; ++k) {
    lv_obj_t *hit = plain(cap);
    lv_obj_set_pos(hit, mx(4 + k * cell, cell, W - 2 * M), 0);
    lv_obj_set_size(hit, cell, 52);
    lv_obj_add_flag(hit, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(hit, LV_OBJ_FLAG_PRESS_LOCK);
    lv_obj_add_event_cb(hit, chip_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)k);
    g_chip_lbl[k] = label(hit, L(chips[k][0], chips[k][1]), F::B26, hex(MUTED));
    lv_obj_center(g_chip_lbl[k]);
  }

  lv_obj_t *list = g_recipe_list = plain(p);
  lv_obj_set_pos(list, M, 60 + 52 + 8);
  lv_obj_set_size(list, W - 2 * M, CONTENT_H - (60 + 52 + 8));
  lv_obj_add_flag(list, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(list, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_OFF);
  lv_obj_set_style_base_dir(list, ar() ? LV_BASE_DIR_RTL : LV_BASE_DIR_LTR, 0);
  if (g_dbg & DBG_N2_ROWS) {
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(list, 8, 0);
    for (Slot &s : g_slot) make_slot(list, s);
  } else {
    g_spacer = plain(list);  // gives the list its full height; the rows are placed over it
    lv_obj_set_size(g_spacer, 1, 1);
    for (int k = 0; k < POOL; ++k) make_slot(list, g_slot[k]);
  }
  lv_obj_add_event_cb(list, list_scroll_cb, LV_EVENT_SCROLL, nullptr);
  guard_scrolling(list);
  g_empty = label(p, "", F::M22, hex(DIM));  // shown when the chip or the search leaves no row
  lv_obj_align(g_empty, LV_ALIGN_TOP_MID, 0, 60 + 52 + 8 + 48);
  lv_obj_add_flag(g_empty, LV_OBJ_FLAG_HIDDEN);
  apply_chip();
}

// ---- Schedule: title and + New, then one card per schedule
void build_schedule(lv_obj_t *p) {
  if (g_ph) return build_schedule_plan(p);  // B3: the real schedules
  lv_obj_set_flex_flow(p, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_hor(p, M, 0);
  lv_obj_set_style_pad_ver(p, 2, 0);
  lv_obj_set_style_pad_row(p, 6, 0);
  lv_obj_set_style_base_dir(p, ar() ? LV_BASE_DIR_RTL : LV_BASE_DIR_LTR, 0);
  lv_obj_t *top = plain(p);
  lv_obj_set_size(top, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(top, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(top, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_t *t = label(top, L("Schedule", "المواعيد"), F::B40, hex(TEXT));
  lv_obj_set_flex_grow(t, 1);
  lv_obj_t *add = box(top, 0, 0, 140, 52, ACCENT, R_SM);
  pressable(add, nullptr, nullptr);
  lv_obj_center(label(add, L("+ New", "+ جديد"), F::B26, hex(0x000000)));
  lv_obj_t *list = plain(p);
  lv_obj_set_width(list, LV_PCT(100));
  lv_obj_set_flex_grow(list, 1);
  lv_obj_add_flag(list, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(list, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_OFF);
  lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(list, 8, 0);
  for (int i = 0; i < demo::schedule_count(); ++i) {
    const demo::Schedule &s = demo::schedule(i);
    lv_obj_t *c = box(list, 0, 0, 10, 96, CARD, R_SM);
    lv_obj_set_width(c, LV_PCT(100));
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(c, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(c, 12, 0);
    lv_obj_set_style_pad_hor(c, 16, 0);
    pressable(c, nullptr, nullptr);
    char b[16];
    snprintf(b, sizeof b, "%02d:%02d", s.hh, s.mm);
    lv_obj_t *tm = label(c, b, F::B40, hex(s.paused ? DIM : TEXT));
    lv_obj_set_width(tm, 124);
    lv_obj_set_style_base_dir(tm, LV_BASE_DIR_LTR, 0);
    lv_obj_t *mid = plain(c);
    lv_obj_set_size(mid, 370, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(mid, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(mid, 2, 0);
    name_label(mid, s.name ? s.name : demo::recipe(s.recipe).name, F::B26, hex(TEXT), 370, 1);
    char sub[96];
    snprintf(sub, sizeof sub, "%s  -  %s", L(s.days_en, s.days_ar), s.ready_mode ? L("Ready by", "جاهز عند") : L("Start at", "يبدأ عند"));
    lv_obj_t *sl = label(mid, sub, F::M20, hex(SUB));
    lv_obj_set_width(sl, 370);
    lv_label_set_long_mode(sl, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_t *w = label(c, L(s.when_en, s.when_ar), F::M20, hex(s.paused ? AMBER : GREEN));
    lv_obj_set_width(w, 136);
  }
}
// ---- taps that open a recipe (N3): every press on a recipe row or Home favourite goes through the N1 ScrollGuard.
// A release opens only if the finger stayed within the slop, the press was short, no scroll was in progress and the
// last scroll (or fling) ended at least settle_ms before the press. A tap that stops a fling opens nothing.
xbp::ScrollGuard g_guard;
uint32_t g_opened = 0;
void open_detail(int src);
void tap_event(lv_event_t *e) {
  lv_point_t p;
  switch (lv_event_get_code(e)) {
    case LV_EVENT_PRESSED:
      lv_indev_get_point(lv_indev_active(), &p);
      g_guard.press(p.x, p.y, lv_tick_get());
      break;
    case LV_EVENT_PRESSING:
      lv_indev_get_point(lv_indev_active(), &p);
      g_guard.move(p.x, p.y);
      break;
    case LV_EVENT_RELEASED:
      if (g_guard.release(lv_tick_get())) {
        // a list row carries its Slot (the recipe it shows now); a Home favourite carries its source index + 1
        const intptr_t d = (intptr_t)lv_event_get_user_data(e);
        int src = -1;
        if (d > 0 && d <= 1024) src = (int)d - 1;
        else if (d > 1024) {
          const Slot *s = (const Slot *)d;
          if (s->bound >= 0 && s->bound < (int)g_view.size()) src = g_view[(size_t)s->bound];
        }
        if (src >= 0) {
          ++g_opened;
          open_detail(src);
        }
      }
      break;
    case LV_EVENT_PRESS_LOST:
      g_guard.release(lv_tick_get() + 100000);  // the finger left, or a scroll took over: never a tap
      break;
    default:
      break;
  }
}
void scroll_state_cb(lv_event_t *e) {  // any list that can move: rows inside it must not open while it does
  if (lv_event_get_code(e) == LV_EVENT_SCROLL_BEGIN) g_guard.scroll_begin();
  else g_guard.scroll_end(lv_tick_get());
}
void guard_taps(lv_obj_t *o, void *data) {
  for (lv_event_code_t c : {LV_EVENT_PRESSED, LV_EVENT_PRESSING, LV_EVENT_RELEASED, LV_EVENT_PRESS_LOST})
    lv_obj_add_event_cb(o, tap_event, c, data);
}
void guard_scrolling(lv_obj_t *o) {
  lv_obj_add_event_cb(o, scroll_state_cb, LV_EVENT_SCROLL_BEGIN, nullptr);
  lv_obj_add_event_cb(o, scroll_state_cb, LV_EVENT_SCROLL_END, nullptr);
}

// ---- the recipe screen (N3, read-only), after Rev 3's: colour card, Coffee / Grind / RPM, the start button and a
// column per pour. Built on the first open and kept until the next build(); each open fills it from one record.
// Heart and pencil save through the library (W1/W2); start opens the brew page when a machine controller is set (N4).
constexpr int D_LW = 360, D_RX = M + D_LW + 24, D_RW = W - M - D_RX, D_TOP = 52, D_HDR = 176;
constexpr int D_STY = D_TOP + D_HDR + 8, D_STH = 88, D_BTH = 92, D_BTY = H - SB - 12 - D_BTH;
constexpr int D_CHY = D_TOP + 36, D_CHH = H - SB - 12 - D_CHY, D_BASE = D_CHH - 100, D_BARMAX = D_BASE - 34;
constexpr int D_POURS = 9;
struct PourCol {
  lv_obj_t *bar = nullptr, *vol = nullptr, *info = nullptr, *icon = nullptr, *temp = nullptr, *name = nullptr,
           *pause = nullptr;
  uint8_t pattern = 2;
};
const BrewHooks *g_brew = nullptr;  // N4 (B1): the brew page; nullptr = the start button does nothing
void brew_start_cb(lv_event_t *);
struct Detail {
  lv_obj_t *page = nullptr, *back = nullptr, *heart = nullptr, *heart_img = nullptr, *edit = nullptr;
  lv_obj_t *card = nullptr, *ghost = nullptr, *pours_lbl = nullptr, *cup_obj = nullptr, *cup_name = nullptr,
           *name = nullptr, *ratio = nullptr;
  lv_obj_t *stat_val[3] = {}, *start = nullptr, *title = nullptr, *chart = nullptr;
  PourCol col[D_POURS];
  CupInfo cup{};
  int src = -1;
};
Detail g_d;

// The heart: an implicit heart curve, (x² + y² − 1)³ − x²y³ ≤ 0, sampled 4 x 4 per pixel into a 24 x 24 alpha mask
// (no artwork), tinted red or grey.
constexpr int HEART = 24;
uint8_t g_heart_a8[HEART * HEART];
lv_image_dsc_t g_heart{};
void make_heart() {
  if (g_heart.data) return;
  for (int j = 0; j < HEART; ++j)
    for (int i = 0; i < HEART; ++i) {
      int n = 0;
      for (int a = 0; a < 4; ++a)
        for (int b = 0; b < 4; ++b) {
          const double x = ((i + (a + 0.5) / 4) / HEART - 0.5) * 2.7, y = (0.5 - (j + (b + 0.5) / 4) / HEART) * 2.7 + 0.1;
          const double q = x * x + y * y - 1;
          n += q * q * q - x * x * y * y * y <= 0;
        }
      g_heart_a8[j * HEART + i] = (uint8_t)(n * 255 / 16);
    }
  g_heart.header.magic = LV_IMAGE_HEADER_MAGIC;
  g_heart.header.cf = LV_COLOR_FORMAT_A8;
  g_heart.header.w = HEART;
  g_heart.header.h = HEART;
  g_heart.header.stride = HEART;
  g_heart.data_size = sizeof g_heart_a8;
  g_heart.data = g_heart_a8;
}

// Pour pattern icon (16 px): centred = ring and dot, circular = four arcs, spiral = two open rings and a dot.
void pattern_cb(lv_event_t *e) {
  lv_obj_t *o = (lv_obj_t *)lv_event_get_current_target(e);
  const PourCol *pc = (const PourCol *)lv_event_get_user_data(e);
  lv_area_t c;
  lv_obj_get_coords(o, &c);
  const int size = lv_area_get_width(&c), w = 2;
  const lv_color_t col = hex(PATTERN_ICON);
  lv_layer_t *layer = lv_event_get_layer(e);
  auto ring = [&](int d, lv_color_t cc, int a0, int a1) {
    lv_draw_arc_dsc_t a;
    lv_draw_arc_dsc_init(&a);
    a.color = cc;
    a.width = w;
    a.center.x = c.x1 + size / 2;
    a.center.y = c.y1 + size / 2;
    a.radius = d / 2;
    a.start_angle = a0;
    a.end_angle = a1;
    lv_draw_arc(layer, &a);
  };
  auto dot = [&](int d) {
    lv_draw_rect_dsc_t r;
    lv_draw_rect_dsc_init(&r);
    r.bg_color = col;
    r.radius = LV_RADIUS_CIRCLE;
    const int x = c.x1 + (size - d) / 2, y = c.y1 + (size - d) / 2;
    lv_area_t a = {x, y, x + d - 1, y + d - 1};
    lv_draw_rect(layer, &r, &a);
  };
  if (pc->pattern == 1) {
    ring(size, lv_color_darken(col, 120), 0, 360);
    dot(size / 2);
  } else if (pc->pattern == 3) {
    for (int k = 0; k < 4; ++k) ring(size, col, k * 90 + 12, k * 90 + 78);
  } else {
    ring(size, col, 0, 300);
    ring(size * 6 / 10, col, 60, 360);
    dot(w + 2);
  }
}
void detail_cup_cb(lv_event_t *e) {  // the card's cup icon, 22 x 20 like the tiles' (the shapes are shared)
  lv_obj_t *o = (lv_obj_t *)lv_event_get_current_target(e);
  lv_area_t c;
  lv_obj_get_coords(o, &c);
  cup_shape(lv_event_get_layer(e), g_d.cup.cup, c.x1, c.y1, g_d.cup.color);
}
// W1: favourite on / off, saved to the flash library at once (one segment and the index, atomic, ADR-014). On a
// failed save the heart keeps its old colour, so the screen never shows a state that is not on flash.
bool detail_recipe(int src, lib::Recipe &r);
uint32_t g_fav_saves = 0, g_fav_failures = 0;
void heart_cb(lv_event_t *) {
  lib::Recipe r;
  if (!g_save || g_d.src < 0 || !detail_recipe(g_d.src, r)) return;
  r.set(lib::kFavorite, !r.has(lib::kFavorite));
  if (g_save(r) != lib::Err::Ok) {
    ++g_fav_failures;
    return;
  }
  ++g_fav_saves;
  lv_obj_set_style_image_recolor(g_d.heart_img, hex(r.has(lib::kFavorite) ? RED : HEART_OFF), 0);
  home_favs_fill();
  if (g_chip == 2 && !g_searching) refresh_view();
}
void back_cb(lv_event_t *) {
  if (!g_d.page) return;
  lv_obj_add_flag(g_d.page, LV_OBJ_FLAG_HIDDEN);
  if (g_sb_dev) lv_obj_remove_flag(g_sb_dev, LV_OBJ_FLAG_HIDDEN);
  g_d.src = -1;
}
lv_obj_t *centered_label(lv_obj_t *parent, F f, lv_color_t c, int w) {
  lv_obj_t *l = label(parent, "", f, c);
  lv_obj_set_width(l, w);
  lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
  return l;
}
void build_detail() {
  make_heart();
  Detail &d = g_d;
  d.page = plain(g_scr);
  lv_obj_add_flag(d.page, LV_OBJ_FLAG_HIDDEN);  // hidden while it is built: nothing on screen is redrawn
  lv_obj_set_pos(d.page, 0, SB);
  lv_obj_set_size(d.page, W, H - SB);
  lv_obj_add_flag(d.page, LV_OBJ_FLAG_CLICKABLE);  // taps on the page never reach the list underneath
  lv_obj_set_style_base_dir(d.page, LV_BASE_DIR_LTR, 0);  // positions mirrored by mx(), as the other pages
  lv_obj_set_style_bg_opa(d.page, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_grad_color(d.page, hex(BG_MOD), 0);
  lv_obj_set_style_bg_grad_dir(d.page, LV_GRAD_DIR_VER, 0);
  lv_obj_set_style_bg_main_stop(d.page, 0, 0);
  lv_obj_set_style_bg_grad_stop(d.page, 150, 0);
  // back, heart, pencil
  d.back = plain(d.page);
  lv_obj_set_size(d.back, 60, 48);
  lv_obj_set_pos(d.back, mx(M - 12, 60), 2);
  pressable(d.back, back_cb, nullptr);
  lv_obj_t *arrow = lv_label_create(d.back);
  lv_obj_set_style_text_font(arrow, &lv_font_montserrat_28, 0);
  lv_obj_set_style_text_color(arrow, hex(TEXT), 0);
  lv_label_set_text(arrow, ar() ? LV_SYMBOL_RIGHT : LV_SYMBOL_LEFT);
  lv_obj_center(arrow);
  d.heart = plain(d.page);
  lv_obj_set_size(d.heart, 56, 48);
  lv_obj_set_pos(d.heart, mx(W - M - 56, 56), 2);
  if (g_save) pressable(d.heart, heart_cb, nullptr);  // read-only builds: the heart only shows the state
  d.heart_img = lv_image_create(d.heart);
  lv_image_set_src(d.heart_img, &g_heart);
  lv_obj_set_style_image_recolor_opa(d.heart_img, LV_OPA_COVER, 0);
  lv_obj_center(d.heart_img);
  d.edit = plain(d.page);
  lv_obj_set_size(d.edit, 56, 48);
  lv_obj_set_pos(d.edit, mx(W - M - 56 - 60, 56), 2);
  if (g_save) pressable(d.edit, ed_edit_cb, nullptr);  // W2: the editor (write builds only)
  lv_obj_t *pen = lv_label_create(d.edit);
  lv_obj_set_style_text_font(pen, &lv_font_montserrat_20, 0);
  lv_obj_set_style_text_color(pen, hex(TEXT), 0);
  lv_label_set_text(pen, LV_SYMBOL_EDIT);
  lv_obj_center(pen);
  // colour card
  d.card = box(d.page, mx(M, D_LW), D_TOP, D_LW, D_HDR, 0x000000, R_SM);
  lv_obj_set_style_base_dir(d.card, LV_BASE_DIR_LTR, 0);
  d.ghost = label(d.card, "0", F::NumB120, hex(TEXT));
  d.pours_lbl = label(d.card, L("POURS", "صبات"), F::M22, hex(TEXT));
  lv_obj_align(d.pours_lbl, LV_ALIGN_TOP_RIGHT, -14, 8);
  d.cup_obj = plain(d.card);
  lv_obj_set_size(d.cup_obj, 22, 20);
  lv_obj_set_pos(d.cup_obj, 16, 14);
  lv_obj_add_event_cb(d.cup_obj, detail_cup_cb, LV_EVENT_DRAW_MAIN_END, nullptr);
  d.cup_name = label(d.card, "", F::M22, hex(TEXT));
  lv_obj_set_style_base_dir(d.cup_name, LV_BASE_DIR_LTR, 0);
  lv_obj_set_pos(d.cup_name, 46, 8);
  d.name = label(d.card, "", F::B26, hex(CARD_INK));
  lv_obj_set_width(d.name, D_LW - 100);
  lv_obj_set_height(d.name, lv_font_get_line_height(font(F::B26)) * 2);
  lv_label_set_long_mode(d.name, LV_LABEL_LONG_MODE_DOTS);
  lv_obj_set_pos(d.name, 16, 40);
  d.ratio = label(d.card, "", F::B32, hex(CARD_INK));
  lv_obj_set_style_base_dir(d.ratio, LV_BASE_DIR_LTR, 0);
  // Coffee / Grind / RPM
  lv_obj_t *st = box(d.page, mx(M, D_LW), D_STY, D_LW, D_STH, STAT_BG, R_SM);
  lv_obj_set_style_border_color(st, hex(STAT_BORDER), 0);
  lv_obj_set_style_border_width(st, 1, 0);
  const char *sl[3] = {L("Coffee", "وزن البن"), L("Grind", "الطحن"), "RPM"};
  for (int k = 0; k < 3; ++k) {
    lv_obj_t *col = plain(st);
    lv_obj_set_pos(col, mx(k * D_LW / 3, D_LW / 3, D_LW), 0);
    lv_obj_set_size(col, D_LW / 3, D_STH);
    lv_obj_align(label(col, sl[k], F::M20, hex(SUB)), LV_ALIGN_TOP_MID, 0, 4);
    d.stat_val[k] = label(col, "", F::B32, hex(TEXT));
    lv_obj_set_style_base_dir(d.stat_val[k], LV_BASE_DIR_LTR, 0);
  }
  // start (shown, not active in this stage)
  d.start = box(d.page, mx(M, D_LW), D_BTY, D_LW, D_BTH, 0x000000, D_BTH / 2);
  lv_obj_t *sr = plain(d.start);
  lv_obj_set_size(sr, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(sr, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(sr, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(sr, 14, 0);
  lv_obj_set_style_base_dir(sr, LV_BASE_DIR_LTR, 0);  // the play mark first in both languages, as Rev 3
  lv_obj_center(sr);
  lv_obj_t *play = lv_label_create(sr);
  lv_obj_set_style_text_font(play, &lv_font_montserrat_28, 0);
  lv_obj_set_style_text_color(play, hex(START_INK), 0);
  lv_label_set_text(play, LV_SYMBOL_PLAY);
  label(sr, L("START", "ابدأ التحضير"), F::B32, hex(START_INK));
  if (g_brew) pressable(d.start, brew_start_cb, nullptr);  // N4: opens the brew page and loads the recipe
  if (g_brew) {  // B02: which machine START will use, before the tap (the owner, 2026-11-26)
    BrewView bv;
    g_brew->view(bv);
    lv_obj_t *mode = label(d.page, L("Real machine", "الماكينة الحقيقية"), F::M20, hex(GREEN));
    lv_obj_set_width(mode, 320);  // the free middle of the top row, between the icons and the back arrow
    lv_obj_set_style_text_align(mode, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(mode, (W - 320) / 2, 12);
  }
  // pours
  d.title = label(d.page, L("Pours", "الصبات"), F::B32, hex(TEXT));
  lv_obj_align(d.title, ar() ? LV_ALIGN_TOP_RIGHT : LV_ALIGN_TOP_LEFT, ar() ? -D_RX : D_RX, D_TOP - 12);
  d.chart = plain(d.page);
  lv_obj_set_pos(d.chart, mx(D_RX, D_RW), D_CHY);
  lv_obj_set_size(d.chart, D_RW, D_CHH);
  lv_obj_set_style_base_dir(d.chart, LV_BASE_DIR_LTR, 0);
  for (PourCol &pc : d.col) {
    pc.bar = box(d.chart, 0, 0, 10, 10, BAR, 4);
    pc.vol = centered_label(d.chart, F::B26, hex(TEXT), 10);
    lv_obj_set_style_base_dir(pc.vol, LV_BASE_DIR_LTR, 0);
    pc.info = plain(d.chart);
    lv_obj_set_flex_flow(pc.info, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(pc.info, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(pc.info, 4, 0);
    pc.icon = plain(pc.info);
    lv_obj_set_size(pc.icon, 16, 16);
    lv_obj_add_event_cb(pc.icon, pattern_cb, LV_EVENT_DRAW_MAIN_END, &pc);
    pc.temp = label(pc.info, "", F::M20, hex(SUB));
    lv_obj_set_style_base_dir(pc.temp, LV_BASE_DIR_LTR, 0);
    pc.name = centered_label(d.chart, F::M22, hex(TEXT), 10);
    pc.pause = centered_label(d.chart, F::M20, hex(SUB), 10);
  }
  lv_obj_add_flag(d.page, LV_OBJ_FLAG_HIDDEN);
}

// The full record of source item `src`: from the library store, or made from the N2 demo values.
bool detail_recipe(int src, lib::Recipe &r);
bool detail_recipe(int src, lib::Recipe &r) {
  if (g_lib) return g_lib->load(g_lib->row((size_t)src).id, r) == lib::Err::Ok;
  const demo::Recipe &dr = demo::recipe(src);
  r = lib::Recipe();
  r.name = dr.name;
  r.color = dr.color;
  r.cup = dr.cup == demo::XPod ? 1 : dr.cup == demo::Omni ? 2 : 3;
  r.dose_dg = (uint16_t)(dr.dose_g * 10);
  r.grind = 30;
  r.rpm = 80;
  r.origin = dr.shared ? lib::Origin::Shared : lib::Origin::Created;
  r.set(lib::kFavorite, dr.favorite);
  for (int k = 0; k < dr.pours; ++k) {
    lib::Pour q;
    q.volume_dml = (uint16_t)(dr.water_ml * 10 / dr.pours);
    q.temp_dc = (uint16_t)(k ? 950 : 930);
    q.pattern = (uint8_t)(k ? 2 : 1);
    q.pause_s = (uint8_t)(k ? 10 : 30);
    r.pours.push_back(q);
  }
  return true;
}

void set_label(lv_obj_t *l, const char *t, bool own_direction) {
  if (own_direction) lv_obj_set_style_base_dir(l, has_rtl(t) ? LV_BASE_DIR_RTL : LV_BASE_DIR_LTR, 0);
  set_text(l, t);
}

int g_detail_pours = 0;  // the recipe screen's pour count (diagnosis)
void open_detail(int src) {
  lib::Recipe r;
  if (src < 0 || src >= source_count() || !detail_recipe(src, r)) return;
  if (!g_d.page) build_detail();
  Detail &d = g_d;
  d.src = src;
  g_detail_pours = (int)r.pours.size();
  const uint32_t bg = r.color;
  char b[64];
  lv_obj_set_style_bg_color(d.page, lv_color_mix(hex(bg), hex(BG_MOD), 40), 0);
  lv_obj_set_style_image_recolor(d.heart_img, hex(r.has(lib::kFavorite) ? RED : HEART_OFF), 0);
  r.origin == lib::Origin::Shared ? lv_obj_add_flag(d.edit, LV_OBJ_FLAG_HIDDEN) : lv_obj_remove_flag(d.edit, LV_OBJ_FLAG_HIDDEN);
  // card
  lv_obj_set_style_bg_color(d.card, hex(bg), 0);
  const lv_color_t ink = darken(bg, 70), ghost = darken(bg, 30);
  snprintf(b, sizeof b, "%u", (unsigned)r.pours.size());
  lv_label_set_text(d.ghost, b);
  lv_obj_set_style_text_color(d.ghost, ghost, 0);
  lv_obj_align(d.ghost, LV_ALIGN_BOTTOM_RIGHT, -14, font(F::NumB120)->base_line - 6);  // the baseline 6 px above the edge
  lv_obj_set_style_text_color(d.pours_lbl, ghost, 0);
  const demo::Cup cup = r.cup == 1 ? demo::XPod : r.cup == 2 ? demo::Omni : demo::Other;
  d.cup = {cup, ink};
  set_text(d.cup_name, demo::cup_name(cup));
  lv_obj_set_style_text_color(d.cup_name, ink, 0);
  set_label(d.name, r.name.c_str(), true);
  lv_obj_set_style_text_align(d.name, has_rtl(r.name.c_str()) ? LV_TEXT_ALIGN_RIGHT : LV_TEXT_ALIGN_LEFT, 0);
  const double water = r.water_dml() / 10.0, dose = r.dose_dg / 10.0;
  if (dose > 0) snprintf(b, sizeof b, "1:%.3g   |   %.0fml", water / dose, water);
  else snprintf(b, sizeof b, "%.0fml", water);
  lv_label_set_text(d.ratio, b);
  lv_obj_align(d.ratio, LV_ALIGN_BOTTOM_LEFT, 16, -4);
  // Coffee / Grind / RPM
  char sv[3][24];
  if (r.kind == lib::Kind::WaterOnly) snprintf(sv[0], sizeof sv[0], "-");
  else snprintf(sv[0], sizeof sv[0], "%.3gg", dose);
  if (r.has(lib::kGrinderOn)) {
    snprintf(sv[1], sizeof sv[1], "%u", (unsigned)r.grind);
    snprintf(sv[2], sizeof sv[2], "%u", (unsigned)r.rpm);
  } else {
    snprintf(sv[1], sizeof sv[1], "%s", L("None", "بدون"));
    snprintf(sv[2], sizeof sv[2], "-");
  }
  for (int k = 0; k < 3; ++k) {
    set_label(d.stat_val[k], sv[k], true);
    lv_obj_set_style_text_color(d.stat_val[k], lv_color_lighten(hex(bg), 40), 0);
    lv_obj_align(d.stat_val[k], LV_ALIGN_BOTTOM_MID, 0, -2);
  }
  lv_obj_set_style_bg_color(d.start, hex(bg), 0);
  // pours: one column each, the first on the reading side
  const int n = (int)r.pours.size(), cols = n ? n : 1, gap = 6, cw = (D_RW - gap * (cols - 1)) / cols;
  const bool narrow = cw < 70;
  uint32_t maxv = 1;
  for (const lib::Pour &q : r.pours) maxv = q.volume_dml > maxv ? q.volume_dml : maxv;
  for (int k = 0; k < D_POURS; ++k) {
    PourCol &pc = d.col[k];
    lv_obj_t *objs[] = {pc.bar, pc.vol, pc.info, pc.name, pc.pause};
    if (k >= n) {
      for (lv_obj_t *o : objs) lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
      continue;
    }
    for (lv_obj_t *o : objs) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
    const lib::Pour &q = r.pours[(size_t)k];
    const int x = (ar() ? n - 1 - k : k) * (cw + gap);
    const int hb = std::max(4, (int)(D_BARMAX * (uint32_t)q.volume_dml / maxv));
    lv_obj_set_pos(pc.bar, x, D_BASE - hb);
    lv_obj_set_size(pc.bar, cw, hb);
    snprintf(b, sizeof b, narrow ? "%.0f" : "%.0fml", q.volume_dml / 10.0);
    lv_obj_set_style_text_font(pc.vol, font(narrow ? F::M22 : F::B26), 0);
    lv_label_set_text(pc.vol, b);
    lv_obj_set_width(pc.vol, cw);
    lv_obj_set_pos(pc.vol, x, D_BASE - hb - (narrow ? 30 : 36));
    lv_obj_set_pos(pc.info, x, D_BASE + 4);
    lv_obj_set_size(pc.info, cw, 30);
    pc.pattern = q.pattern;
    lv_obj_invalidate(pc.icon);
    snprintf(b, sizeof b, narrow ? "%.0f" : "%.0f\xC2\xB0" "C", q.temp_dc / 10.0);
    lv_label_set_text(pc.temp, b);
    char pn[48];
    if (!q.name.empty()) snprintf(pn, sizeof pn, "%s", q.name.c_str());
    else if (k == 0) snprintf(pn, sizeof pn, "%s", L("Bloom", "تفتّح"));
    else if (narrow) snprintf(pn, sizeof pn, "%d", k + 1);
    else snprintf(pn, sizeof pn, L("Pour %d", "صبة %d"), k + 1);
    lv_obj_set_style_text_font(pc.name, font(narrow ? F::M20 : F::M22), 0);
    set_label(pc.name, pn, true);
    lv_obj_set_width(pc.name, cw);
    lv_obj_set_pos(pc.name, x, D_BASE + 34);
    const bool agitate = q.flags & (lib::kAgitateBefore | lib::kAgitateAfter);
    snprintf(b, sizeof b, agitate ? L("%ds ~", "%d ث ~") : L("%ds", "%d ث"), (int)q.pause_s);
    set_label(pc.pause, b, true);
    lv_obj_set_width(pc.pause, cw);
    lv_obj_set_pos(pc.pause, x, D_BASE + 68);
  }
  if (g_sb_dev) lv_obj_add_flag(g_sb_dev, LV_OBJ_FLAG_HIDDEN);
  lv_obj_remove_flag(d.page, LV_OBJ_FLAG_HIDDEN);
  lv_obj_move_foreground(d.page);
}

// Building the recipe screen takes about 150 ms of LVGL time (90 objects; 270 ms for the first open on the panel,
// 2026-11-19). It is built once the panel has had no input for a second after a build, so neither the first open nor
// the language switch pays for it.
lv_timer_t *g_prebuild = nullptr;
void prebuild_cb(lv_timer_t *t) {
  if (g_d.page) {
    lv_timer_delete(t);
    g_prebuild = nullptr;
    return;
  }
  if (lv_display_get_inactive_time(nullptr) < 1000) return;
  build_detail();
  lv_timer_delete(t);
  g_prebuild = nullptr;
}

// ---- search (N3), after Rev 3's: the title row becomes a close button and a field; a keyboard covers the bottom.
// Typing applies the query 100 ms after the last key (Rev 3's pause), through the index keys (6-10 ms at 300 recipes);
// only the six pool rows are bound again. While the keyboard is up the list ends above it, so scrolling never redraws
// the keys. With the keyboard down the list keeps the approved My Recipes size and place (a taller list cost 5-7 fps
// on the panel, 2026-11-19), and the result count takes the chips' row.
constexpr int KB_H = 216, FIELD_X = M + 52 + 12, FIELD_W = W - M - FIELD_X, FIELD_H = 52, FIELD_PAD = 14;
struct Field {
  lv_obj_t *row = nullptr, *close = nullptr, *box = nullptr, *ph = nullptr, *label = nullptr, *caret = nullptr;
  std::string text;  // logical UTF-8, as typed
  size_t cur = 0;    // caret: a byte offset at a unit boundary
  int w = FIELD_W;   // the box width
  size_t max = 512;  // bytes (a recipe name: lib::kNameMaxBytes)
  bool mask = false;          // B2: a password: shown as one * per character, left to right
  void (*on_ok)() = nullptr;  // B2: what the OK key does for this field (nullptr: search / editor behaviour)
};
Field g_f;           // the search field
Field *g_ff = &g_f;  // the field the keyboard types into: search, or the recipe name in the editor (W2)
lv_obj_t *g_kb = nullptr;
int g_kb_mode = 1;  // 0 English, 1 Arabic, 2 digits, 3 English capitals (Shift held), 4 symbols
lv_timer_t *g_debounce = nullptr, *g_blink = nullptr;
uint32_t g_keys = 0, g_searches = 0, g_search_us = 0;
lv_obj_t *g_count = nullptr;  // "Results: N" in the chips' row while the keyboard is down

// Key maps as Rev 3's (logical text). The button matrix draws the display copies: Arabic letters are shaped once into
// their isolated forms, because the fonts hold presentation forms (ADR-011).
const char *const K_AR = "\xD8\xB9";  // ع: back to the Arabic letters
const char *MAP_EN[] = {"q", "w", "e", "r", "t", "y", "u", "i", "o", "p", "\n", "a", "s", "d", "f", "g", "h", "j", "k", "l",
                        "\n", LV_SYMBOL_UP, "z", "x", "c", "v", "b", "n", "m", LV_SYMBOL_BACKSPACE, "\n", "123", "#+=",
                        K_AR, LV_SYMBOL_LEFT, " ", LV_SYMBOL_RIGHT, LV_SYMBOL_OK, ""};
const char *MAP_EN_UP[] = {"Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P", "\n", "A", "S", "D", "F", "G", "H", "J", "K",
                           "L", "\n", LV_SYMBOL_UP, "Z", "X", "C", "V", "B", "N", "M", LV_SYMBOL_BACKSPACE, "\n", "123",
                           "#+=", K_AR, LV_SYMBOL_LEFT, " ", LV_SYMBOL_RIGHT, LV_SYMBOL_OK, ""};
const char *MAP_SYM[] = {"!", "@", "#", "$", "%", "^", "&", "*", "(", ")", "~", "\n", "-", "_", "=", "+", "[", "]", "{", "}",
                         "\\", "|", "`", "\n", ";", ":", "'", "\"", ",", ".", "<", ">", "/", "?", LV_SYMBOL_BACKSPACE, "\n",
                         "123", "abc", K_AR, LV_SYMBOL_LEFT, " ", LV_SYMBOL_RIGHT, LV_SYMBOL_OK, ""};
const char *MAP_AR[] = {"ض", "ص", "ث", "ق", "ف", "غ", "ع", "ه", "خ", "ح", "ج", "\n", "ش", "س", "ي", "ب", "ل", "ا", "ت",
                        "ن", "م", "ك", "ط", "\n", "ئ", "ء", "ؤ", "ر", "ى", "ة", "و", "ز", "ظ", "د", "ذ", LV_SYMBOL_BACKSPACE,
                        "\n", "123", "EN", LV_SYMBOL_LEFT, " ", LV_SYMBOL_RIGHT, LV_SYMBOL_OK, ""};
// The Arabic-Indic digits sit under their Latin twins: 1 over ١ ... 0 over ٠ (owner, 2026-11-19).
const char *MAP_NUM[] = {"1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "\n", "١", "٢", "٣", "٤", "٥", "٦", "٧", "٨", "٩",
                         "٠", "\n", "-", "/", ".", ",", "@", "_", "g", "ml", LV_SYMBOL_BACKSPACE, "\n", K_AR, "EN", "#+=",
                         LV_SYMBOL_LEFT, " ", LV_SYMBOL_RIGHT, LV_SYMBOL_OK, ""};
const uint32_t CTRL_EN[] = {4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 6, 4, 4, 4, 4, 4, 4, 4,
                                          6, 4, 4, 4, 3, 9, 3, 6};
const uint32_t CTRL_EN_UP[] = {4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4,
                                             6 | LV_BUTTONMATRIX_CTRL_CHECKED, 4, 4, 4, 4, 4, 4, 4, 6, 4, 4, 4, 3, 9, 3, 6};
const uint32_t CTRL_SYM[] = {4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4,
                                           4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 6, 4, 4, 4, 3, 9, 3, 6};
const uint32_t CTRL_AR[] = {4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4,
                                          4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 6, 4, 4, 3, 12, 3, 6};
const uint32_t CTRL_NUM[] = {4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4,
                                           4, 4, 4, 4, 4, 4, 4, 4, 6, 4, 4, 4, 3, 9, 3, 6};
const char **const MAPS[5] = {MAP_EN, MAP_AR, MAP_NUM, MAP_EN_UP, MAP_SYM};
const uint32_t *const CTRLS[5] = {CTRL_EN, CTRL_AR, CTRL_NUM, CTRL_EN_UP, CTRL_SYM};
constexpr int KB_MAX = 48;
XBP_PSRAM_BSS char g_kb_txt[5][KB_MAX][16];
const char *g_kb_disp[5][KB_MAX];
bool g_kb_shaped = false;
lv_font_t g_kb_font;  // Thmanyah Medium 26 with LVGL's symbols as fallback (backspace, arrows, OK, Shift)

void kb_prepare() {
  if (g_kb_shaped) return;
  for (int m = 0; m < 5; ++m) {
    int i = 0;
    for (; MAPS[m][i][0] && i < KB_MAX - 1; ++i) {
      const char *t = MAPS[m][i];
      if (has_rtl(t)) {
        xbp::text::shape(t, g_kb_txt[m][i], sizeof g_kb_txt[m][i]);
        g_kb_disp[m][i] = g_kb_txt[m][i];
      } else {
        g_kb_disp[m][i] = t;
      }
    }
    g_kb_disp[m][i] = "";
  }
  g_kb_font = *font(F::M26);
  g_kb_font.fallback = &lv_font_montserrat_20;
  g_kb_shaped = true;
}
void kb_apply() {
  lv_buttonmatrix_set_map(g_kb, g_kb_disp[g_kb_mode]);
  static_assert(sizeof(lv_buttonmatrix_ctrl_t) == sizeof(uint32_t), "button matrix control width");
  lv_buttonmatrix_set_ctrl_map(g_kb, reinterpret_cast<const lv_buttonmatrix_ctrl_t *>(CTRLS[g_kb_mode]));
}

// Units for the caret and backspace: a code point with the marks after it, or a whole emoji cluster.
size_t unit_after(const std::string &s, size_t at) {
  std::vector<uint32_t> cp;
  std::vector<size_t> off;
  const char *p = s.c_str() + at;
  while (*p) {
    off.push_back((size_t)(p - s.c_str()));
    cp.push_back(xbp::text::utf8_next(p));
  }
  off.push_back(s.size());
  if (cp.empty()) return at;
  size_t n = xbp::text::emoji_cluster_len(cp.data(), 0, cp.size());
  if (!n) {
    n = 1;
    while (n < cp.size() && xbp::text::is_mark(cp[n])) ++n;
  }
  return off[n];
}
size_t unit_before(const std::string &s, size_t at) {
  size_t i = 0, last = 0;
  while (i < at) {
    last = i;
    i = unit_after(s, i);
  }
  return last;
}

void field_caret() {
  Field &f = *g_ff;
  lv_obj_update_layout(f.box);
  int x;
  if (f.text.empty()) {
    x = ar() && !f.mask ? f.w - FIELD_PAD - 3 : FIELD_PAD;
  } else if (f.mask) {
    uint32_t idx = 0;
    for (const char *p = f.text.c_str(), *e = p + f.cur; p < e;) xbp::text::utf8_next(p), ++idx;
    lv_point_t pt;
    lv_label_get_letter_pos(f.label, idx, &pt);
    x = lv_obj_get_x(f.label) + pt.x;
  } else {
    char shaped[768];
    const std::string pre = f.text.substr(0, f.cur);
    xbp::text::shape(pre.c_str(), shaped, sizeof shaped);
    uint32_t idx = 0;
    for (const char *p = shaped; *p;) xbp::text::utf8_next(p), ++idx;
    lv_point_t pt;
    lv_label_get_letter_pos(f.label, idx, &pt);
    x = lv_obj_get_x(f.label) + pt.x;
  }
  lv_obj_set_x(f.caret, std::max(FIELD_PAD - 2, std::min(x, f.w - FIELD_PAD)));
}
void field_refresh() {
  Field &f = *g_ff;
  const bool empty = f.text.empty();
  empty ? lv_obj_remove_flag(f.ph, LV_OBJ_FLAG_HIDDEN) : lv_obj_add_flag(f.ph, LV_OBJ_FLAG_HIDDEN);
  empty ? lv_obj_add_flag(f.label, LV_OBJ_FLAG_HIDDEN) : lv_obj_remove_flag(f.label, LV_OBJ_FLAG_HIDDEN);
  if (!empty && f.mask) {
    std::string m;
    for (const char *p = f.text.c_str(); *p;) xbp::text::utf8_next(p), m += '*';
    lv_obj_set_style_base_dir(f.label, LV_BASE_DIR_LTR, 0);
    lv_label_set_text(f.label, m.c_str());
    lv_obj_align(f.label, LV_ALIGN_LEFT_MID, 0, 0);
  } else if (!empty) {
    const bool rtl = has_rtl(f.text.c_str());
    lv_obj_set_style_base_dir(f.label, rtl ? LV_BASE_DIR_RTL : LV_BASE_DIR_LTR, 0);
    set_text(f.label, f.text.c_str());
    lv_obj_align(f.label, rtl ? LV_ALIGN_RIGHT_MID : LV_ALIGN_LEFT_MID, 0, 0);
  }
  field_caret();
}
void count_refresh() {
  if (!g_count) return;
  char b[48];
  snprintf(b, sizeof b, L("Results: %u", "النتائج: %u"), (unsigned)g_view.size());
  set_text(g_count, b);
}
void debounce_cb(lv_timer_t *t) {
  lv_timer_pause(t);
  const int64_t t0 = g_clock ? g_clock() : 0;
  g_query = g_f.text;
  refresh_view();
  count_refresh();
  if (g_clock) g_search_us = (uint32_t)(g_clock() - t0);
  ++g_searches;
}
void ed_name_changed();
void field_changed() {
  field_refresh();
  if (g_ff->mask) return;  // a password: no search, no editor
  if (g_ff != &g_f) return ed_name_changed();  // the recipe name: no search
  if (!g_debounce) g_debounce = lv_timer_create(debounce_cb, 100, nullptr);
  lv_timer_reset(g_debounce);
  lv_timer_resume(g_debounce);
}
void field_insert(const char *t) {
  Field &f = *g_ff;
  if (f.text.size() + strlen(t) > f.max) return;
  f.text.insert(f.cur, t);
  f.cur += strlen(t);
  field_changed();
}
void field_backspace() {
  Field &f = *g_ff;
  if (!f.cur) return;
  const size_t b = unit_before(f.text, f.cur);
  f.text.erase(b, f.cur - b);
  f.cur = b;
  field_changed();
}
void field_move(int screen_dir) {  // arrows follow the screen: in a right-to-left line, left goes forward
  Field &f = *g_ff;
  const int logical = has_rtl(f.text.c_str()) ? -screen_dir : screen_dir;
  if (logical < 0 && f.cur) f.cur = unit_before(f.text, f.cur);
  else if (logical > 0 && f.cur < f.text.size()) f.cur = unit_after(f.text, f.cur);
  field_refresh();
}
void blink_cb(lv_timer_t *) {
  if (!g_ff->caret) return;
  const bool on = lv_obj_get_style_opa(g_ff->caret, LV_PART_MAIN) == LV_OPA_COVER;
  lv_obj_set_style_opa(g_ff->caret, on ? LV_OPA_TRANSP : LV_OPA_COVER, 0);
}

void list_place(int y, int h) {
  lv_obj_set_pos(g_recipe_list, M, y);
  lv_obj_set_height(g_recipe_list, h);
  if (g_empty) lv_obj_align(g_empty, LV_ALIGN_TOP_MID, 0, y + 48);
  lv_obj_update_layout(g_recipe_list);
  update_window();
}
void kb_show(bool on) {
  if (!g_kb) return;
  g_ff = &g_f;
  if (on) {
    lv_obj_remove_flag(g_kb, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(g_kb);
    lv_obj_remove_flag(g_f.caret, LV_OBJ_FLAG_HIDDEN);
    if (!g_blink) g_blink = lv_timer_create(blink_cb, 500, nullptr);
    if (g_count) lv_obj_add_flag(g_count, LV_OBJ_FLAG_HIDDEN);
    list_place(60, CONTENT_H - KB_H + TABBAR_H - 60 - 4);  // ends above the keyboard
  } else {
    lv_obj_add_flag(g_kb, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(g_f.caret, LV_OBJ_FLAG_HIDDEN);
    if (g_blink) lv_timer_delete(g_blink), g_blink = nullptr;
    if (g_count) {
      count_refresh();
      lv_obj_remove_flag(g_count, LV_OBJ_FLAG_HIDDEN);
    }
    list_place(60 + 52 + 8, CONTENT_H - (60 + 52 + 8));  // the approved list size and place
  }
}
void search_exit();
void ed_kb(bool on);
void kb_event(lv_event_t *e) {
  const uint32_t id = lv_buttonmatrix_get_selected_button(g_kb);
  if (id == LV_BUTTONMATRIX_BUTTON_NONE) return;
  const char **m = MAPS[g_kb_mode];
  const char *t = nullptr;
  for (uint32_t i = 0, n = 0; m[i][0]; ++i) {
    if (!strcmp(m[i], "\n")) continue;
    if (n++ == id) {
      t = m[i];
      break;
    }
  }
  (void)e;
  if (!t) return;
  ++g_keys;
  if (!strcmp(t, LV_SYMBOL_BACKSPACE)) field_backspace();
  else if (!strcmp(t, LV_SYMBOL_OK)) {
    if (g_ff->on_ok) g_ff->on_ok();
    else if (g_ff != &g_f) ed_kb(false);
    else if (g_f.text.empty()) search_exit();
    else kb_show(false);
  } else if (!strcmp(t, LV_SYMBOL_LEFT)) field_move(-1);
  else if (!strcmp(t, LV_SYMBOL_RIGHT)) field_move(1);
  else if (!strcmp(t, "EN") || !strcmp(t, "abc")) g_kb_mode = 0, kb_apply();
  else if (!strcmp(t, K_AR)) g_kb_mode = 1, kb_apply();
  else if (!strcmp(t, "123")) g_kb_mode = 2, kb_apply();
  else if (!strcmp(t, "#+=")) g_kb_mode = 4, kb_apply();
  else if (!strcmp(t, LV_SYMBOL_UP)) g_kb_mode = g_kb_mode == 3 ? 0 : 3, kb_apply();
  else field_insert(t);
}
void close_cb(lv_event_t *) { search_exit(); }
void field_tap_cb(lv_event_t *) { kb_show(true); }

// A text field: rounded box, placeholder, the text in its own direction, a caret. The search field and the
// recipe name (W2) are both made here, so they look and type the same.
void field_make(Field &f, lv_obj_t *parent, int x, int y, int w, const char *placeholder, lv_event_cb_t tap) {
  f.w = w;
  f.box = box(parent, x, y, w, FIELD_H, SEG_BG, R_SM);
  lv_obj_add_flag(f.box, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(f.box, tap, LV_EVENT_CLICKED, nullptr);
  f.ph = label(f.box, placeholder, F::M22, hex(DIM));
  lv_obj_set_style_base_dir(f.ph, ar() ? LV_BASE_DIR_RTL : LV_BASE_DIR_LTR, 0);
  lv_obj_align(f.ph, ar() ? LV_ALIGN_RIGHT_MID : LV_ALIGN_LEFT_MID, ar() ? -FIELD_PAD : FIELD_PAD, 0);
  f.label = label(f.box, "", F::M22, hex(TEXT));
  lv_obj_set_style_pad_hor(f.box, FIELD_PAD, 0);
  f.caret = plain(f.box);
  lv_obj_set_size(f.caret, 3, 30);
  lv_obj_set_style_bg_color(f.caret, hex(ACCENT), 0);
  lv_obj_set_style_bg_opa(f.caret, LV_OPA_COVER, 0);
  lv_obj_set_y(f.caret, (FIELD_H - 30) / 2);
  lv_obj_add_flag(f.caret, LV_OBJ_FLAG_IGNORE_LAYOUT);
}
void kb_build();
void search_build() {
  kb_prepare();
  lv_obj_t *p = g_pages[1];
  Field &f = g_f;
  f.row = plain(p);
  lv_obj_set_size(f.row, W, 56);
  lv_obj_set_style_base_dir(f.row, LV_BASE_DIR_LTR, 0);  // as Rev 3: the close button on the left in both languages
  f.close = box(f.row, M, 2, 52, 52, SEG_BG, 26);
  pressable(f.close, close_cb, nullptr);
  lv_obj_t *x = lv_label_create(f.close);
  lv_obj_set_style_text_font(x, &lv_font_montserrat_20, 0);
  lv_obj_set_style_text_color(x, hex(TEXT), 0);
  lv_label_set_text(x, LV_SYMBOL_CLOSE);
  lv_obj_center(x);
  field_make(f, f.row, FIELD_X, 2, FIELD_W, L("Search all recipes", "ابحث في كل الوصفات"), field_tap_cb);
  lv_obj_add_flag(f.row, LV_OBJ_FLAG_HIDDEN);
  g_count = label(p, "", F::M22, hex(SUB));
  lv_obj_set_style_base_dir(g_count, ar() ? LV_BASE_DIR_RTL : LV_BASE_DIR_LTR, 0);
  lv_obj_align(g_count, ar() ? LV_ALIGN_TOP_RIGHT : LV_ALIGN_TOP_LEFT, ar() ? -M - 8 : M + 8, 60 + 12);
  lv_obj_add_flag(g_count, LV_OBJ_FLAG_HIDDEN);
  if (!g_kb) kb_build();
}
// The keyboard: one for the screen, shared by the search and the editor (made by whichever comes first).
void kb_build() {
  kb_prepare();
  g_kb = lv_buttonmatrix_create(g_scr);
  lv_obj_remove_style_all(g_kb);
  lv_obj_set_size(g_kb, W, KB_H);
  lv_obj_align(g_kb, LV_ALIGN_BOTTOM_MID, 0, 0);
  lv_obj_set_style_base_dir(g_kb, LV_BASE_DIR_LTR, 0);  // key positions never mirror
  lv_obj_set_style_bg_color(g_kb, hex(TABBAR), 0);
  lv_obj_set_style_bg_opa(g_kb, LV_OPA_COVER, 0);
  lv_obj_set_style_pad_all(g_kb, 6, 0);
  lv_obj_set_style_pad_row(g_kb, 6, 0);
  lv_obj_set_style_pad_column(g_kb, 5, 0);
  lv_obj_set_style_bg_color(g_kb, hex(0x3A3A3C), LV_PART_ITEMS);
  lv_obj_set_style_bg_opa(g_kb, LV_OPA_COVER, LV_PART_ITEMS);
  lv_obj_set_style_text_color(g_kb, hex(TEXT), LV_PART_ITEMS);
  lv_obj_set_style_text_font(g_kb, &g_kb_font, LV_PART_ITEMS);
  lv_obj_set_style_radius(g_kb, 8, LV_PART_ITEMS);
  lv_obj_set_style_bg_color(g_kb, hex(0x636366), (lv_style_selector_t)LV_PART_ITEMS | LV_STATE_PRESSED);
  lv_obj_set_style_bg_color(g_kb, hex(ACCENT), (lv_style_selector_t)LV_PART_ITEMS | LV_STATE_CHECKED);
  lv_obj_set_style_text_color(g_kb, hex(0x111111), (lv_style_selector_t)LV_PART_ITEMS | LV_STATE_CHECKED);
  lv_obj_add_event_cb(g_kb, kb_event, LV_EVENT_VALUE_CHANGED, nullptr);
  g_kb_mode = ar() ? 1 : 0;
  kb_apply();
  lv_obj_add_flag(g_kb, LV_OBJ_FLAG_HIDDEN);
}
void search_enter() {
  if (!g_f.row) search_build();
  if (g_searching) return kb_show(true);
  g_searching = true;
  for (lv_obj_t *o : {g_title, g_sb_btn, g_add_btn, g_cap}) lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
  lv_obj_remove_flag(g_f.row, LV_OBJ_FLAG_HIDDEN);
  g_f.text.clear();
  g_f.cur = 0;
  field_refresh();
  g_query.clear();
  refresh_view();  // all recipes, whatever the chip: the search looks through the whole library
  kb_show(true);
}
void search_exit() {
  if (!g_searching) return;
  if (g_debounce) lv_timer_pause(g_debounce);
  kb_show(false);
  g_searching = false;
  lv_obj_add_flag(g_f.row, LV_OBJ_FLAG_HIDDEN);
  if (g_count) lv_obj_add_flag(g_count, LV_OBJ_FLAG_HIDDEN);
  for (lv_obj_t *o : {g_title, g_sb_btn, g_add_btn, g_cap}) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
  g_f.text.clear();
  g_f.cur = 0;
  g_query.clear();
  list_place(60 + 52 + 8, CONTENT_H - (60 + 52 + 8));
  apply_chip();
}
void search_btn_cb(lv_event_t *) { search_enter(); }

// ---- recipe editor (N3 W2), after Rev 3's: the name, Save and Delete on top, then two tabs.
// Basics: recipe type, grinding, cup; coffee weight, grind size, RPM. Pours: one chip per pour (add, remove), volume,
// temperature, wait after, flow, pattern, stirring. Nothing is saved unless lib::check() finds every value right;
// a new recipe starts with no coffee weight, so it is always chosen, never assumed (Rev 3). The editor is made on
// open and deleted on close; a value change only sets labels, a choice rebuilds the body (about 40 objects).
lib::Err (*g_remove)(const lib::Id &) = nullptr;
lib::Id (*g_new_id)() = nullptr;
enum EdF { E_DOSE, E_GRIND, E_RPM, E_VOL, E_TEMP, E_WAIT, E_FLOW, E_N };
struct Editor {
  lv_obj_t *page = nullptr, *body = nullptr, *sum = nullptr, *err = nullptr, *modal = nullptr;
  lv_obj_t *val[E_N] = {};
  Field name;
  lib::Recipe r;
  int src = -1;  // the library row edited; -1 = a new recipe
  int tab = 0, pour = 0, repeat = 0;
  bool water = false;
  uint16_t kept_dose = 0;
  uint8_t kept_grind = 0;
  std::string error;
};
Editor g_ed;
uint32_t g_ed_saves = 0, g_ed_failures = 0, g_ed_deletes = 0;
constexpr uint32_t ED_COLORS[] = {0x99C1C1, 0xCBBEAE, 0xBDB48B, 0xBD8DCB, 0xC2AEAF,
                                  0xA1A4C8, 0xD18A8D, 0xE7ACAE, 0xC8D6B5, 0xB0BDE0};
constexpr int ED_BW = W - 2 * M;  // the body width
void ed_build_body();
void ed_close();

void ed_vals() {
  Editor &e = g_ed;
  const lib::Recipe &r = e.r;
  char b[48];
  if (e.val[E_DOSE]) {
    if (r.dose_dg) snprintf(b, sizeof b, "%.3g g", r.dose_dg / 10.0);
    else snprintf(b, sizeof b, "--");
    lv_label_set_text(e.val[E_DOSE], b);
  }
  if (e.val[E_GRIND]) snprintf(b, sizeof b, "%u", (unsigned)r.grind), lv_label_set_text(e.val[E_GRIND], b);
  if (e.val[E_RPM]) snprintf(b, sizeof b, "%u", (unsigned)r.rpm), lv_label_set_text(e.val[E_RPM], b);
  if (!r.pours.empty()) {
    const lib::Pour &q = r.pours[(size_t)e.pour];
    if (e.val[E_VOL]) snprintf(b, sizeof b, "%.0f ml", q.volume_dml / 10.0), lv_label_set_text(e.val[E_VOL], b);
    if (e.val[E_TEMP]) snprintf(b, sizeof b, "%.0f\xC2\xB0" "C", q.temp_dc / 10.0), lv_label_set_text(e.val[E_TEMP], b);
    if (e.val[E_WAIT]) snprintf(b, sizeof b, "%u s", (unsigned)q.pause_s), lv_label_set_text(e.val[E_WAIT], b);
    if (e.val[E_FLOW]) snprintf(b, sizeof b, "%.1f", q.flow_d / 10.0), lv_label_set_text(e.val[E_FLOW], b);
  }
  const double w = r.water_dml() / 10.0;
  if (!e.water && r.dose_dg) snprintf(b, sizeof b, "1:%.3g   |   %.0f ml", w / (r.dose_dg / 10.0), w);
  else snprintf(b, sizeof b, "%.0f ml", w);
  lv_label_set_text(e.sum, b);
  if (e.error.empty()) {
    lv_obj_add_flag(e.err, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(e.sum, LV_OBJ_FLAG_HIDDEN);
  } else {
    set_label(e.err, e.error.c_str(), true);
    lv_obj_remove_flag(e.err, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(e.sum, LV_OBJ_FLAG_HIDDEN);
  }
}
int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
void ed_adjust(int f, int dir) {  // Rev 3's steps; holding a key goes faster
  Editor &e = g_ed;
  const int boost = e.repeat > 20 ? 10 : e.repeat > 6 ? 5 : 1;
  lib::Recipe &r = e.r;
  lib::Pour &q = r.pours[(size_t)e.pour];
  uint16_t lo, hi;
  switch (f) {
    case E_DOSE:
      lib::dose_range(r.cup, lo, hi);
      r.dose_dg = (uint16_t)(r.dose_dg ? clampi(r.dose_dg + dir * (boost > 1 ? 10 : 5), lo, hi) : clampi(150, lo, hi));
      break;
    case E_GRIND: r.grind = (uint8_t)clampi(r.grind + dir * boost, 1, 80); break;
    case E_RPM: r.rpm = (uint8_t)clampi(r.rpm + dir * 10, 60, 120); break;
    case E_VOL: q.volume_dml = (uint16_t)clampi((q.volume_dml + 5) / 10 * 10 + dir * boost * 10, 0, 2400); break;
    case E_TEMP: q.temp_dc = (uint16_t)clampi((q.temp_dc + 5) / 10 * 10 + dir * (boost > 1 ? 20 : 10), 400, 980); break;
    case E_WAIT: q.pause_s = (uint8_t)clampi(q.pause_s + dir * (boost > 1 ? 5 : 1), 0, 59); break;
    case E_FLOW: q.flow_d = (uint8_t)clampi(q.flow_d + dir, 30, 35); break;
    default: break;
  }
  e.error.clear();
  ed_vals();
}
void ed_step_event(lv_event_t *ev) {
  const intptr_t v = (intptr_t)lv_event_get_user_data(ev);
  const lv_event_code_t code = lv_event_get_code(ev);
  if (code == LV_EVENT_PRESSED) g_ed.repeat = 0;
  if (code == LV_EVENT_LONG_PRESSED_REPEAT) ++g_ed.repeat;
  ed_adjust((int)(v >> 1), (v & 1) ? 1 : -1);
}
// [ −   label / value   + ]
void ed_stepper(int x, int y, int w, int h, const char *name, int f) {
  lv_obj_t *c = box(g_ed.body, mx(x, w, ED_BW), y, w, h, CARD, R_SM);
  lv_obj_align(label(c, name, F::M20, hex(SUB)), LV_ALIGN_TOP_MID, 0, 4);
  lv_obj_t *v = g_ed.val[f] = label(c, "", F::B32, hex(TEXT));
  lv_obj_set_style_base_dir(v, LV_BASE_DIR_LTR, 0);
  lv_obj_align(v, LV_ALIGN_BOTTOM_MID, 0, -4);
  for (int side = 0; side < 2; ++side) {
    lv_obj_t *b = plain(c);
    lv_obj_set_size(b, 76, h);
    lv_obj_set_pos(b, side ? w - 76 : 0, 0);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_radius(b, R_SM, 0);
    lv_obj_set_style_bg_color(b, hex(0x3A3A3C), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_t *s = lv_label_create(b);
    lv_obj_set_style_text_font(s, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(s, hex(TEXT), 0);
    lv_label_set_text(s, side ? LV_SYMBOL_PLUS : LV_SYMBOL_MINUS);
    lv_obj_center(s);
    void *ud = (void *)(intptr_t)((f << 1) | side);
    lv_obj_add_event_cb(b, ed_step_event, LV_EVENT_PRESSED, ud);
    lv_obj_add_event_cb(b, ed_step_event, LV_EVENT_LONG_PRESSED_REPEAT, ud);
  }
}
// A choice; the chosen one is white with black text.
lv_obj_t *ed_choice(int x, int y, int w, int h, const char *t, bool on, lv_event_cb_t cb, intptr_t v,
                    F f = F::B26) {
  lv_obj_t *b = box(g_ed.body, mx(x, w, ED_BW), y, w, h, on ? 0xFFFFFF : SEG_BG, R_SM);
  pressable(b, cb, (void *)v);
  lv_obj_t *l = label(b, t, f, hex(on ? 0x000000 : TEXT));
  lv_obj_center(l);
  return b;
}
intptr_t ev_idx(lv_event_t *e) { return (intptr_t)lv_event_get_user_data(e); }
// Choices rebuild the body after the event: the pressed object is deleted with it, so never inside its own event.
void ed_rebuild_async(void *) {
  if (g_ed.page) ed_build_body();
}
void ed_rebuild() { lv_async_call(ed_rebuild_async, nullptr); }
void ed_set_water(bool water) {
  Editor &e = g_ed;
  lib::Recipe &r = e.r;
  e.water = water;
  if (e.water) {  // the values come back if the user returns to coffee
    if (r.dose_dg) e.kept_dose = r.dose_dg, e.kept_grind = r.grind;
    r.set(lib::kGrinderOn, false);
    r.dose_dg = 0;
  } else {
    r.set(lib::kGrinderOn, true);
    r.dose_dg = e.kept_dose;
    r.grind = e.kept_grind ? e.kept_grind : 45;
  }
  e.error.clear();
}
void ed_type_cb(lv_event_t *ev) {
  ed_set_water(ev_idx(ev) == 1);
  ed_rebuild();
}
void ed_grinder_cb(lv_event_t *ev) {
  lib::Recipe &r = g_ed.r;
  r.set(lib::kGrinderOn, ev_idx(ev) == 1);
  if (r.has(lib::kGrinderOn) && !r.grind) r.grind = 45;
  g_ed.error.clear();
  ed_rebuild();
}
void ed_cup_cb(lv_event_t *ev) {
  lib::Recipe &r = g_ed.r;
  r.cup = (uint8_t)ev_idx(ev);
  if (r.dose_dg) {  // a chosen weight stays inside what this cup takes
    uint16_t lo, hi;
    lib::dose_range(r.cup, lo, hi);
    r.dose_dg = (uint16_t)clampi(r.dose_dg, lo, hi);
  }
  g_ed.error.clear();
  ed_rebuild();
}
void ed_pick_pour_cb(lv_event_t *ev) {
  Editor &e = g_ed;
  const int i = (int)ev_idx(ev);
  if (i == (int)e.r.pours.size()) {  // a new pour starts like the last one, without its name
    lib::Pour q = e.r.pours.back();
    q.name.clear();
    e.r.pours.push_back(q);
  }
  e.pour = i;
  e.error.clear();
  ed_rebuild();
}
void ed_remove_pour_cb(lv_event_t *) {
  Editor &e = g_ed;
  if (e.r.pours.size() <= 1) return;
  e.r.pours.erase(e.r.pours.begin() + e.pour);
  if (e.pour >= (int)e.r.pours.size()) e.pour = (int)e.r.pours.size() - 1;
  e.error.clear();
  ed_rebuild();
}
void ed_pattern_cb(lv_event_t *ev) {
  g_ed.r.pours[(size_t)g_ed.pour].pattern = (uint8_t)ev_idx(ev);
  ed_rebuild();
}
void ed_stir_cb(lv_event_t *ev) {
  lib::Pour &q = g_ed.r.pours[(size_t)g_ed.pour];
  q.flags ^= ev_idx(ev) ? lib::kAgitateAfter : lib::kAgitateBefore;
  ed_rebuild();
}
void ed_tab_cb(lv_event_t *ev) {
  g_ed.tab = (int)ev_idx(ev);
  ed_rebuild();
}
void ed_note(int x, int y, int w, const char *t) {
  lv_obj_t *n = label(g_ed.body, t, F::M20, hex(SUB));
  lv_obj_set_width(n, w);
  lv_label_set_long_mode(n, LV_LABEL_LONG_MODE_WRAP);
  lv_obj_set_style_text_align(n, ar() ? LV_TEXT_ALIGN_RIGHT : LV_TEXT_ALIGN_LEFT, 0);
  lv_obj_set_pos(n, mx(x, w, ED_BW), y + 8);
}
void ed_build_body() {
  Editor &e = g_ed;
  lv_obj_clean(e.body);
  for (lv_obj_t *&v : e.val) v = nullptr;
  lib::Recipe &r = e.r;
  ed_choice(0, 0, 170, 48, L("Basics", "الأساسيات"), e.tab == 0, ed_tab_cb, 0);
  ed_choice(178, 0, 170, 48, L("Pours", "الصبات"), e.tab == 1, ed_tab_cb, 1);
  e.sum = label(e.body, "", F::B26, hex(TEXT));
  lv_obj_set_style_base_dir(e.sum, LV_BASE_DIR_LTR, 0);
  lv_obj_align(e.sum, ar() ? LV_ALIGN_TOP_LEFT : LV_ALIGN_TOP_RIGHT, 0, 8);
  e.err = label(e.body, "", F::M20, hex(AMBER));
  lv_obj_set_width(e.err, ED_BW - 360);
  lv_label_set_long_mode(e.err, LV_LABEL_LONG_MODE_WRAP);
  lv_obj_set_style_text_align(e.err, ar() ? LV_TEXT_ALIGN_LEFT : LV_TEXT_ALIGN_RIGHT, 0);
  lv_obj_align(e.err, ar() ? LV_ALIGN_TOP_LEFT : LV_ALIGN_TOP_RIGHT, 0, 2);
  constexpr int Y0 = 58;
  if (e.tab == 0) {
    constexpr int CW = (ED_BW - 16) / 2, LBL = 30, SEG = 52, ROW = LBL + SEG + 10, hw = (CW - 8) / 2;
    auto heading = [&](const char *t, int y) {
      lv_obj_t *l = label(e.body, t, F::M20, hex(SUB));
      lv_obj_align(l, ar() ? LV_ALIGN_TOP_RIGHT : LV_ALIGN_TOP_LEFT, 0, y);
    };
    heading(L("Recipe type", "نوع الوصفة"), Y0);
    ed_choice(0, Y0 + LBL, hw, SEG, L("Coffee", "قهوة"), !e.water, ed_type_cb, 0);
    ed_choice(hw + 8, Y0 + LBL, hw, SEG, L("Water only", "ماء فقط"), e.water, ed_type_cb, 1);
    if (!e.water) {
      heading(L("Grind with this recipe", "الطحن مع الوصفة"), Y0 + ROW);
      ed_choice(0, Y0 + ROW + LBL, hw, SEG, L("Yes", "نعم"), r.has(lib::kGrinderOn), ed_grinder_cb, 1);
      ed_choice(hw + 8, Y0 + ROW + LBL, hw, SEG, L("No", "لا"), !r.has(lib::kGrinderOn), ed_grinder_cb, 0);
      heading(L("Cup", "الكوب"), Y0 + 2 * ROW);
      const char *cups[4] = {"xPod", "Omni", L("Other", "أخرى"), L("Tea", "شاي")};
      const int cw = (CW - 18) / 4;
      for (int k = 0; k < 4; ++k)
        ed_choice(k * (cw + 6), Y0 + 2 * ROW + LBL, cw, SEG, cups[k], r.cup == k + 1, ed_cup_cb, k + 1, F::M20);
    }
    constexpr int RX = CW + 16, SH = 88, GAP = 8;
    if (!e.water) {
      ed_stepper(RX, Y0, CW, SH, L("Coffee weight", "وزن البن"), E_DOSE);
      if (r.has(lib::kGrinderOn)) {
        ed_stepper(RX, Y0 + SH + GAP, CW, SH, L("Grind size", "درجة الطحن"), E_GRIND);
        ed_stepper(RX, Y0 + 2 * (SH + GAP), CW, SH, "RPM", E_RPM);
      } else {
        ed_note(RX, Y0 + SH + GAP, CW,
                L("No grinding: the recipe only pours. Put ground coffee in the filter first.",
                  "بدون طحن: الوصفة تعتمد على الصب فقط. ضع القهوة المطحونة في الفلتر قبل البدء."));
      }
    } else {
      ed_note(RX, Y0, CW, L("Water only: no coffee and no grinding. Set the water on the Pours tab.",
                            "ماء فقط: بدون قهوة ولا طحن. حدد الماء من تبويب الصبات."));
    }
  } else {
    const int n = (int)r.pours.size();
    int x = 0;
    for (int k = 0; k < n + (n < lib::kMaxPours ? 1 : 0); ++k) {
      char t[12];
      snprintf(t, sizeof t, "%d", k + 1);
      lv_obj_t *c = ed_choice(x, Y0, 50, 50, k == n ? LV_SYMBOL_PLUS : t, k == e.pour, ed_pick_pour_cb, k);
      if (k == n) lv_obj_set_style_text_font(lv_obj_get_child(c, 0), &lv_font_montserrat_20, 0);
      x += 56;
    }
    if (n > 1) {
      lv_obj_t *d = ed_choice(ED_BW - 170, Y0, 170, 50, L("Remove pour", "احذف الصبة"), false, ed_remove_pour_cb, 0,
                              F::M20);
      lv_obj_set_style_text_color(lv_obj_get_child(d, 0), hex(0xFF8A80), 0);
    }
    constexpr int CW = (ED_BW - 8) / 2, SH = 80, Y1 = Y0 + 58, Y2 = Y1 + 2 * (SH + 8);
    ed_stepper(0, Y1, CW, SH, L("Volume", "الكمية"), E_VOL);
    ed_stepper(CW + 8, Y1, CW, SH, L("Temperature", "الحرارة"), E_TEMP);
    ed_stepper(0, Y1 + SH + 8, CW, SH, L("Wait after", "الانتظار بعدها"), E_WAIT);
    ed_stepper(CW + 8, Y1 + SH + 8, CW, SH, L("Flow rate", "التدفق"), E_FLOW);
    const uint8_t order[3] = {1, 3, 2};  // centred, circular, spiral (xBloom numbering 1, 3, 2)
    const char *pn[3] = {L("Centered", "مركزي"), L("Circular", "دائري"), L("Spiral", "حلزوني")};
    constexpr int pw = 148, aw = (ED_BW - 3 * (pw + 6) - 6) / 2;
    const lib::Pour &q = r.pours[(size_t)e.pour];
    for (int k = 0; k < 3; ++k) ed_choice(k * (pw + 6), Y2, pw, 50, pn[k], q.pattern == order[k], ed_pattern_cb, order[k], F::M20);
    ed_choice(3 * (pw + 6), Y2, aw, 50, L("Stir before", "تحريك قبل"), q.flags & lib::kAgitateBefore, ed_stir_cb, 0, F::M20);
    ed_choice(3 * (pw + 6) + aw + 6, Y2, aw, 50, L("Stir after", "تحريك بعد"), q.flags & lib::kAgitateAfter, ed_stir_cb, 1,
              F::M20);
  }
  ed_vals();
}

const char *ed_problem_text(lib::Problem p) {
  switch (p) {
    case lib::Problem::NameMissing: return L("Write the recipe name.", "اكتب اسم الوصفة.");
    case lib::Problem::NameTooLong: return L("The name is too long.", "الاسم أطول من اللازم.");
    case lib::Problem::DoseMissing: return L("Choose the coffee weight.", "حدد وزن البن.");
    case lib::Problem::DoseCup: return L("This coffee weight does not fit the cup.", "وزن البن لا يناسب هذا الكوب.");
    case lib::Problem::NoWater: return L("Add water to the pours.", "أضف ماء إلى الصبات.");
    case lib::Problem::Ratio:
      return L("Water to coffee must be between 1:5 and 1:25.", "نسبة الماء إلى البن يجب أن تكون بين 1:5 و1:25.");
    default: return L("A value is out of range.", "إحدى القيم خارج المدى.");
  }
}
int ed_problem_tab(lib::Problem p) {
  switch (p) {
    case lib::Problem::Volume: case lib::Problem::Temp: case lib::Problem::Flow: case lib::Problem::Pause:
    case lib::Problem::Pattern: case lib::Problem::NoWater: case lib::Problem::Pours: return 1;
    case lib::Problem::NameMissing: case lib::Problem::NameTooLong: case lib::Problem::Ratio: return -1;  // stays
    default: return 0;
  }
}
// Save: checked first, then written to flash (the heart's path, ADR-014). On failure the editor stays open with a
// message, and the list and the recipe screen keep showing what is on flash.
bool ed_save() {
  Editor &e = g_ed;
  if (!g_save) return false;
  lib::Recipe r = e.r;
  r.name = e.name.text;
  r.kind = lib::kind_of(r);
  const lib::Problem p = lib::check(r);
  if (p != lib::Problem::None) {
    e.error = ed_problem_text(p);
    const int t = ed_problem_tab(p);
    if (t >= 0 && t != e.tab) {
      e.tab = t;
      ed_build_body();
    } else {
      ed_vals();
    }
    return false;
  }
  if (e.src < 0) {  // the owner's own recipe: not test data, never flagged (provenance, ADR-017)
    if (!g_new_id) return false;
    r.id = g_new_id();
    r.origin = lib::Origin::Created;
    r.revision = 1;
    r.color = ED_COLORS[(g_lib ? g_lib->size() : 0) % 10];
  } else if (!r.account_id.empty()) {
    r.set(lib::kDirty, true);  // changed on the panel since the account last matched it (N5)
  }
  if (g_save(r) != lib::Err::Ok) {
    ++g_ed_failures;
    e.error = L("Could not save on the panel. Try again.", "تعذر الحفظ في الشاشة. حاول مرة أخرى.");
    ed_vals();
    return false;
  }
  ++g_ed_saves;
  const bool created = e.src < 0;
  ed_close();
  if (created && !g_searching && g_chip != 0) g_chip = 0, apply_chip();  // Rev 3: a new recipe shows under Created
  else refresh_view(true);
  home_favs_fill();
  if (g_lib) {
    const int i = g_lib->find(r.id);
    if (i >= 0) open_detail(i);
  }
  return true;
}
// Both delete the editor, so they run after the tap's own event (lv_async_call), never inside it.
void ed_save_async(void *) {
  if (g_ed.page) ed_save();
}
void ed_save_cb(lv_event_t *) { lv_async_call(ed_save_async, nullptr); }
void ed_back_async(void *) { ed_close(); }
void ed_back_cb(lv_event_t *) { lv_async_call(ed_back_async, nullptr); }

// Delete, after Rev 3's confirmation.
void ed_modal_close() {
  if (g_ed.modal) lv_obj_delete(g_ed.modal), g_ed.modal = nullptr;
}
bool ed_delete_now() {
  Editor &e = g_ed;
  ed_modal_close();
  if (e.src < 0 || !g_remove || !g_lib) return false;
  const lib::Id id = g_lib->row((size_t)e.src).id;
  if (g_remove(id) != lib::Err::Ok) {
    ++g_ed_failures;
    e.error = L("Could not delete on the panel. Try again.", "تعذر الحذف في الشاشة. حاول مرة أخرى.");
    ed_vals();
    return false;
  }
  ++g_ed_deletes;
  ed_close();
  back_cb(nullptr);  // the recipe screen showed the deleted recipe
  refresh_view(true);
  home_favs_fill();
  return true;
}
void ed_delete_yes_async(void *) {
  if (g_ed.page) ed_delete_now();
}
void ed_delete_yes_cb(lv_event_t *) { lv_async_call(ed_delete_yes_async, nullptr); }
void ed_delete_no_async(void *) { ed_modal_close(); }
void ed_delete_no_cb(lv_event_t *) { lv_async_call(ed_delete_no_async, nullptr); }
void ed_delete_ask() {
  Editor &e = g_ed;
  if (e.modal || e.src < 0) return;
  ed_kb(false);
  e.modal = plain(e.page);  // a veil over the editor; taps outside the dialog do nothing
  lv_obj_set_size(e.modal, W, H - SB);
  lv_obj_add_flag(e.modal, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_bg_color(e.modal, hex(0x000000), 0);
  lv_obj_set_style_bg_opa(e.modal, LV_OPA_70, 0);
  constexpr int MW = 500, MH = 230;
  lv_obj_t *c = box(e.modal, (W - MW) / 2, (H - SB - MH) / 2, MW, MH, CARD, R);
  lv_obj_t *t = label(c, L("Delete this recipe?", "حذف هذه الوصفة؟"), F::B32, hex(TEXT));
  lv_obj_align(t, LV_ALIGN_TOP_MID, 0, 22);
  lv_obj_t *n = name_label(c, e.r.name.c_str(), F::M22, hex(SUB), MW - 40, 1);
  lv_obj_set_style_text_align(n, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_align(n, LV_ALIGN_TOP_MID, 0, 76);
  lv_obj_t *keep = box(c, mx(30, 200, MW), MH - 90, 200, 60, SEG_BG, R_SM);
  pressable(keep, ed_delete_no_cb, nullptr);
  lv_obj_center(label(keep, L("Keep", "إبقاء"), F::B26, hex(TEXT)));
  lv_obj_t *del = box(c, mx(MW - 30 - 220, 220, MW), MH - 90, 220, 60, RED, R_SM);
  pressable(del, ed_delete_yes_cb, nullptr);
  lv_obj_center(label(del, L("Delete", "حذف"), F::B26, hex(TEXT)));
}
void ed_delete_cb(lv_event_t *) { ed_delete_ask(); }

// The name field types through the search keyboard (unchanged); the keyboard covers the bottom of the body.
void ed_name_changed() {
  if (!g_ed.error.empty() && g_ed.err) g_ed.error.clear(), ed_vals();
}
void ed_kb(bool on) {
  Editor &e = g_ed;
  if (!e.page) return;
  if (on) {
    if (!g_kb) kb_build();
    g_ff = &e.name;
    lv_obj_remove_flag(g_kb, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(g_kb);
    lv_obj_remove_flag(e.name.caret, LV_OBJ_FLAG_HIDDEN);
    if (!g_blink) g_blink = lv_timer_create(blink_cb, 500, nullptr);
    field_refresh();
  } else {
    if (g_kb && g_ff == &e.name) lv_obj_add_flag(g_kb, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(e.name.caret, LV_OBJ_FLAG_HIDDEN);
    if (g_blink) lv_timer_delete(g_blink), g_blink = nullptr;
    g_ff = &g_f;
  }
}
void ed_name_tap_cb(lv_event_t *) { ed_kb(true); }

void ed_close() {
  Editor &e = g_ed;
  if (!e.page) return;
  ed_kb(false);
  lv_obj_delete(e.page);
  e = Editor();
  if (g_sb_dev && !(g_d.page && !lv_obj_has_flag(g_d.page, LV_OBJ_FLAG_HIDDEN)))
    lv_obj_remove_flag(g_sb_dev, LV_OBJ_FLAG_HIDDEN);
}
// src: a library row to edit, or -1 for a new recipe. Only with a save function (write builds).
bool ed_open(int src) {
  if (!g_save || g_ed.page) return false;
  if (g_searching && g_kb) kb_show(false);
  Editor &e = g_ed;
  e = Editor();
  if (src >= 0) {
    if (!g_lib || src >= source_count() || !detail_recipe(src, e.r)) return false;
    if (e.r.origin == lib::Origin::Shared) return false;  // shared recipes are not edited (Rev 3)
    if (e.r.pours.empty()) e.r.pours.push_back(lib::Pour());
  } else {
    lib::Recipe &r = e.r;
    r = lib::Recipe();
    r.cup = 2;        // Omni
    r.dose_dg = 0;    // empty on purpose: the owner chooses it
    r.grind = 45;
    r.rpm = 90;
    r.set(lib::kGrinderOn, true);
    lib::Pour a, b;
    a.volume_dml = 600, a.temp_dc = 930, a.pattern = 3, a.pause_s = 30;
    b.volume_dml = 2100, b.temp_dc = 930, b.pattern = 2, b.pause_s = 0;
    r.pours = {a, b};
  }
  e.src = src;
  e.water = lib::is_water_only(e.r);
  e.page = plain(g_scr);
  lv_obj_set_pos(e.page, 0, SB);
  lv_obj_set_size(e.page, W, H - SB);
  lv_obj_add_flag(e.page, LV_OBJ_FLAG_CLICKABLE);  // taps never reach what is underneath
  lv_obj_set_style_base_dir(e.page, LV_BASE_DIR_LTR, 0);
  lv_obj_set_style_bg_color(e.page, hex(BG), 0);
  lv_obj_set_style_bg_opa(e.page, LV_OPA_COVER, 0);
  lv_obj_t *bk = plain(e.page);
  lv_obj_set_size(bk, 60, 52);
  lv_obj_set_pos(bk, mx(M - 12, 60), 2);
  pressable(bk, ed_back_cb, nullptr);
  lv_obj_t *arrow = lv_label_create(bk);
  lv_obj_set_style_text_font(arrow, &lv_font_montserrat_28, 0);
  lv_obj_set_style_text_color(arrow, hex(TEXT), 0);
  lv_label_set_text(arrow, ar() ? LV_SYMBOL_RIGHT : LV_SYMBOL_LEFT);
  lv_obj_center(arrow);
  constexpr int FX = M + 56, SVW = 130;
  const int DELW = src >= 0 ? 110 : 0, FW = W - M - SVW - 10 - (DELW ? DELW + 10 : 0) - FX;
  field_make(e.name, e.page, mx(FX, FW), 2, FW, L("Recipe name", "اسم الوصفة"), ed_name_tap_cb);
  e.name.max = lib::kNameMaxBytes;
  e.name.text = src >= 0 ? e.r.name : "";
  e.name.cur = e.name.text.size();
  lv_obj_add_flag(e.name.caret, LV_OBJ_FLAG_HIDDEN);
  {
    Field *keep = g_ff;
    g_ff = &e.name;
    field_refresh();
    g_ff = keep;
  }
  lv_obj_t *sv = box(e.page, mx(W - M - SVW, SVW), 2, SVW, FIELD_H, ACCENT, R_SM);
  pressable(sv, ed_save_cb, nullptr);
  lv_obj_center(label(sv, L("Save", "حفظ"), F::B26, hex(0x000000)));
  if (src >= 0 && g_remove) {
    lv_obj_t *dl = box(e.page, mx(W - M - SVW - 10 - DELW, DELW), 2, DELW, FIELD_H, SEG_BG, R_SM);
    pressable(dl, ed_delete_cb, nullptr);
    lv_obj_center(label(dl, L("Delete", "حذف"), F::M22, hex(0xFF8A80)));
  }
  e.body = plain(e.page);
  lv_obj_set_pos(e.body, M, 64);
  lv_obj_set_size(e.body, ED_BW, H - SB - 68);
  lv_obj_set_style_base_dir(e.body, LV_BASE_DIR_LTR, 0);
  ed_build_body();
  if (g_sb_dev) lv_obj_add_flag(g_sb_dev, LV_OBJ_FLAG_HIDDEN);
  lv_obj_move_foreground(e.page);
  if (src < 0) ed_kb(true);  // a new recipe starts with its name
  return true;
}
void ed_edit_cb(lv_event_t *) {
  if (g_d.src >= 0) ed_open(g_d.src);
}
void ed_new_cb(lv_event_t *) { ed_open(-1); }

#include "brew_page.inc"  // B3: Rev 3's brew page restored over B1's controls

}  // namespace

#include "settings_pages.inc"
#include "plan_pages.inc"
#include "manual_pages.inc"

void build(Lang lang, const Status &st) {
  if (g_set.timer) lv_timer_delete(g_set.timer);
  g_set = SetState();  // the settings page belonged to the old screen
  g_sched_list = g_home_next = g_auto_lbl = nullptr;  // B3: these belonged to the old screen too
  g_se = SchedEd();  // the schedule form, list and page
  g_mn = Manual();   // a manual page
  g_cof = Coffee();
  g_sv = Saver();
  if (g_ph && !g_sv_timer) g_sv_timer = lv_timer_create(saver_tick, 1000, nullptr);
  g_lang = lang;
  g_st = st;
  g_ncups = 0;
  g_shown_tab = -1;
  g_recipe_list = g_spacer = g_empty = nullptr;
  for (Slot &sl : g_slot) sl = Slot();
  g_d = Detail();  // the recipe screen belongs to the old screen; built again when the panel is idle
  g_home_favs = nullptr;
  if (g_debounce) lv_timer_delete(g_debounce), g_debounce = nullptr;
  if (g_blink) lv_timer_delete(g_blink), g_blink = nullptr;
  g_f = Field();
  g_ff = &g_f;
  g_ed = Editor();  // the editor belonged to the old screen
  if (g_bw.timer) lv_timer_delete(g_bw.timer);
  g_bw = Brew();  // the brew page belonged to the old screen; the controller keeps its state
  g_kb = nullptr;
  g_count = nullptr;
  g_searching = false;
  g_query.clear();
  if (g_prebuild) lv_timer_delete(g_prebuild);
  g_prebuild = lv_timer_create(prebuild_cb, 250, nullptr);
  lv_obj_t *old = g_scr;
  g_scr = lv_obj_create(nullptr);
  lv_obj_remove_style_all(g_scr);
  lv_obj_set_style_bg_color(g_scr, hex(BG), 0);
  lv_obj_set_style_bg_opa(g_scr, LV_OPA_COVER, 0);
  lv_obj_set_style_base_dir(g_scr, ar() ? LV_BASE_DIR_RTL : LV_BASE_DIR_LTR, 0);
  lv_obj_set_style_text_font(g_scr, font(F::M22), 0);
  lv_obj_remove_flag(g_scr, LV_OBJ_FLAG_SCROLLABLE);
  make_icons(g_scr);
  build_status(g_scr);
  for (int k = 0; k < 3; ++k) {
    g_pages[k] = plain(g_scr);
    lv_obj_set_pos(g_pages[k], 0, SB);
    lv_obj_set_size(g_pages[k], W, CONTENT_H);
    // Positions are mirrored by mx() for Arabic, as in Rev 3, so the page itself lays out left to right (an RTL
    // parent would mirror them a second time). Lists and rows that flow set their own direction.
    lv_obj_set_style_base_dir(g_pages[k], LV_BASE_DIR_LTR, 0);
  }
  build_home(g_pages[0]);
  build_recipes(g_pages[1]);
  build_schedule(g_pages[2]);
  build_tabs(g_scr);
  show_tab(g_tab);
  lv_screen_load(g_scr);
  if (old) lv_obj_delete(old);
}

// Showing the tab that is already shown changes nothing: LVGL invalidates a page on every hidden-flag call, even an
// unchanged one, which redrew the whole page (and, next frame, copied it into the other frame buffers).
void show_tab(Tab t) {
  g_tab = t;
  if (g_shown_tab == (int)t) return;
  g_shown_tab = (int)t;
  for (int k = 0; k < 3; ++k) {
    if (!g_pages[k]) continue;
    k == (int)t ? lv_obj_remove_flag(g_pages[k], LV_OBJ_FLAG_HIDDEN) : lv_obj_add_flag(g_pages[k], LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_style_text_color(g_tab_lbl[k], hex(k == (int)t ? TEXT : MUTED), 0);
  }
}

Tab current_tab() { return g_tab; }
Lang language() { return g_lang; }
void set_status(const Status &st) {
  // called every second by the app: redraw only on a change (the status bar is part of every frame)
  const bool same = st.device == g_st.device && st.link == g_st.link && st.hh == g_st.hh && st.mm == g_st.mm &&
                    st.demo == g_st.demo && st.wifi == g_st.wifi && st.bt == g_st.bt && st.mode == g_st.mode;
  g_st = st;
  if (!same) refresh_status();
}

void set_library(lib::Store *store, const char *badge) {
  g_lib = store;
  g_badge = badge ? badge : kDemoMark;
}
void set_data_label(const char *label) { g_data_label = label; }
void library_changed() {
  refresh_view(true);
  home_favs_fill();
}
void set_query(const char *q) {
  g_query = q ? q : "";
  refresh_view();
}
size_t recipes_shown() { return g_view.size(); }
bool open_recipe_at(int pos) {
  if (pos < 0 || pos >= (int)g_view.size()) return false;
  open_detail(g_view[(size_t)pos]);
  return g_d.page && !lv_obj_has_flag(g_d.page, LV_OBJ_FLAG_HIDDEN);
}
void close_recipe() { back_cb(nullptr); }
int recipe_open_pours() { return recipe_open() ? g_detail_pours : 0; }
void set_save(lib::Err (*save)(lib::Recipe &)) { g_save = save; }
bool toggle_favorite() {
  const uint32_t before = g_fav_saves;
  heart_cb(nullptr);
  return g_fav_saves != before;
}
void set_remove(lib::Err (*remove)(const lib::Id &)) { g_remove = remove; }
void set_new_id(lib::Id (*new_id)()) { g_new_id = new_id; }
void set_brew(const BrewHooks *hooks) { g_brew = hooks; }
bool brew_open_current() { return g_d.src >= 0 && recipe_open() && brew_open(g_d.src); }
const char *brew_scheduled(const lib::Id &id) {
  if (!g_brew) return "not ready";
  saver_hide();  // the screen wakes for the brew (the clock or the screen off)
  if (g_bw.page) {
    BrewView v;
    g_brew->view(v);
    if (v.phase == BrewPhase::Unknown) return "locked";
    if (brew_active(v.phase) || v.phase == BrewPhase::Stopping) return "busy";
    brew_close_async(nullptr);  // a finished brew's page makes room
  }
  const int src = g_lib ? g_lib->find(id) : -1;
  if (src < 0) return "recipe_missing";
  if (!brew_open(src)) return "busy";
  if (!g_bw.refusal.empty()) {
    static std::string why;
    why = g_bw.refusal;
    brew_close_async(nullptr);
    return why.c_str();
  }
  g_bw.auto_sched = true;
  return nullptr;
}
void brew_auto_cancel() {
  if (!g_bw.page || !g_bw.auto_sched) return;
  g_bw.auto_sched = false;
  if (g_brew) g_brew->stop();
  g_bw.refusal = "no reply from the machine while loading";
  g_bw.drawn = false;
}
bool brew_shown() { return g_bw.page != nullptr; }
bool brew_press_main() { return brew_main(); }
bool brew_press_stop() { return brew_stop(); }
bool brew_view(BrewView &v) {
  if (!g_brew) return false;
  g_brew->view(v);
  return true;
}
bool editor_open(int pos) {
  if (pos < 0) return ed_open(-1);
  if (pos >= (int)g_view.size()) return false;
  return ed_open(g_view[(size_t)pos]);
}
bool editor_open_current() { return g_d.src >= 0 && recipe_open() && ed_open(g_d.src); }
bool editor_shown() { return g_ed.page != nullptr; }
void editor_tab(int tab) {
  if (!g_ed.page) return;
  g_ed.tab = tab ? 1 : 0;
  ed_build_body();
}
void editor_set_name(const char *utf8) {
  if (!g_ed.page) return;
  g_ed.name.text = utf8 ? utf8 : "";
  g_ed.name.cur = g_ed.name.text.size();
  Field *keep = g_ff;
  g_ff = &g_ed.name;
  field_refresh();
  g_ff = keep;
}
void editor_step(int field, int times) {
  if (!g_ed.page || field < 0 || field >= E_N) return;
  g_ed.repeat = 0;
  for (int k = 0; k < (times < 0 ? -times : times); ++k) ed_adjust(field, times < 0 ? -1 : 1);
}
void editor_water(bool water_only) {
  if (!g_ed.page) return;
  ed_set_water(water_only);
  ed_build_body();
}
void editor_keyboard(bool on) { ed_kb(on); }
bool editor_save() { return g_ed.page && ed_save(); }
void editor_ask_delete() { ed_delete_ask(); }
bool editor_confirm_delete() { return g_ed.page && g_ed.modal && ed_delete_now(); }
void editor_close() { ed_close(); }
const char *editor_error() { return g_ed.error.c_str(); }
void editor_stats(uint32_t &saves, uint32_t &failures, uint32_t &deletes) {
  saves = g_ed_saves, failures = g_ed_failures, deletes = g_ed_deletes;
}
void search_open() { search_enter(); }
void search_close() { search_exit(); }
void search_type(const char *utf8) {
  if (!g_searching) search_enter();
  field_insert(utf8);
}
void search_backspace() { field_backspace(); }
void search_done() {
  if (g_f.text.empty()) search_exit();
  else kb_show(false);
}
bool search_active() { return g_searching; }
bool keyboard_shown() { return g_kb && !lv_obj_has_flag(g_kb, LV_OBJ_FLAG_HIDDEN); }
void search_stats(uint32_t &keys, uint32_t &searches) { keys = g_keys, searches = g_searches; }
uint32_t search_last_us() { return g_search_us; }
bool recipe_open() { return g_d.page && !lv_obj_has_flag(g_d.page, LV_OBJ_FLAG_HIDDEN); }
void tap_stats(uint32_t &taps, uint32_t &rejected, uint32_t &opened) {
  taps = g_guard.taps(), rejected = g_guard.rejected(), opened = g_opened;
}
uint32_t recipe_binds() { return g_binds; }
void set_clock(int64_t (*us)()) { g_clock = us; }
void bind_stats(uint32_t &avg_us, uint32_t &max_us) {
  avg_us = g_binds ? g_bind_us_total / g_binds : 0;
  max_us = g_bind_us_max;
  g_bind_us_total = g_bind_us_max = 0, g_binds = 0;
}

uint32_t object_count() {
  struct C {
    static uint32_t count(lv_obj_t *o) {
      uint32_t n = 1;
      for (uint32_t i = 0; i < lv_obj_get_child_count(o); ++i) n += count(lv_obj_get_child(o, (int32_t)i));
      return n;
    }
  };
  return g_scr ? C::count(g_scr) : 0;
}

}  // namespace xbp::ui

namespace xbp::ui {
void scroll_recipes(int dy) {
  if (g_recipe_list) lv_obj_scroll_by(g_recipe_list, 0, -dy, LV_ANIM_ON);
}
}  // namespace xbp::ui

namespace xbp::ui {
void set_debug_flags(uint32_t f) { g_dbg = f; }
}  // namespace xbp::ui
