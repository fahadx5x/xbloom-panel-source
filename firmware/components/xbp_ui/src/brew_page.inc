// ---- brew page. The controls are B1's (N4): the page loads the recipe; brewing starts only on an explicit tap; Stop
// in every active phase; an unknown result never re-sends anything and asks the user to check the machine.
// The look is Rev 3's approved one, restored in B3 (D19, D23; reference: delivery\screens_rev3_v4\a15-a20):
//   - a drawn scene (no images): grinder, shower head moving by the pour's pattern, dripper with the coffee bed,
//     coffee falling, the server filling, steam over a finished cup;
//   - beside it the recipe's name, the stage in large words, the pour, a bar per stage, and water, temperature,
//     coffee and time;
//   - before the start (armed), Rev 3's "Ready to brew?" check: cup, dripper and filter, beans with the coffee
//     weight, water with its amount (D19);
//   - "result unknown" is a separate, exceptional page: red words, no scene motion, no numbers.
// Numbers are never made up (D23): the stage and the pour come from the machine's notifications, the time from the
// panel's own clock since the machine reported brewing; water, temperature and coffee are the recipe's. The motion
// inside a pour (bar, server level) is drawn from the recipe's pace, never shown as a number.
constexpr int SC_W = 300, SC_H = 400, SC_CX = 150, CONE_T = 78, CONE_B = 178, SRV_T = 226, SRV_B = 388, N_BED = 16,
              N_DROP = 5, N_GRAIN = 8, BREW_RW = 436, MAX_SEG = lib::kMaxPours + 1;
constexpr uint32_t COFFEE = 0x7A4E2D, COFFEE_DK = 0x46291A, WATERC = 0x8CB4E8, METAL = 0xC8C8CC, SERVER_BG = 0x1A1A1C;
struct Brew {
  lv_obj_t *page = nullptr, *head = nullptr, *hopper = nullptr, *cone = nullptr, *level = nullptr, *bed[N_BED] = {},
           *fx = nullptr, *steam[3] = {};
  // the falling grounds, the water and the coffee drops: drawn by fx_cb in one area (one redraw a frame)
  bool fx_grind = false, fx_pour = false, fx_drip = false, fx_pause = false;
  int fx_head = 0, fx_lvl = 0;
  lv_obj_t *col = nullptr, *title = nullptr, *line = nullptr, *seg = nullptr, *seg_fill[MAX_SEG] = {}, *stats = nullptr,
           *val[4] = {}, *check = nullptr, *btns = nullptr, *main = nullptr, *main_lbl = nullptr, *stop = nullptr,
           *stop_lbl = nullptr;
  int n_seg = 0;
  lv_timer_t *timer = nullptr;
  uint32_t frame = 0, grind_frames = 0;
  float bed_fill = 0;
  lib::Recipe r;
  BrewPhase shown = BrewPhase::Idle;
  bool drawn = false;
  std::string refusal, title_text, line_text, vals[4];
  int last_pour = -1;
  int64_t pour_t0 = 0;  // brewing_ms when the current pour was first reported (for the drawing only)
  bool auto_start = false;  // B5: a remote start, whose sender stated the setup is ready (D45)
  bool auto_sched = false;  // ADR-030: a scheduled automatic brew waiting for Armed (Start at most once)
  lv_point_precise_t cone_pts[4], handle_pts[4];
};
Brew g_bw;

