// B3: the manual Grinder, Brewer and Scale pages behind Home's three tiles, as Rev 3's approved screens
// (delivery\screens_rev3_v4 a21-a24; D27, D29, D30): value cards whose fill follows a drag from the reading side, the
// coffee type for the grind size, the pour patterns, the scale's units and tare, the readouts on top.
// B02 FreeSolo: with the manual hooks set (manual_service.cpp) the pages drive the machine with the frames proven on
// it: opening a page connects and enters the module, Play pours or grinds, the same button stops, T tares, and the
// readouts follow the machine's stream. Without the hooks nothing is sent and the readouts show "--"
// (no reading is never shown as a number, Rev 3's rule). Included by ui.cpp after the plan pages.
namespace {
constexpr int MOD_TOP = 152 - SB, MOD_BOT = H - SB - M + 8, MOD_LW = 540, MOD_RX = M + MOD_LW + 20, MOD_RW = W - M - MOD_RX;
// The band above the cards (0 .. MOD_TOP), laid out per page from these (the owner, 2026-11-26):
//  - the module's dot grid, larger (dots 10, pitch 16: 74 px, an even gap above and below; the owner, 2026-11-26), centred over the cards' column, vertically centred in
//    the band: it no longer sits small and high in the screen's middle, where the Brewer's timer met it;
//  - the readouts on one row under the back arrow (which takes the top-left 48 px), beside the drawing;
//  - the side column's notice above the side controls, anchored by its own height after wrapping (mn_text).
constexpr int DRAW_DOT = 10, DRAW_PITCH = 16, DRAW_SIZE = 4 * DRAW_PITCH + DRAW_DOT;
constexpr int DRAW_W = DRAW_SIZE + 24, DRAW_X = M + (MOD_LW - DRAW_W) / 2, DRAW_TOP = (MOD_TOP - DRAW_SIZE) / 2;
constexpr int READ_Y = 52;                     // below the back arrow (0 .. 48)
constexpr int NOTE_GAP = 10, NOTE_MIN_Y = 4;   // the notice ends NOTE_GAP above the side controls (MOD_TOP)
constexpr uint32_t SURFACE = 0x222222, GRINDER_FILL = 0x382A20, BREWER_FILL = 0x20263A, BREWER_SEL = 0x222A3D,
                   SCALE_FILL = 0x1D2624, SCALE_SEL = 0x1B2826, GR_NUMBER = 0xEBCBA6, SCALE_NUM = 0x5FB5A4;
struct VCard {
  lv_obj_t *card = nullptr, *fill = nullptr, *value = nullptr;
  double min = 0, max = 1, step = 1, v = 0;
  const char *fmt = "%.0f";
  bool temp = false;  // the ends read RT and BP (Rev 3)
  double *out = nullptr;
};
struct Manual {
  lv_obj_t *page = nullptr, *notice = nullptr, *use = nullptr, *opt[3] = {}, *unit_lbl = nullptr;
  lv_obj_t *read_l = nullptr, *read_r = nullptr, *big = nullptr, *play_icon = nullptr;
  lv_obj_t *ack = nullptr;  // Unknown: "I checked the machine" (audit P0: the lock outlives the page)
  lv_timer_t *timer = nullptr;
  VCard cards[3];
  int n = 0, kind = -1;
  int64_t said_at = 0;     // a message from a tap stays 4 s before the state line takes over
  int64_t sw_t0 = -1, sw_acc = 0;  // the scale's stopwatch (on the panel only)
  std::string shown;       // the notice's text, to avoid rewriting it
};
const ManualHooks *g_mh = nullptr;
Manual g_mn;
DotsInfo g_mn_dots;
PourCol g_mn_pat[3];
// what the owner set, kept while the panel runs (Rev 3's starting values)
double g_gr_size = 36, g_gr_rpm = 90, g_br_volume = 250, g_br_temp = 85, g_br_flow = 3.5;
int g_br_pattern = 3, g_sc_unit = 0;  // pattern in xBloom numbering: 1 centred, 2 spiral, 3 circular

const char *grind_use(int v) {  // the coffee type a grind size suits (D30)
  if (v <= 12) return L("Espresso", "إسبريسو");
  if (v <= 24) return L("Moka Pot", "موكا");
  if (v <= 32) return L("AeroPress", "إيروبرس");
  if (v <= 55) return L("Pour-over, drip", "تقطير وصانعة قهوة");
  if (v <= 70) return L("French Press", "فرنش برس");
  return L("Cold Brew", "تخمير بارد");
}
void vcard_render(VCard &c) {
  const int inner = lv_obj_get_width(c.card) - 16;
  const double r = (c.v - c.min) / (c.max - c.min);
  const int w = (int)(inner * std::max(0.04, std::min(1.0, r)));
  lv_obj_set_width(c.fill, w);
  lv_obj_set_x(c.fill, ar() ? 6 + inner - w : 6);
  char b[16];
  if (c.temp && c.v <= c.min) snprintf(b, sizeof b, "RT");
  else if (c.temp && c.v >= c.max) snprintf(b, sizeof b, "BP");
  else snprintf(b, sizeof b, c.fmt, c.v);
  lv_label_set_text(c.value, b);
  if (c.out) *c.out = c.v;
  if (g_mn.use && c.out == &g_gr_size) set_text(g_mn.use, grind_use((int)g_gr_size));
}
void vcard_event(lv_event_t *e) {  // a drag on the card sets the value; the fill grows from the reading side
  VCard &c = *(VCard *)lv_event_get_user_data(e);
  lv_point_t p;
  lv_indev_get_point(lv_indev_active(), &p);
  lv_area_t a;
  lv_obj_get_coords(c.card, &a);
  double r = (double)(p.x - a.x1 - 8) / (lv_area_get_width(&a) - 16);
  if (ar()) r = 1 - r;
  r = std::max(0.0, std::min(1.0, r));
  const double v = c.min + std::round(r * (c.max - c.min) / c.step) * c.step;
  if (v != c.v) c.v = v, vcard_render(c);
  // the grinder's size and speed go to the machine when the finger lifts (8006, as the official app)
  if (lv_event_get_code(e) == LV_EVENT_RELEASED && g_mn.kind == 0 && g_mh && g_mh->set_grinder)
    g_mh->set_grinder((int)g_gr_size, (int)g_gr_rpm);
}
VCard &vcard(lv_obj_t *p, int y, int h, const char *name, const char *unit, uint32_t accent, uint32_t fillc, double min,
             double max, double step, double *val, const char *fmt) {
  VCard &c = g_mn.cards[g_mn.n++];
  c = VCard();
  c.card = box(p, mx(M, MOD_LW), y, MOD_LW, h, BG_MOD, R);
  lv_obj_set_style_border_color(c.card, hex(accent), 0);
  lv_obj_set_style_border_width(c.card, 2, 0);
  c.fill = box(c.card, 6, 6, 10, h - 16, fillc, R - 6);
  lv_obj_t *n = label(c.card, name, F::B26, hex(TEXT));
  lv_obj_align(n, ar() ? LV_ALIGN_TOP_RIGHT : LV_ALIGN_TOP_LEFT, ar() ? -18 : 18, 6);
  lv_obj_t *u = label(c.card, unit, F::B26, hex(SUB));  // the unit on the far side, the number beside it
  lv_obj_set_style_base_dir(u, has_rtl(unit) ? LV_BASE_DIR_RTL : LV_BASE_DIR_LTR, 0);
  lv_obj_align(u, ar() ? LV_ALIGN_BOTTOM_LEFT : LV_ALIGN_BOTTOM_RIGHT, ar() ? 18 : -18, -14);
  lv_obj_update_layout(u);
  c.value = label(c.card, "", F::NumM64, hex(accent));
  lv_obj_set_style_base_dir(c.value, LV_BASE_DIR_LTR, 0);
  const int off = 18 + lv_obj_get_width(u) + 10;
  lv_obj_align(c.value, ar() ? LV_ALIGN_BOTTOM_LEFT : LV_ALIGN_BOTTOM_RIGHT, ar() ? off : -off, -2);
  c.min = min, c.max = max, c.step = step, c.v = *val, c.fmt = fmt, c.out = val;
  lv_obj_add_flag(c.card, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_remove_flag(c.card, LV_OBJ_FLAG_SCROLL_CHAIN_HOR);
  lv_obj_add_event_cb(c.card, vcard_event, LV_EVENT_PRESSING, &c);
  lv_obj_add_event_cb(c.card, vcard_event, LV_EVENT_RELEASED, &c);
  return c;
}
lv_obj_t *round_btn(lv_obj_t *p, int x, int y, int d, const char *sym, bool symbol_font, lv_event_cb_t cb) {
  lv_obj_t *b = box(p, x, y, d, d, 0x262626, LV_RADIUS_CIRCLE);
  pressable(b, cb, nullptr);
  lv_obj_t *i = lv_label_create(b);
  lv_obj_set_style_text_font(i, symbol_font ? &lv_font_montserrat_28 : font(F::B40), 0);
  lv_obj_set_style_text_color(i, hex(0xE0E0E0), 0);
  lv_label_set_text(i, sym);
  lv_obj_center(i);
  return b;
}
lv_obj_t *readout(lv_obj_t *p, int x, int w, bool far, const char *t) {
  lv_obj_t *l = label(p, t, F::B40, hex(TEXT));
  lv_obj_set_style_base_dir(l, LV_BASE_DIR_LTR, 0);
  lv_obj_set_width(l, w);
  lv_obj_set_style_text_align(l, (far != ar()) ? LV_TEXT_ALIGN_RIGHT : LV_TEXT_ALIGN_LEFT, 0);
  lv_obj_set_pos(l, mx(x, w), READ_Y);
  return l;
}
int64_t mn_ms() { return (int64_t)lv_tick_get(); }
void mn_text(const char *t) {  // the notice: its last line NOTE_GAP above the side controls, growing up as it wraps
  if (!g_mn.notice) return;
  if (g_mn.shown != t) {
    set_text(g_mn.notice, t), g_mn.shown = t;
    lv_obj_update_layout(g_mn.notice);
    const int h = lv_obj_get_height(g_mn.notice);
    lv_obj_set_y(g_mn.notice, std::max(NOTE_MIN_Y, MOD_TOP - NOTE_GAP - h));
  }
  if (*t) lv_obj_remove_flag(g_mn.notice, LV_OBJ_FLAG_HIDDEN);
  else lv_obj_add_flag(g_mn.notice, LV_OBJ_FLAG_HIDDEN);
}
const char *mn_why(const char *e) {  // the service's short reasons, for the owner
  if (!strcmp(e, "no machine")) return L("Choose the machine in Settings first.", "اختر الماكينة من الإعدادات أولًا.");
  if (!strcmp(e, "busy")) return L("The machine is busy.", "الماكينة مشغولة.");
  if (!strcmp(e, "bluetooth busy")) return L("Bluetooth is busy. Try again.", "البلوتوث مشغول. حاول مرة أخرى.");
  if (!strcmp(e, "memory busy")) return L("Bluetooth could not start. Try again.", "تعذر تشغيل البلوتوث. حاول مرة أخرى.");
  if (!strcmp(e, "ledger")) return L("Not sent: the log could not be written.", "لم يُرسل: تعذر حفظ السجل.");
  if (!strcmp(e, "not ready")) return L("Wait for the machine.", "انتظر الماكينة.");
  return L("Not sent. Try again.", "لم يُرسل. حاول مرة أخرى.");
}
void mn_say(const char *e) {
  if (!e) return;
  mn_text(mn_why(e));
  g_mn.said_at = mn_ms();
}
void mn_play_cb(lv_event_t *) {
  if (!g_mh) {
    mn_text(L("Nothing is sent: no machine link.", "لا يُرسل شيء: لا اتصال بالماكينة."));
    return;
  }
  ManualView v;
  g_mh->view(v);
  if (v.state == 4 || v.state == 7) return mn_say(g_mh->stop());  // the same button stops (or stops an unknown run)
  if (g_mn.kind == 0) mn_say(g_mh->grind());
  else if (g_mn.kind == 1) mn_say(g_mh->pour((float)g_br_volume, (float)g_br_temp, (float)g_br_flow, g_br_pattern));
}
void mn_ack_cb(lv_event_t *) {  // the owner checked the machine: the lock ends; a page left earlier connects again
  if (!g_mh || !g_mh->ack) return;
  g_mh->ack();
  ManualView v;
  g_mh->view(v);
  if (v.state == 0) mn_say(g_mh->open(g_mn.kind, (int)g_gr_size, (int)g_gr_rpm));
}
void mn_tare_cb(lv_event_t *) {
  if (!g_mh) return mn_play_cb(nullptr);
  mn_say(g_mh->tare());
}
void sw_cb(lv_event_t *) {  // the scale's stopwatch: on the panel only
  const int64_t t = mn_ms();
  if (g_mn.sw_t0 >= 0) g_mn.sw_acc += t - g_mn.sw_t0, g_mn.sw_t0 = -1;
  else g_mn.sw_t0 = t;
  if (g_mn.play_icon) lv_label_set_text(g_mn.play_icon, g_mn.sw_t0 >= 0 ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
}
// A readout is redrawn only when its text changes: the page refreshes 5 times a second, and rewriting an unchanged
// label still redraws it (B02: a slight flicker with Bluetooth running, seen by the owner).
void mn_set(lv_obj_t *l, const char *t) {
  if (l && strcmp(lv_label_get_text(l), t) != 0) lv_label_set_text(l, t);
}
void mn_clock(lv_obj_t *l, int64_t ms) {
  char b[16];
  if (ms < 0) ms = 0;
  snprintf(b, sizeof b, "%02d:%02d", (int)(ms / 60000) % 100, (int)(ms / 1000) % 60);
  mn_set(l, b);
}
void mn_tick(lv_timer_t *) {
  Manual &m = g_mn;
  if (!m.page) return;
  if (m.kind == 2 && m.read_l) mn_clock(m.read_l, m.sw_acc + (m.sw_t0 >= 0 ? mn_ms() - m.sw_t0 : 0));
  if (!g_mh) return;
  ManualView v;
  g_mh->view(v);
  char b[32];
  const char *w = "--";
  if (v.weight_ok) {
    const double g = v.weight_g;
    const double shown = m.kind == 2 && g_sc_unit == 1 ? g / 28.3495 : g;  // oz; ml reads as grams of water
    snprintf(b, sizeof b, m.kind == 2 ? "%.1f" : "%.1fg", shown);
    w = b;
  }
  if (m.kind == 2) mn_set(m.big, w);
  if (m.kind != 2) mn_set(m.read_l, w);
  if (m.kind == 1 && m.read_r) mn_clock(m.read_r, v.run_ms);
  if (m.kind != 2) mn_set(m.play_icon, v.state == 4 || v.state == 7 ? LV_SYMBOL_STOP : LV_SYMBOL_PLAY);
  if (m.ack) {
    if (v.state == 7 && g_mh->ack) lv_obj_remove_flag(m.ack, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(m.ack, LV_OBJ_FLAG_HIDDEN);
  }
  if (mn_ms() - m.said_at < 4000) return;  // a message from a tap stays a moment
  static std::string line;
  line.clear();
  switch (v.state) {
    case 1: line = L("Connecting to the machine...", "جارٍ الاتصال بالماكينة..."); break;
    case 4:
      line = m.kind == 0 ? L("Grinding. Tap to stop.", "جارٍ الطحن. اضغط للإيقاف.") : L("Pouring.", "جارٍ الصب.");
      break;
    case 5: line = L("Stopping...", "جارٍ الإيقاف..."); break;
    case 6:
      if (!strncmp(v.reason, "refused: No water", 17)) line = L("The machine refused: no water in the tank.", "رفضت الماكينة: لا يوجد ماء في الخزان.");
      else if (!strncmp(v.reason, "refused", 7)) line = L("The machine refused the command.", "رفضت الماكينة الأمر.");
      else line = L("Could not reach the machine.", "تعذر الوصول إلى الماكينة.");
      break;
    case 7: line = L("Check the machine; stop it from its buttons if needed.", "تحقق من الماكينة، وأوقفها من أزرارها عند الحاجة."); break;
    case 3:
      if (v.auto_stopped) line = L("Stopped at the time limit.", "توقف عند الحد الزمني.");
      else if (m.kind == 1 && v.done) line = L("Done.", "انتهى.");
      break;
    default:
      if (!v.chosen) line = L("Choose the machine in Settings first.", "اختر الماكينة من الإعدادات أولًا.");
      break;
  }
  mn_text(line.c_str());
}
void mn_close() {
  if (g_mn.page && g_mh) g_mh->close();  // quits the module if still entered, then lets the link go
  if (g_mn.timer) lv_timer_delete(g_mn.timer);
  if (g_mn.page) lv_obj_delete(g_mn.page);
  g_mn = Manual();
}
void mn_back_cb(lv_event_t *) {
  lv_async_call([](void *) { mn_close(); }, nullptr);
}
void pat_paint() {
  static const uint8_t order[3] = {1, 3, 2};  // Centered, Circular, Spiral (Rev 3's order)
  for (int k = 0; k < 3; ++k) {
    const bool on = order[k] == g_br_pattern;
    lv_obj_set_style_bg_color(g_mn.opt[k], hex(on ? BREWER_SEL : SURFACE), 0);
    lv_obj_set_style_text_color(lv_obj_get_child(g_mn.opt[k], 1), hex(on ? BREWER_FG : 0xBBBBBB), 0);
  }
}
void pat_cb(lv_event_t *e) {
  g_br_pattern = (int)(intptr_t)lv_event_get_user_data(e);
  pat_paint();
}
void unit_paint() {
  for (int k = 0; k < 3; ++k) {
    lv_obj_set_style_bg_color(g_mn.opt[k], hex(k == g_sc_unit ? SCALE_SEL : SURFACE), 0);
    lv_obj_set_style_text_color(lv_obj_get_child(g_mn.opt[k], 0), hex(k == g_sc_unit ? SCALE_FG : 0xDDDDDD), 0);
  }
  if (g_mn.unit_lbl) lv_label_set_text(g_mn.unit_lbl, g_sc_unit == 0 ? "g" : g_sc_unit == 1 ? "oz" : "ml");
}
void unit_cb(lv_event_t *e) {
  g_sc_unit = (int)(intptr_t)lv_event_get_user_data(e);
  unit_paint();
}
bool mn_open(int kind) {
  if (!g_scr || g_bw.page || kind < 0 || kind > 2) return false;
  mn_close();
  Manual &m = g_mn;
  m.kind = kind;
  m.page = plain(g_scr);
  lv_obj_set_pos(m.page, 0, SB);
  lv_obj_set_size(m.page, W, H - SB);
  lv_obj_add_flag(m.page, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_bg_color(m.page, hex(BG_MOD), 0);
  lv_obj_set_style_bg_opa(m.page, LV_OPA_COVER, 0);
  lv_obj_set_style_base_dir(m.page, LV_BASE_DIR_LTR, 0);  // positions mirrored by mx()
  lv_obj_t *bk = plain(m.page);
  lv_obj_set_size(bk, 60, 48);
  lv_obj_set_pos(bk, mx(M - 12, 60), 0);  // the down chevron at the reading side's start, as Rev 3
  pressable(bk, mn_back_cb, nullptr);
  lv_obj_t *ch = lv_label_create(bk);
  lv_obj_set_style_text_font(ch, &lv_font_montserrat_28, 0);
  lv_obj_set_style_text_color(ch, hex(TEXT), 0);
  lv_label_set_text(ch, LV_SYMBOL_DOWN);
  lv_obj_center(ch);
  lv_obj_t *icon = plain(m.page);  // the module's dot grid, over the cards' column (see DRAW_*)
  lv_obj_set_size(icon, DRAW_W, MOD_TOP);
  lv_obj_set_pos(icon, mx(DRAW_X, DRAW_W), 0);
  g_mn_dots = {kind == 0 ? Dots::Grinder : kind == 1 ? Dots::Brewer : Dots::Scale, TEXT, DRAW_DOT, DRAW_PITCH, DRAW_TOP};
  lv_obj_add_event_cb(icon, dots_cb, LV_EVENT_DRAW_MAIN_END, &g_mn_dots);
  m.notice = label(m.page, "", F::M20, hex(AMBER));
  lv_obj_set_width(m.notice, MOD_RW);
  lv_obj_set_pos(m.notice, mx(MOD_RX, MOD_RW), MOD_TOP - NOTE_GAP);  // placed by its height in mn_text
  lv_obj_set_style_base_dir(m.notice, ar() ? LV_BASE_DIR_RTL : LV_BASE_DIR_LTR, 0);
  lv_obj_add_flag(m.notice, LV_OBJ_FLAG_HIDDEN);
  const int TOP = MOD_TOP, BOT = MOD_BOT;
  if (kind == 0) {  // Grinder (a21, a22)
    m.read_l = readout(m.page, M, 240, false, "--");  // grams: the scale under the cup
    const int ch2 = (BOT - TOP - G) / 2;
    VCard &a = vcard(m.page, TOP, ch2, L("Grind size", "درجة الطحن"), L("Level", "مستوى"), GRINDER_FG, GRINDER_FILL, 1, 80, 1,
                     &g_gr_size, "%.0f");
    lv_obj_set_style_text_color(a.value, hex(GR_NUMBER), 0);
    m.use = label(a.card, "", F::B32, hex(GRINDER_FG));  // the coffee type this grind suits (D30)
    lv_obj_set_style_base_dir(m.use, ar() ? LV_BASE_DIR_RTL : LV_BASE_DIR_LTR, 0);
    lv_obj_align(m.use, ar() ? LV_ALIGN_BOTTOM_RIGHT : LV_ALIGN_BOTTOM_LEFT, ar() ? -18 : 18, -16);
    vcard(m.page, TOP + ch2 + G, ch2, L("Grinder Speed", "سرعة المطحنة"), "RPM", GRINDER_FG, GRINDER_FILL, 60, 120, 10,
          &g_gr_rpm, "%.0f");
    m.play_icon = lv_obj_get_child(
        round_btn(m.page, mx(MOD_RX + (MOD_RW - 180) / 2, 180), TOP + (BOT - TOP - 180) / 2, 180, LV_SYMBOL_PLAY, true, mn_play_cb), 0);
  } else if (kind == 1) {  // Brewer (a23)
    m.read_l = readout(m.page, M, 240, false, "--");
    m.read_r = readout(m.page, M + MOD_LW - 240, 240, true, "00:00");
    const int gap = 12, ch3 = (BOT - TOP - 2 * gap) / 3;
    vcard(m.page, TOP, ch3, L("Volume", "الكمية"), "ml", BREWER_FG, BREWER_FILL, 30, 500, 5, &g_br_volume, "%.0f");
    VCard &t = vcard(m.page, TOP + ch3 + gap, ch3, L("Temperature", "الحرارة"), "\xC2\xB0" "C", BREWER_FG, BREWER_FILL, 39, 96, 1,
                     &g_br_temp, "%.0f");
    t.temp = true;
    vcard(m.page, TOP + 2 * (ch3 + gap), ch3, L("Flow rate", "التدفق"), "ml/s", BREWER_FG, BREWER_FILL, 3.0, 3.5, 0.1, &g_br_flow,
          "%.1f");
    static const uint8_t order[3] = {1, 3, 2};
    const char *names[3] = {L("Centered", "مركزي"), L("Circular", "دائري"), L("Spiral", "حلزوني")};
    for (int k = 0; k < 3; ++k) {
      lv_obj_t *b = box(m.page, mx(MOD_RX, MOD_RW), TOP + k * 62, MOD_RW, 54, SURFACE, R_SM);
      pressable(b, pat_cb, (void *)(intptr_t)order[k]);
      lv_obj_t *ic = plain(b);  // child 0: the pattern icon (drawn as on the recipe screen)
      lv_obj_set_size(ic, 26, 26);
      g_mn_pat[k] = PourCol();
      g_mn_pat[k].pattern = order[k];
      lv_obj_add_event_cb(ic, pattern_cb, LV_EVENT_DRAW_MAIN_END, &g_mn_pat[k]);
      lv_obj_align(ic, ar() ? LV_ALIGN_RIGHT_MID : LV_ALIGN_LEFT_MID, ar() ? -12 : 12, 0);
      lv_obj_t *l = label(b, names[k], F::M22, hex(0xBBBBBB));  // child 1
      lv_obj_align(l, ar() ? LV_ALIGN_RIGHT_MID : LV_ALIGN_LEFT_MID, ar() ? -48 : 48, 0);
      m.opt[k] = b;
    }
    pat_paint();
    m.play_icon = lv_obj_get_child(round_btn(m.page, mx(MOD_RX + (MOD_RW - 112) / 2, 112), BOT - 112, 112, LV_SYMBOL_PLAY, true, mn_play_cb), 0);
  } else {  // Scale (a24)
    m.read_l = readout(m.page, M, 240, false, "00:00");  // the stopwatch
    m.play_icon = lv_obj_get_child(round_btn(m.page, mx(M + MOD_LW - 60, 60), 44, 60, LV_SYMBOL_PLAY, true, sw_cb), 0);
    lv_obj_t *card = box(m.page, mx(M, MOD_LW), TOP, MOD_LW, BOT - TOP, BG_MOD, R);
    lv_obj_set_style_border_color(card, hex(SCALE_FG), 0);
    lv_obj_set_style_border_width(card, 2, 0);
    lv_obj_t *inner = box(card, 6, 6, MOD_LW - 16, BOT - TOP - 16, SCALE_FILL, R - 6);
    lv_obj_t *mid = plain(inner);
    lv_obj_set_size(mid, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(mid, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(mid, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    lv_obj_set_style_pad_column(mid, 8, 0);
    lv_obj_set_style_base_dir(mid, LV_BASE_DIR_LTR, 0);
    lv_obj_center(mid);
    m.big = label(mid, "--", F::NumM64, hex(SCALE_NUM));  // "--" until the machine reports a weight
    m.unit_lbl = label(mid, "g", F::B40, hex(SCALE_NUM));
    const char *u[3] = {"g", "oz", "ml"};
    for (int k = 0; k < 3; ++k) {
      lv_obj_t *b = box(m.page, mx(MOD_RX, MOD_RW), TOP + k * 72, MOD_RW, 60, SURFACE, R_SM);
      pressable(b, unit_cb, (void *)(intptr_t)k);
      lv_obj_center(label(b, u[k], F::B32, hex(0xDDDDDD)));
      m.opt[k] = b;
    }
    unit_paint();
    round_btn(m.page, mx(MOD_RX + (MOD_RW - 96) / 2, 96), BOT - 96, 96, "T", false, mn_tare_cb);
  }
  // Unknown: over the cards (nothing can be set while the machine may run), hidden until then
  m.ack = box(m.page, mx(M, MOD_LW), BOT - 72, MOD_LW, 72, 0x3A2E14, R);
  lv_obj_set_style_border_color(m.ack, hex(AMBER), 0);
  lv_obj_set_style_border_width(m.ack, 2, 0);
  pressable(m.ack, mn_ack_cb, nullptr);
  lv_obj_center(label(m.ack, L("I checked the machine", "تحققت من الماكينة"), F::B32, hex(AMBER)));
  lv_obj_add_flag(m.ack, LV_OBJ_FLAG_HIDDEN);
  lv_obj_update_layout(m.page);
  if (m.n > 0) {  // the button takes the last card's place exactly (no half-covered card under it)
    lv_obj_t *last = m.cards[m.n - 1].card;
    lv_obj_set_y(m.ack, lv_obj_get_y(last));
    lv_obj_set_height(m.ack, lv_obj_get_height(last));
  }
  for (int k = 0; k < m.n; ++k) vcard_render(m.cards[k]);
  lv_obj_move_foreground(m.page);
  if (g_mh) {
    mn_say(g_mh->open(kind, (int)g_gr_size, (int)g_gr_rpm));  // connects and enters the module (the brewer: connects)
    m.timer = lv_timer_create(mn_tick, 200, nullptr);
  }
  return true;
}
void manual_tile_cb(lv_event_t *e) {
  lv_async_call([](void *p) { mn_open((int)(intptr_t)p); }, lv_event_get_user_data(e));
}
}  // namespace

bool manual_open(int kind) { return mn_open(kind); }
bool manual_shown() { return g_mn.page != nullptr; }
void manual_close() { mn_close(); }
bool manual_play() {
  if (!g_mn.page || g_mn.kind == 2) return false;
  mn_play_cb(nullptr);
  return g_mh != nullptr;
}
bool manual_tare() {
  if (!g_mn.page || g_mn.kind != 2) return false;
  mn_tare_cb(nullptr);
  return g_mh != nullptr;
}
void set_manual(const ManualHooks *hooks) { g_mh = hooks; }