const char *brew_tr(const char *en) {  // the controller's reasons, in Arabic
  static const struct {
    const char *en, *ar;
  } k[] = {
      {"Machine busy", "الإكسبلوم مشغول (ربما يتصل به التطبيق)"},
      {"No water", "لا يوجد ماء"},
      {"Out of water", "نفد الماء"},
      {"No beans", "لا يوجد بن"},
      {"Go to the machine's home screen and retry", "ارجع إلى شاشة الإكسبلوم الرئيسية ثم أعد المحاولة"},
      {"Machine not ready", "الإكسبلوم غير جاهز"},
      {"Recipe rejected by the machine", "رفض الإكسبلوم الوصفة"},
      {"machine not found", "لم يُعثر على الإكسبلوم"},
      {"no reply from the machine while loading", "لا رد من الإكسبلوم أثناء التحميل"},
      {"link lost before the start (nothing started)", "انقطع الاتصال قبل البدء (لم يبدأ شيء)"},
      {"link lost after the start", "انقطع الاتصال بعد البدء"},
      {"the machine did not report brewing", "لم يبلّغ الإكسبلوم ببدء التحضير"},
      {"no reply to the start", "لا رد على أمر البدء"},
      {"no word from the machine while brewing", "انقطعت أخبار الإكسبلوم أثناء التحضير"},
      {"stop not confirmed", "لم يتأكد الإيقاف"},
      {"could not reach the machine to stop it", "تعذر الوصول إلى الإكسبلوم لإيقافه"},
      {"busy", "يوجد تحضير جارٍ"},
      {"invalid recipe", "قيم الوصفة غير صحيحة"},
      {"locked until B02", "مقفل حتى جلسة اختبار الإكسبلوم"},
      {"ledger not written", "تعذر تسجيل الأمر، فلم يُرسل"},
      {"link failed", "تعذر فتح الاتصال"},
      {"no machine chosen", "لم تُختر ماكينة: الإعدادات > جهاز إكسبلوم"},
      // ADR-031: water-only recipes on the Brewer
      {"each water pour needs 30 ml or more", "كل صبة في وصفة الماء تحتاج 30 مل على الأقل"},
      {"not a water-only recipe", "ليست وصفة ماء فقط"},
      {"no reply to 8007", "لم يرد الإكسبلوم على فتح وضع الصب"},
      {"no reply to 4506", "لم يرد الإكسبلوم على أمر الصب"},
      {"no reply to 4507", "لم يرد الإكسبلوم على الإيقاف"},
      {"link lost", "انقطع الاتصال"},
      {"no connection", "تعذر الاتصال بالإكسبلوم"},
      {"the machine went silent", "توقف الإكسبلوم عن الرد"},
      {"brewing reported", "أبلغ الإكسبلوم عن تحضير لم يُطلب"},
      {"grinding reported", "أبلغ الإكسبلوم عن طحن لم يُطلب"},
      {"stop not sent", "لم يُرسل الإيقاف: أوقف الإكسبلوم من أزراره"},
      {"auto_refused", "لم يبدأ التحضير التلقائي: تغيّرت شروط الأمان قبل البدء"},
      {"an update is installing", "يجري تثبيت تحديث، وستُعاد تشغيل الشاشة"},
      {"Bluetooth could not start: memory busy. Try again.", "تعذر تشغيل البلوتوث: الذاكرة مشغولة الآن. أعد المحاولة."},
  };
  if (!en || !*en) return "";
  // a lock restored at the start (machine_ctl: "before the restart: <saved reason>"): said plainly, in both languages
  if (!strncmp(en, "before the restart: ", 20))
    return L("The panel restarted during a brew", "أُعيد تشغيل الشاشة أثناء التحضير");
  if (!ar()) return en;
  for (const auto &x : k)
    if (!strcmp(x.en, en)) return x.ar;
  if (!strncmp(en, "start refused: ", 15)) return brew_tr(en + 15);
  int n = 0, used = 0;
  if (sscanf(en, "pour %d: %n", &n, &used) == 1 && used > 0) {  // ADR-031: "pour 2: ..." of a water-only run
    static char b[160];
    snprintf(b, sizeof b, "الصبة %d: %s", n, brew_tr(en + used));
    return b;
  }
  return en;
}
bool brew_active(BrewPhase p) {
  return p == BrewPhase::Connecting || p == BrewPhase::Loading || p == BrewPhase::Armed || p == BrewPhase::Starting ||
         p == BrewPhase::Brewing || p == BrewPhase::Unknown;
}
bool brew_water_only(const lib::Recipe &r) { return r.kind == lib::Kind::WaterOnly; }
// The reminder before a brew, by hand or at a schedule's time (the owner's wording, 2026-11-27).
const char *brew_prep_text(bool water_only) {
  return water_only ? L("Make sure the cup is in place and the tank has water before brewing.",
                        "تأكد من وجود الكوب والماء في الخزان قبل بدء التحضير.")
                    : L("Make sure the cup, coffee and filter are in place before brewing.",
                        "تأكد من وجود الكوب والبن والفلتر قبل بدء التحضير.");
}

// ---- the scene
lv_obj_t *scene_dot(lv_obj_t *p, int d, uint32_t c) {
  lv_obj_t *o = box(p, 0, 0, d, d, c, LV_RADIUS_CIRCLE);
  lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
  return o;
}
// Only real changes: LVGL invalidates an object on every hidden-flag or style call, even an unchanged one, and past
// 32 areas in a frame it redraws the whole screen (seen on the panel: 384 kpx a frame, 8 fps, 2026-11-20).
void vis(lv_obj_t *o, bool on) {
  if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN) != on) return;
  on ? lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN) : lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
}
void tint_if(lv_obj_t *o, lv_color_t c) {
  if (lv_color_eq(lv_obj_get_style_bg_color(o, LV_PART_MAIN), c)) return;
  lv_obj_set_style_bg_color(o, c, 0);
}
int cone_half(int y) { return 80 - (y - CONE_T) * 56 / (CONE_B - CONE_T); }
void hopper_cb(lv_event_t *e) {  // the grinder's dot grid (as the Grinder tile's), drawn, no objects
  lv_obj_t *o = (lv_obj_t *)lv_event_get_current_target(e);
  lv_area_t a;
  lv_obj_get_coords(o, &a);
  lv_draw_rect_dsc_t d;
  lv_draw_rect_dsc_init(&d);
  d.bg_color = hex(GRINDER_BG);
  d.radius = LV_RADIUS_CIRCLE;
  const int cx = (a.x1 + a.x2) / 2, cy = (a.y1 + a.y2) / 2;
  for (int r = -1; r <= 1; ++r)
    for (int c = -2; c <= 2; ++c) {
      if ((r + c) & 1) continue;
      lv_area_t p = {cx + c * 9 - 2, cy + r * 9 - 2, cx + c * 9 + 2, cy + r * 9 + 2};
      lv_draw_rect(lv_event_get_layer(e), &d, &p);
    }
}
// How far the run is, for the drawing only: pours before the reported one are done; the reported one moves at the
// recipe's pace (volume / flow) and waits at 95% for the machine's next word.
float pour_progress(const Brew &b, const BrewView &v) {
  if (v.pour < 0 || b.r.pours.empty()) return 0;
  const lib::Pour &p = b.r.pours[(size_t)std::min<int>(v.pour, (int)b.r.pours.size() - 1)];
  const float need_ms = p.flow_d ? (float)p.volume_dml / p.flow_d * 1000.f : 20000.f;
  const float t = v.brewing_ms >= 0 ? (float)(v.brewing_ms - b.pour_t0) : 0;
  return std::max(0.f, std::min(0.95f, t / std::max(1000.f, need_ms)));
}
float water_fraction(const Brew &b, const BrewView &v) {
  if (v.phase == BrewPhase::Done) return 1;
  const uint32_t total = b.r.water_dml();
  if (!total || v.pour < 0) return 0;
  uint32_t before = 0;
  for (int k = 0; k < v.pour && k < (int)b.r.pours.size(); ++k) before += b.r.pours[(size_t)k].volume_dml;
  const uint32_t cur = v.pour < (int)b.r.pours.size() ? b.r.pours[(size_t)v.pour].volume_dml : 0;
  return std::min(1.f, (before + cur * pour_progress(b, v)) / (float)total);
}
constexpr int FX_X = SC_CX - 64, FX_Y = 36, FX_W = 128;
void fx_dot(lv_layer_t *layer, int x, int y, int d, uint32_t c) {
  lv_draw_rect_dsc_t r;
  lv_draw_rect_dsc_init(&r);
  r.bg_color = hex(c);
  r.radius = LV_RADIUS_CIRCLE;
  lv_area_t a = {x, y, x + d - 1, y + d - 1};
  lv_draw_rect(layer, &r, &a);
}
void fx_cb(lv_event_t *e) {  // positions as Rev 3's dots, in the scene's coordinates
  const Brew &b = g_bw;
  lv_obj_t *o = (lv_obj_t *)lv_event_get_current_target(e);
  lv_layer_t *layer = lv_event_get_layer(e);
  lv_area_t a;
  lv_obj_get_coords(o, &a);
  const int ox = a.x1 - FX_X, oy = a.y1 - FX_Y;  // the scene's origin on the screen
  const uint32_t f = b.frame;
  if (b.fx_grind)
    for (int k = 0; k < N_GRAIN; ++k) fx_dot(layer, ox + SC_CX - 16 + (k * 11) % 30, oy + 44 + (int)((f * 7 + k * 17) % 90), 6, COFFEE);
  if (b.fx_pour)
    for (int k = 0; k < N_DROP; ++k)
      fx_dot(layer, ox + SC_CX - 3 + b.fx_head + (k - 2) * 5, oy + 40 + (int)((f * 8 + k * 16) % 70), 6, WATERC);
  if (b.fx_drip) {
    const int span = std::max(8, SRV_B - b.fx_lvl - CONE_B - 12);
    for (int k = 0; k < N_DROP; ++k)
      // the drip runs in full from the first pour to the end, also while the water rests between pours (the owner:
      // the coffee keeps draining from the dripper after each pour)
      fx_dot(layer, ox + SC_CX - 4, oy + CONE_B + 4 + (int)((f * 7 + k * 23) % span), 8,
             brew_water_only(b.r) ? WATERC : COFFEE);  // ADR-031: water only drips water
  }
}
void scene_tick(const BrewView &v) {
  Brew &b = g_bw;
  const uint32_t f = ++b.frame;
  const bool brewing = v.phase == BrewPhase::Brewing;
  const bool grinding = brewing && v.stage == 1, pausing = brewing && v.stage == 3;
  const bool pouring = brewing && (v.stage == 2 || v.stage == 4 || (v.stage == 0 && v.pour >= 0));
  const bool done = v.phase == BrewPhase::Done;
  const bool water_only = brew_water_only(b.r);
  vis(b.hopper, grinding);
  vis(b.head, pouring || pausing);
  int head_x = 0;
  if (pouring) {  // the shower head follows the pour's pattern: centred still, spiral widening, circular wide
    const int pat = b.r.pours.empty() ? 2 : b.r.pours[(size_t)std::max(0, std::min<int>(v.pour, (int)b.r.pours.size() - 1))].pattern;
    const int a = (int)((f * 9) % 360);
    const int amp = pat == 1 ? 0 : pat == 3 ? 40 : 10 + (int)((f / 2) % 34);
    head_x = lv_trigo_sin(a) * amp / 32767;
  }
  lv_obj_set_x(b.head, SC_CX - 34 + head_x);
  // the coffee bed: it builds while grinding, water sits on it while pouring
  if (grinding) ++b.grind_frames;
  const int bed_rows = water_only ? 0 : (pouring || pausing || done) ? 8 : grinding ? (int)std::min<uint32_t>(8, b.grind_frames / 12) : 0;
  const float wet = pouring ? 1.f : pausing ? 0.5f : 0.f;
  b.bed_fill += (wet - b.bed_fill) * 0.08f;
  const int water_rows = (int)(b.bed_fill * (N_BED - 2 - bed_rows));
  for (int k = 0; k < N_BED; ++k) {
    const bool on = k < bed_rows + water_rows;
    vis(b.bed[k], on);
    if (on)
      tint_if(b.bed[k], k < bed_rows ? hex(pouring || pausing || done ? COFFEE_DK : COFFEE)
                                     : water_only ? hex(WATERC)  // ADR-031: clear water, no coffee bed
                                                  : lv_color_mix(hex(WATERC), hex(COFFEE), (uint8_t)(120 - k * 3)));
  }
  // coffee drips into the server, which fills with the run
  const bool dripping = pouring || pausing;
  const int lvl = (int)((SRV_B - SRV_T - 16) * water_fraction(b, v) * 0.85f);
  const bool moving = grinding || pouring || dripping;
  if (moving || b.fx_grind || b.fx_pour || b.fx_drip) {  // redraw the falling things (and once more when they stop)
    b.fx_grind = grinding, b.fx_pour = pouring, b.fx_drip = dripping, b.fx_pause = pausing;
    b.fx_head = head_x, b.fx_lvl = lvl;
    lv_obj_invalidate(b.fx);
  }
  if (lv_obj_get_height(b.level) != std::max(1, lvl)) {
    lv_obj_set_height(b.level, std::max(1, lvl));
    lv_obj_set_y(b.level, SRV_B - SRV_T - 8 - std::max(1, lvl) - 2);
  }
  tint_if(b.level, hex(water_only ? WATERC : COFFEE_DK));
  for (int k = 0; k < 3; ++k) {  // steam over a finished cup (its colour fades; no opacity layers)
    vis(b.steam[k], done);
    if (!done) continue;
    const int t = (int)((f * 3 + k * 40) % 120);
    lv_obj_set_pos(b.steam[k], SC_CX - 26 + k * 24 + lv_trigo_sin((t * 6) % 360) * 6 / 32767, SRV_T - 4 - t / 2);
    tint_if(b.steam[k], lv_color_mix(hex(0xD8D8DC), hex(BG_MOD), (uint8_t)(200 - t)));
  }
  vis(b.cone, !done);
}
void scene_build(lv_obj_t *parent, int x, int y, uint32_t tint) {
  Brew &b = g_bw;
  lv_obj_t *root = plain(parent);
  lv_obj_set_pos(root, x, y);
  lv_obj_set_size(root, SC_W, SC_H);
  lv_obj_set_style_base_dir(root, LV_BASE_DIR_LTR, 0);
  // the server, with its handle
  lv_obj_t *srv = box(root, SC_CX - 76, SRV_T, 152, SRV_B - SRV_T, SERVER_BG, 22);
  lv_obj_set_style_border_color(srv, hex(METAL), 0);
  lv_obj_set_style_border_width(srv, 5, 0);
  b.level = box(srv, 3, 0, 136, 1, COFFEE_DK, 14);
  b.handle_pts[0] = {(lv_value_precise_t)(SC_CX + 76), (lv_value_precise_t)(SRV_T + 34)};
  b.handle_pts[1] = {(lv_value_precise_t)(SC_CX + 110), (lv_value_precise_t)(SRV_T + 44)};
  b.handle_pts[2] = {(lv_value_precise_t)(SC_CX + 110), (lv_value_precise_t)(SRV_T + 100)};
  b.handle_pts[3] = {(lv_value_precise_t)(SC_CX + 76), (lv_value_precise_t)(SRV_T + 112)};
  lv_obj_t *hl = lv_line_create(root);
  lv_line_set_points(hl, b.handle_pts, 4);
  lv_obj_set_style_line_width(hl, 6, 0);
  lv_obj_set_style_line_color(hl, hex(METAL), 0);
  lv_obj_set_style_line_rounded(hl, true, 0);
  // the dripper, with the bed inside
  b.cone = plain(root);
  lv_obj_set_size(b.cone, SC_W, CONE_B + 40);
  const int rows_h = (CONE_B - CONE_T - 6) / N_BED;
  for (int k = 0; k < N_BED; ++k) {
    const int ry = CONE_B - 4 - (k + 1) * rows_h, hw = cone_half(ry) - 7;
    b.bed[k] = box(b.cone, SC_CX - hw, ry, 2 * hw, rows_h, COFFEE, 0);
    lv_obj_add_flag(b.bed[k], LV_OBJ_FLAG_HIDDEN);
  }
  b.cone_pts[0] = {(lv_value_precise_t)(SC_CX - 86), (lv_value_precise_t)CONE_T};
  b.cone_pts[1] = {(lv_value_precise_t)(SC_CX - 24), (lv_value_precise_t)CONE_B};
  b.cone_pts[2] = {(lv_value_precise_t)(SC_CX + 24), (lv_value_precise_t)CONE_B};
  b.cone_pts[3] = {(lv_value_precise_t)(SC_CX + 86), (lv_value_precise_t)CONE_T};
  lv_obj_t *cl = lv_line_create(b.cone);
  lv_line_set_points(cl, b.cone_pts, 4);
  lv_obj_set_style_line_width(cl, 7, 0);
  lv_obj_set_style_line_color(cl, hex(tint), 0);
  lv_obj_set_style_line_rounded(cl, true, 0);
  box(b.cone, SC_CX - 96, CONE_T - 4, 192, 8, tint, 4);
  box(b.cone, SC_CX - 44, CONE_B + 16, 88, 8, METAL, 4);  // the stand between dripper and server
  box(b.cone, SC_CX - 12, CONE_B, 24, 18, tint, 4);
  // grinder and shower head
  b.hopper = box(root, SC_CX - 46, 0, 92, 40, GRINDER_FG, 10);
  lv_obj_add_event_cb(b.hopper, hopper_cb, LV_EVENT_DRAW_MAIN_END, nullptr);
  lv_obj_add_flag(b.hopper, LV_OBJ_FLAG_HIDDEN);
  b.head = box(root, SC_CX - 34, 14, 68, 20, METAL, 8);
  lv_obj_add_flag(b.head, LV_OBJ_FLAG_HIDDEN);
  b.fx = plain(root);  // the centre column, where things fall
  lv_obj_set_pos(b.fx, FX_X, FX_Y);
  lv_obj_set_size(b.fx, FX_W, SRV_B - FX_Y);
  lv_obj_add_event_cb(b.fx, fx_cb, LV_EVENT_DRAW_MAIN_END, nullptr);
  for (int k = 0; k < 3; ++k) b.steam[k] = scene_dot(root, 12, 0xD8D8DC);
}

// ---- the words, the bar and the numbers
std::string pour_name(const Brew &b, int k) {
  if (k >= 0 && k < (int)b.r.pours.size() && !b.r.pours[(size_t)k].name.empty()) return b.r.pours[(size_t)k].name;
  if (k == 0 && b.r.pours.size() > 1 && !brew_water_only(b.r)) return L("Bloom", "التفتّح");
  char t[48];
  snprintf(t, sizeof t, L("Pour %d of %d", "الصبة %d من %d"), k + 1, (int)b.r.pours.size());
  return t;
}
void segments_build(lv_obj_t *parent, uint32_t tint) {
  Brew &b = g_bw;
  b.seg = plain(parent);
  lv_obj_set_size(b.seg, BREW_RW, 14);
  lv_obj_set_flex_flow(b.seg, LV_FLEX_FLOW_ROW);
  lv_obj_set_style_pad_column(b.seg, 4, 0);
  lv_obj_set_style_base_dir(b.seg, ar() ? LV_BASE_DIR_RTL : LV_BASE_DIR_LTR, 0);
  const bool grind = b.r.has(lib::kGrinderOn) && !brew_water_only(b.r);
  const int stages = (int)b.r.pours.size() + (grind ? 1 : 0);
  double total = grind ? 400 : 0;
  for (const lib::Pour &p : b.r.pours) total += std::max<double>(200, p.volume_dml);
  const int room = BREW_RW - 4 * std::max(0, stages - 1);
  b.n_seg = 0;
  auto add = [&](double part) {
    if (b.n_seg >= MAX_SEG) return;
    lv_obj_t *c = box(b.seg, 0, 0, std::max(8, (int)(room * part / total)), 14, SEG_BG, 5);
    lv_obj_set_style_base_dir(c, LV_BASE_DIR_LTR, 0);  // the fill is placed from the left by segments_refresh()
    b.seg_fill[b.n_seg++] = box(c, 0, 0, 0, 14, tint, 5);
  };
  if (grind) add(400);
  for (const lib::Pour &p : b.r.pours) add(std::max<double>(200, p.volume_dml));
}
void segments_refresh(const BrewView &v) {
  Brew &b = g_bw;
  const bool grind = b.r.has(lib::kGrinderOn) && !brew_water_only(b.r);
  const bool done = v.phase == BrewPhase::Done;
  const bool past_grind = done || v.pour >= 0 || v.stage == 2;
  auto set = [&](int k, float frac) {
    if (k >= b.n_seg) return;
    lv_obj_t *c = lv_obj_get_parent(b.seg_fill[k]);
    const int cw = lv_obj_get_width(c), w = (int)(cw * std::max(0.f, std::min(1.f, frac)));
    if (lv_obj_get_width(b.seg_fill[k]) == w) return;
    lv_obj_set_width(b.seg_fill[k], w);
    lv_obj_set_x(b.seg_fill[k], ar() ? cw - w : 0);
  };
  if (grind) set(0, past_grind ? 1.f : v.phase == BrewPhase::Brewing && v.stage == 1 ? std::min(1.f, b.grind_frames / 96.f) : 0.f);
  for (int k = 0; k < (int)b.r.pours.size(); ++k)
    set((grind ? 1 : 0) + k, done || k < v.pour ? 1.f : k == v.pour ? pour_progress(b, v) : 0.f);
}
void set_if(lv_obj_t *l, std::string &shown, const std::string &t) {
  if (shown == t) return;
  shown = t;
  set_text(l, t.c_str());
}
void check_item(lv_obj_t *parent, const char *title, const char *value) {  // dot, title, a dash and the value
  lv_obj_t *r = plain(parent);
  lv_obj_set_size(r, BREW_RW, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(r, 10, 0);
  lv_obj_set_style_base_dir(r, ar() ? LV_BASE_DIR_RTL : LV_BASE_DIR_LTR, 0);
  box(r, 0, 0, 8, 8, ACCENT, 4);
  label(r, title, F::M22, hex(TEXT));
  if (value) {
    lv_obj_t *d = label(r, "-", F::M22, hex(DIM));
    lv_obj_set_style_base_dir(d, LV_BASE_DIR_LTR, 0);
    label(r, value, F::M22, hex(TEXT));
  }
}
std::string ml(uint32_t dml) {
  char b[24];
  snprintf(b, sizeof b, ar() ? "%u مل" : "%u ml", (unsigned)((dml + 5) / 10));
  return b;
}
std::string grams(uint16_t dg) {
  char b[24];
  if (dg % 10) snprintf(b, sizeof b, ar() ? "%u.%u جم" : "%u.%u g", dg / 10u, dg % 10u);
  else snprintf(b, sizeof b, ar() ? "%u جم" : "%u g", dg / 10u);
  return b;
}
// The bottom buttons: the secondary one at the reading side's start, the main one at its end (Rev 3's order).
void brew_buttons(const char *main_t, uint32_t main_bg, uint32_t main_fg, const char *stop_t, uint32_t stop_bg) {
  Brew &b = g_bw;
  vis(b.main, main_t != nullptr);
  vis(b.stop, stop_t != nullptr);
  const int both = main_t && stop_t, sw = both ? 150 : BREW_RW, mw = both ? BREW_RW - 150 - 12 : BREW_RW;
  if (stop_t) {
    set_text(b.stop_lbl, stop_t);
    lv_obj_set_style_bg_color(b.stop, hex(stop_bg), 0);
    lv_obj_set_width(b.stop, sw);
    lv_obj_set_x(b.stop, ar() ? BREW_RW - sw : 0);
  }
  if (main_t) {
    set_text(b.main_lbl, main_t);
    // a long label ("I checked the machine" beside Stop) takes the smaller bold size instead of being cut
    lv_obj_set_style_text_font(b.main_lbl, font(F::B32), 0);
    lv_point_t sz;
    lv_text_get_size(&sz, lv_label_get_text(b.main_lbl), font(F::B32), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    if (sz.x > mw - 24) lv_obj_set_style_text_font(b.main_lbl, font(F::B26), 0);
    lv_obj_set_style_bg_color(b.main, hex(main_bg), 0);
    lv_obj_set_style_text_color(b.main_lbl, hex(main_fg), 0);
    lv_obj_set_width(b.main, mw);
    lv_obj_set_x(b.main, ar() ? 0 : BREW_RW - mw);
  }
}
void brew_refresh() {
  Brew &b = g_bw;
  if (!b.page || !g_brew) return;
  BrewView v;
  g_brew->view(v);
  if (b.auto_start && v.phase == BrewPhase::Armed) {  // loaded: a remote start goes on by itself
    b.auto_start = false;
    const char *w = g_brew->start();
    b.refusal = w ? w : "";
    b.drawn = false;
  } else if (b.auto_start && !brew_active(v.phase)) {
    b.auto_start = false;
  }
  if (b.auto_sched && v.phase == BrewPhase::Armed) {  // ADR-030: loaded and confirmed by the machine
    b.auto_sched = false;
    const bool go = g_ph && g_ph->auto_before_start && g_ph->auto_before_start();  // saved before Start
    if (go) {
      const char *w = g_brew->start();
      b.refusal = w ? w : "";
      if (g_ph->auto_result) g_ph->auto_result(w ? AW_START_REFUSED : AW_STARTED);
    } else {
      g_brew->stop();  // Armed: quits the loaded recipe; nothing started
      b.refusal = "auto_refused";
    }
    b.drawn = false;
  } else if (b.auto_sched && !brew_active(v.phase)) {  // failed or let go before the machine confirmed the recipe
    b.auto_sched = false;
    if (g_ph && g_ph->auto_result) g_ph->auto_result(AW_NOT_LOADED);
  }
  if (v.pour != b.last_pour) {  // a new pour reported: its drawing starts now
    b.last_pour = v.pour;
    b.pour_t0 = std::max<int64_t>(0, v.brewing_ms);
  }
  scene_tick(v);
  if (b.frame % 3 != 1 && b.drawn) return;  // words and numbers about 6 times a second
  const uint32_t tint = b.r.color ? b.r.color : ACCENT;
  const std::string why = b.refusal.empty() ? brew_tr(v.reason) : brew_tr(b.refusal.c_str());
  const bool armed = v.phase == BrewPhase::Armed, unknown = v.phase == BrewPhase::Unknown;
  const bool failed = v.phase == BrewPhase::Failed || v.phase == BrewPhase::Idle;
  std::string title, line;
  switch (v.phase) {
    case BrewPhase::Connecting: title = L("Connecting to the machine...", "جارٍ الاتصال بالإكسبلوم..."); break;
    case BrewPhase::Loading: title = L("Loading the recipe...", "جارٍ تحميل الوصفة..."); break;
    case BrewPhase::Armed: title = L("Ready to brew?", "جاهز للتحضير؟"); break;
    case BrewPhase::Starting: title = L("Sent. Waiting for the machine.", "أُرسل الأمر. بانتظار الإكسبلوم."); break;
    case BrewPhase::Brewing:
      if (v.stage == 1) title = L("Grinding", "جارٍ الطحن");
      else if (v.stage == 3) title = L("Waiting", "انتظار");
      else if (v.pour >= 0) title = pour_name(b, v.pour);
      else title = L("Brewing", "جارٍ التحضير");
      break;
    case BrewPhase::Stopping: title = L("Stopping...", "جارٍ الإيقاف..."); break;
    case BrewPhase::Done: title = L("Enjoy your cup!", "بالعافية، استمتع بكوبك!"); break;
    case BrewPhase::Stopped: title = L("Stopped", "تم الإيقاف"); break;
    case BrewPhase::Unknown: title = L("The machine's state is unknown. Check it in person.", "حالة الإكسبلوم غير معروفة. تفقده بنفسك."); break;
    default: title = L("Not started", "لم يبدأ التحضير"); break;
  }
  char t[96];
  if (unknown || failed) line = why;
  else if (v.phase == BrewPhase::Brewing && v.stage == 1) {
    snprintf(t, sizeof t, L("Grind size %u", "درجة الطحن %u"), (unsigned)b.r.grind);
    line = t;
  } else if (v.phase == BrewPhase::Brewing && v.stage == 3 && v.pour >= 0 && v.pour + 1 < (int)b.r.pours.size()) {
    snprintf(t, sizeof t, L("Next: pour %d of %d", "التالية: الصبة %d من %d"), v.pour + 2, (int)b.r.pours.size());
    line = t;
  } else if (v.phase == BrewPhase::Brewing && v.pour >= 0 && v.pour < (int)b.r.pours.size()) {
    const lib::Pour &p = b.r.pours[(size_t)v.pour];
    snprintf(t, sizeof t, L("Pour %d of %d  |  ", "الصبة %d من %d  |  "), v.pour + 1, (int)b.r.pours.size());
    line = std::string(t) + ml(p.volume_dml);
  } else if (armed) line = brew_prep_text(brew_water_only(b.r));
  else if (v.phase == BrewPhase::Done)
    line = brew_water_only(b.r) ? L("Your water is ready", "الماء جاهز") : L("Your coffee is ready", "قهوتك جاهزة");
  else if (v.phase >= BrewPhase::Connecting && v.phase <= BrewPhase::Starting && !armed) line = L("Getting the machine ready", "نجهز الإكسبلوم");
  else if (!why.empty()) line = why;
  set_if(b.title, b.title_text, title);
  set_if(b.line, b.line_text, line);
  if (!b.drawn || v.phase != b.shown) {  // what the page holds changes with the phase only
    b.drawn = true;
    b.shown = v.phase;
    lv_obj_set_style_text_color(b.title, hex(unknown || failed ? RED : TEXT), 0);
    lv_obj_set_style_text_color(b.line, hex(unknown || failed ? AMBER : SUB), 0);
    vis(b.check, armed);
    vis(b.seg, !armed && !unknown && !failed);
    vis(b.stats, !armed && !unknown && !failed);
    vis(b.line, true);
    if (armed) brew_buttons(L("Start now", "ابدأ الآن"), tint, 0x111111, L("Back", "رجوع"), SEG_BG);
    else if (unknown) brew_buttons(L("I checked the machine", "تفقدت الإكسبلوم"), ACCENT, 0x111111, L("Stop", "إيقاف"), RED);
    else if (brew_active(v.phase)) brew_buttons(nullptr, 0, 0, L("Stop", "إيقاف"), RED);
    else if (v.phase == BrewPhase::Stopping) brew_buttons(nullptr, 0, 0, nullptr, 0);
    else brew_buttons(L("Done", "تم"), tint, 0x111111, nullptr, 0);
  }
  if (lv_obj_has_flag(b.stats, LV_OBJ_FLAG_HIDDEN)) return;
  segments_refresh(v);
  // water, temperature, coffee: the recipe's; time: the panel's clock since the machine reported brewing
  const int k = std::max(0, std::min<int>(v.pour, (int)b.r.pours.size() - 1));
  std::string vals[4];
  vals[0] = ml(b.r.water_dml());
  if (!b.r.pours.empty()) {
    snprintf(t, sizeof t, "%u\xC2\xB0" "C", (unsigned)((b.r.pours[(size_t)k].temp_dc + 5) / 10));
    vals[1] = t;
  } else {
    vals[1] = "--";
  }
  vals[2] = brew_water_only(b.r) ? "-" : grams(b.r.dose_dg);
  if (v.brewing_ms >= 0) {
    snprintf(t, sizeof t, "%02u:%02u", (unsigned)(v.brewing_ms / 60000), (unsigned)(v.brewing_ms / 1000 % 60));
    vals[3] = t;
  } else {
    vals[3] = "--:--";
  }
  for (int i = 0; i < 4; ++i) set_if(b.val[i], b.vals[i], vals[i]);
}
void brew_timer_cb(lv_timer_t *) { brew_refresh(); }
void brew_close_async(void *) {
  Brew &b = g_bw;
  if (b.timer) lv_timer_delete(b.timer);
  if (b.page) lv_obj_delete(b.page);
  b = Brew();
}
bool brew_main() {
  if (!g_bw.page || !g_brew) return false;
  BrewView v;
  g_brew->view(v);
  if (v.phase == BrewPhase::Armed) {
    const char *why = g_brew->start();
    g_bw.refusal = why ? why : "";
  } else if (v.phase == BrewPhase::Unknown) {
    g_brew->acknowledge();
  } else if (!brew_active(v.phase) && v.phase != BrewPhase::Stopping) {
    lv_async_call(brew_close_async, nullptr);  // the tap's own event is still running on the page
    return true;
  } else {
    return false;
  }
  g_bw.drawn = false;
  brew_refresh();
  return true;
}
void brew_main_cb(lv_event_t *) { brew_main(); }
bool brew_stop() {
  if (!g_bw.page || !g_brew) return false;
  const char *why = g_brew->stop();
  g_bw.refusal = why ? why : "";
  g_bw.drawn = false;
  brew_refresh();
  return !why;
}
void brew_stop_cb(lv_event_t *) { brew_stop(); }
bool brew_open(int src) {
  lib::Recipe r;
  if (!g_brew || g_bw.page || src < 0 || !detail_recipe(src, r)) return false;
  Brew &b = g_bw;
  b.r = r;
  BrewView v0;
  g_brew->view(v0);
  // a run whose end is unknown (also restored after a restart): nothing to load; the page shows the lock and its reason
  const char *why = v0.phase == BrewPhase::Unknown ? nullptr : g_brew->load(r);
  b.refusal = why ? why : "";
  const uint32_t tint = r.color ? r.color : ACCENT;
  b.page = plain(g_scr);
  lv_obj_set_pos(b.page, 0, SB);
  lv_obj_set_size(b.page, W, H - SB);
  lv_obj_add_flag(b.page, LV_OBJ_FLAG_CLICKABLE);  // taps never reach the recipe screen underneath
  lv_obj_set_style_base_dir(b.page, LV_BASE_DIR_LTR, 0);  // positions mirrored by mx()
  lv_obj_set_style_bg_opa(b.page, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(b.page, lv_color_mix(hex(tint), hex(BG_MOD), 36), 0);  // Rev 3: the recipe's tint above
  lv_obj_set_style_bg_grad_color(b.page, hex(BG_MOD), 0);
  lv_obj_set_style_bg_grad_dir(b.page, LV_GRAD_DIR_VER, 0);
  lv_obj_set_style_bg_grad_stop(b.page, 170, 0);
  // the scene on one side, words and numbers on the other
  scene_build(b.page, mx(M, SC_W), 22, tint);
  BrewView v;
  g_brew->view(v);
  b.col = plain(b.page);
  lv_obj_set_pos(b.col, mx(W - M - BREW_RW, BREW_RW), 6);
  lv_obj_set_size(b.col, BREW_RW, H - SB - 12);
  lv_obj_set_flex_flow(b.col, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(b.col, 8, 0);
  lv_obj_set_style_base_dir(b.col, ar() ? LV_BASE_DIR_RTL : LV_BASE_DIR_LTR, 0);
  name_label(b.col, r.name.c_str(), F::M22, hex(SUB), BREW_RW, 1);
  b.title = label(b.col, "", F::B40, hex(TEXT));
  lv_obj_set_width(b.title, BREW_RW);
  lv_obj_set_style_base_dir(b.title, ar() ? LV_BASE_DIR_RTL : LV_BASE_DIR_LTR, 0);
  b.line = label(b.col, "", F::M26, hex(SUB));
  lv_obj_set_width(b.line, BREW_RW);
  lv_obj_set_style_base_dir(b.line, ar() ? LV_BASE_DIR_RTL : LV_BASE_DIR_LTR, 0);
  segments_build(b.col, tint);
  b.stats = plain(b.col);
  lv_obj_set_size(b.stats, BREW_RW, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(b.stats, LV_FLEX_FLOW_ROW_WRAP);
  lv_obj_set_style_pad_row(b.stats, 8, 0);
  lv_obj_set_style_pad_column(b.stats, 8, 0);
  lv_obj_set_style_base_dir(b.stats, ar() ? LV_BASE_DIR_RTL : LV_BASE_DIR_LTR, 0);
  const char *names[4] = {L("Water", "الماء"), L("Temperature", "الحرارة"), L("Coffee", "وزن البن"), L("Time", "الوقت")};
  for (int k = 0; k < 4; ++k) {
    lv_obj_t *c = box(b.stats, 0, 0, (BREW_RW - 8) / 2, 86, CARD, R_SM);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(c, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_hor(c, 12, 0);
    lv_obj_set_style_pad_row(c, 4, 0);
    lv_obj_set_style_base_dir(c, ar() ? LV_BASE_DIR_RTL : LV_BASE_DIR_LTR, 0);
    label(c, names[k], F::M20, hex(SUB));
    b.val[k] = label(c, "--", F::B32, hex(TEXT));
    lv_obj_set_style_base_dir(b.val[k], ar() && (k == 0 || k == 2) ? LV_BASE_DIR_RTL : LV_BASE_DIR_LTR, 0);  // 93°C and 00:07 read left to right
  }
  // Rev 3's "Ready to brew?" check (D19), shown while the recipe waits on the machine for the start
  b.check = plain(b.col);
  lv_obj_set_size(b.check, BREW_RW, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(b.check, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(b.check, 12, 0);
  lv_obj_set_style_pad_top(b.check, 6, 0);
  const bool coffee = !brew_water_only(r);
  check_item(b.check, coffee ? L("Cup, dripper and filter in place", "الكوب والقمع والفلتر في مكانها")
                             : L("Cup or carafe in place", "الكوب أو الوعاء في مكانه"), nullptr);
  if (coffee)
    check_item(b.check, r.has(lib::kGrinderOn) ? L("Coffee beans ready", "حبوب القهوة جاهزة") : L("Ground coffee in the filter", "القهوة المطحونة في الفلتر"),
               grams(r.dose_dg).c_str());
  check_item(b.check, L("Water available", "الماء متوفر"), ml(r.water_dml()).c_str());
  lv_obj_add_flag(b.check, LV_OBJ_FLAG_HIDDEN);
  lv_obj_t *sp = plain(b.col);
  lv_obj_set_flex_grow(sp, 1);
  b.btns = plain(b.col);
  lv_obj_set_size(b.btns, BREW_RW, 66);
  lv_obj_set_style_base_dir(b.btns, LV_BASE_DIR_LTR, 0);  // placed by brew_buttons()
  b.stop = box(b.btns, 0, 0, BREW_RW, 66, RED, R_SM);
  pressable(b.stop, brew_stop_cb, nullptr);
  b.stop_lbl = label(b.stop, "", F::B32, hex(TEXT));
  lv_obj_center(b.stop_lbl);
  b.main = box(b.btns, 0, 0, BREW_RW, 66, tint, R_SM);
  pressable(b.main, brew_main_cb, nullptr);
  b.main_lbl = label(b.main, "", F::B32, hex(0x111111));
  lv_obj_center(b.main_lbl);
  lv_obj_move_foreground(b.page);
  b.timer = lv_timer_create(brew_timer_cb, 50, nullptr);  // the scene at 20 frames a second (Rev 3)
  brew_refresh();
  return true;
}
void brew_start_cb(lv_event_t *) {
  if (g_d.src >= 0) brew_open(g_d.src);
}
