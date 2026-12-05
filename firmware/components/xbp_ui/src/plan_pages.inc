// B3 (N6): the Schedule page with real schedules, the schedule editor (recipe chosen from My Recipes), "coffee time",
// the screen saver and the sleep hours. Included by ui.cpp after the settings pages.
//
// Gate S is off: a due schedule only shows "coffee time"; the brew page then loads the recipe and nothing starts
// without the usual explicit tap.
namespace {
const char *const DAY_AR[7] = {"سبت", "أحد", "إثنين", "ثلاثاء", "أربعاء", "خميس", "جمعة"};
const char *const DAY_EN[7] = {"Sat", "Sun", "Mon", "Tue", "Wed", "Thu", "Fri"};
const char *day_name(int k) { return ar() ? DAY_AR[k] : DAY_EN[k]; }
std::string days_text(uint8_t d) {
  if (d == 0) return L("Once", "مرة واحدة");
  if (d == 127) return L("Every day", "كل يوم");
  if (d == 62) return L("Sunday to Thursday", "من الأحد إلى الخميس");
  if (d == 65) return L("Weekend", "نهاية الأسبوع");
  std::string s;
  for (int k = 0; k < 7; ++k)
    if ((d >> k) & 1) s += std::string(s.empty() ? "" : " ") + day_name(k);
  return s;
}
bool recipe_present(const lib::Id &id) {
  if (!g_lib || id.empty()) return false;
  const int r = g_lib->find(id);
  return r >= 0 && !(g_lib->row((size_t)r).flags & lib::kDeleted);
}
std::string recipe_title(const lib::Id &id) {
  if (id.empty()) return L("Choose a recipe", "اختر وصفة");
  if (!recipe_present(id)) return L("Recipe missing", "الوصفة غير موجودة");
  return std::string(g_lib->name((size_t)g_lib->find(id)));
}
std::string hhmm(int h, int m) {
  char b[24];
  snprintf(b, sizeof b, "%02d:%02d", ((h % 24) + 24) % 24, ((m % 60) + 60) % 60);
  return b;
}
// ADR-030: why an automatic start did not happen, in words
const char *auto_why_text(int w) {
  switch (w) {
    case AW_STARTED: return L("Started automatically.", "بدأ التحضير تلقائيًا.");
    case AW_OFF: return L("automatic schedules are off.", "التشغيل التلقائي معطّل لكل المواعيد.");
    case AW_NOT_ARMED: return L("this time was not confirmed.", "لم تؤكد التجهيز لهذا الموعد.");
    case AW_CLOCK: return L("the clock was not confirmed online since the start.", "لم تتأكد الساعة من الإنترنت منذ التشغيل.");
    case AW_NO_MACHINE: return L("no machine chosen.", "لم تُختر ماكينة.");
    case AW_BUSY: return L("another brew or a manual page was in progress.", "كانت هناك عملية أخرى جارية.");
    case AW_UNKNOWN: return L("an earlier run's end is not known.", "نهاية عملية سابقة غير معروفة.");
    case AW_PENDING: return L("an earlier attempt was still open.", "كانت محاولة سابقة مفتوحة.");
    case AW_STORAGE: return L("the attempt could not be saved.", "تعذر حفظ المحاولة.");
    case AW_LOAD_FAILED: return L("the recipe could not be opened (the machine link, or a value the machine does not take).", "تعذر فتح الوصفة (الاتصال بالماكينة، أو قيمة لا تقبلها).");
    case AW_NOT_LOADED: return L("the machine did not confirm the recipe.", "لم تؤكد الماكينة استلام الوصفة.");
    case AW_START_REFUSED: return L("the start was refused.", "رُفض أمر البدء.");
    case AW_INTERRUPTED: return L("the panel restarted during the attempt.", "أُعيد تشغيل الشاشة أثناء المحاولة.");
    case AW_REAL_LOCKED: return L("automatic start on the real machine is not approved yet.", "التشغيل التلقائي على الماكينة الحقيقية لم يُعتمد بعد.");
  }
  return "";
}
// When it fires next, in words (amber when it will not run as set).
std::string next_text(const SchedView &v, uint32_t &col) {
  col = GREEN;
  if (v.paused) return col = AMBER, L("Paused", "متوقف");
  if (!recipe_present(v.recipe)) return col = AMBER, L("No recipe", "بلا وصفة");
  if (!v.ack_ok) return col = AMBER, L("Confirm setup", "أكّد التجهيز");
  if (v.skip_next) return col = AMBER, L("Skips next", "يتخطى القادم");
  if (v.next_in_min < 0) return col = SUB, L("Needs the clock", "تحتاج الساعة");
  char b[48];
  const int m = v.next_in_min;
  if (m < 60) snprintf(b, sizeof b, L("In %d min", "بعد %d د"), m);
  else if (m < 24 * 60) snprintf(b, sizeof b, L("In %d h %d min", "بعد %d س %d د"), m / 60, m % 60);
  else snprintf(b, sizeof b, L("In %d days", "بعد %d أيام"), m / (24 * 60));
  return b;
}

// ---- Schedule page (with a plan): title and + New, then one card per schedule
lv_obj_t *g_sched_list = nullptr, *g_home_next = nullptr;
uint32_t g_sched_sig = 0;
void sd_open(uint32_t id);
void sched_card_cb(lv_event_t *e) {  // a card opens the schedule's own page (a26)
  const uint32_t id = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
  lv_async_call([](void *p) { sd_open((uint32_t)(uintptr_t)p); }, (void *)(uintptr_t)id);
}
void sched_new_cb(lv_event_t *) {
  lv_async_call([](void *) { sched_new(-1); }, nullptr);
}
lv_obj_t *g_auto_lbl = nullptr;
void auto_paint() {
  if (!g_auto_lbl || !g_ph || !g_ph->auto_get) return;
  const bool on = g_ph->auto_get();
  set_text(g_auto_lbl, on ? L("Auto: on", "التلقائي: يعمل") : L("Auto: off", "التلقائي: متوقف"));
  lv_obj_set_style_text_color(g_auto_lbl, hex(on ? GREEN : AMBER), 0);
}
void plan_fill(bool force);
bool auto_toggle() {
  if (!g_ph || !g_ph->auto_get || !g_ph->auto_set) return false;
  g_ph->auto_set(!g_ph->auto_get());
  auto_paint();
  plan_fill(true);
  return true;
}
void sched_auto_cb(lv_event_t *) {
  lv_async_call([](void *) { auto_toggle(); }, nullptr);
}
void plan_fill(bool force) {
  if (!g_ph || !g_ph->list) return;
  SchedView v[16];
  const int n = g_ph->list(v, 16);
  std::vector<std::string> next(n > 0 ? (size_t)n : 0);
  std::vector<uint32_t> col(next.size());
  uint32_t h = 2166136261u;
  auto mix = [&](uint32_t x) { h = (h ^ x) * 16777619u; };
  int best = -1;
  for (int i = 0; i < n; ++i) {
    next[(size_t)i] = next_text(v[i], col[(size_t)i]);
    for (char c : next[(size_t)i]) mix((uint8_t)c);
    mix(v[i].id), mix(v[i].hh * 60u + v[i].mm), mix(v[i].days), mix(v[i].ready), mix(v[i].paused);
    mix(v[i].autorun), mix(v[i].armed), mix(v[i].auto_on);
    for (uint8_t b : v[i].recipe.b) mix(b);
    if (!v[i].paused && !v[i].skip_next && v[i].next_in_min >= 0 && recipe_present(v[i].recipe) &&
        (best < 0 || v[i].next_in_min < v[best].next_in_min))
      best = i;
  }
  mix((uint32_t)n);
  if (g_home_next) {  // Home: the next run (as in Rev 3: "Next 07:00")
    const std::string t = best >= 0 ? std::string(L("Next", "الموعد القادم")) + " " + hhmm(v[best].hh, v[best].mm) : "";
    set_text(g_home_next, t.c_str());
  }
  if (!g_sched_list || (!force && h == g_sched_sig)) return;
  g_sched_sig = h;
  lv_obj_clean(g_sched_list);
  if (n == 0) {
    lv_obj_t *e = label(g_sched_list, L("No schedules yet. Tap + New.", "لا توجد مواعيد بعد. اضغط + جديد."), F::M22, hex(SUB));
    lv_obj_set_width(e, LV_PCT(100));
    lv_obj_set_style_text_align(e, LV_TEXT_ALIGN_CENTER, 0);
    return;
  }
  for (int i = 0; i < n; ++i) {
    const SchedView &s = v[i];
    lv_obj_t *c = box(g_sched_list, 0, 0, 10, 96, CARD, R_SM);
    lv_obj_set_width(c, LV_PCT(100));
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(c, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(c, 12, 0);
    lv_obj_set_style_pad_hor(c, 16, 0);
    pressable(c, sched_card_cb, (void *)(uintptr_t)s.id);
    lv_obj_t *tm = label(c, hhmm(s.hh, s.mm).c_str(), F::B40, hex(s.paused || !s.ack_ok ? DIM : TEXT));
    lv_obj_set_width(tm, 124);
    lv_obj_set_style_base_dir(tm, LV_BASE_DIR_LTR, 0);
    lv_obj_t *mid = plain(c);
    lv_obj_set_size(mid, 370, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(mid, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(mid, 2, 0);
    name_label(mid, s.name[0] ? s.name : recipe_title(s.recipe).c_str(), F::B26, hex(recipe_present(s.recipe) ? TEXT : AMBER), 370, 1);
    const char *how = !s.autorun ? L("Alert", "تنبيه")
                      : s.armed && s.auto_on ? L("Auto", "تلقائي")
                                             : L("Auto: confirm", "تلقائي: أكّد");
    const std::string sub = days_text(s.days) + "  -  " + (s.ready ? L("Ready by", "جاهز عند") : L("Start at", "يبدأ عند")) +
                            "  -  " + how;
    lv_obj_t *sl = label(mid, sub.c_str(), F::M20, hex(SUB));
    lv_obj_set_width(sl, 370);
    lv_label_set_long_mode(sl, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_t *w = label(c, next[(size_t)i].c_str(), F::M20, hex(col[(size_t)i]));
    lv_obj_set_width(w, 136);
  }
}
void build_schedule_plan(lv_obj_t *p) {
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
  if (g_ph && g_ph->auto_get) {  // ADR-030: all automatic schedules on or off
    lv_obj_t *sw = box(top, 0, 0, 190, 52, SEG_BG, R_SM);
    lv_obj_set_style_margin_right(sw, ar() ? 0 : 10, 0);
    lv_obj_set_style_margin_left(sw, ar() ? 10 : 0, 0);
    pressable(sw, sched_auto_cb, nullptr);
    g_auto_lbl = label(sw, "", F::M22, hex(TEXT));
    lv_obj_center(g_auto_lbl);
    auto_paint();
  }
  lv_obj_t *add = box(top, 0, 0, 140, 52, ACCENT, R_SM);
  pressable(add, sched_new_cb, nullptr);
  lv_obj_center(label(add, L("+ New", "+ جديد"), F::B26, hex(0x000000)));
  lv_obj_t *list = plain(p);
  lv_obj_set_width(list, LV_PCT(100));
  lv_obj_set_flex_grow(list, 1);
  lv_obj_add_flag(list, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(list, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_OFF);
  lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(list, 8, 0);
  g_sched_list = list;
  g_sched_sig = 0;
  plan_fill(true);
}
void home_next_make(lv_obj_t *fav) {
  g_home_next = label(fav, "", F::M22, hex(NEXT_TEXT));
  lv_obj_set_style_base_dir(g_home_next, ar() ? LV_BASE_DIR_RTL : LV_BASE_DIR_LTR, 0);
  lv_obj_align(g_home_next, ar() ? LV_ALIGN_TOP_LEFT : LV_ALIGN_TOP_RIGHT, ar() ? 12 : -12, 12);
}

// ---- schedules, as Rev 3's approved screens (delivery\screens_rev3_v4 a26-a29; D11, D13, D24, D37):
//   - the form: on one side the choices (optional name, the recipe, a time wheel with one-minute steps, Ready by /
//     Start at, the days from Saturday), on the other the summary that follows them at once (recipe, time, estimated
//     start, the setup items with this recipe's amounts) and one button, «أكدت التجهيز، فعّل الموعد»;
//   - the recipe is chosen in a list over the form, favourites first (a28);
//   - a schedule's own page: skip next, edit, pause (or review and activate), cancel with a question (a26).
// Every change goes to the plan service, which saves it before anything else; the engine handles each occurrence once.
const char *const DAY_SHORT_AR[7] = {"سب", "أح", "إث", "ثل", "أر", "خم", "جم"};
const char *const DAY_SHORT_EN[7] = {"Sat", "Sun", "Mon", "Tue", "Wed", "Thu", "Fri"};
struct SchedEd {
  lv_obj_t *page = nullptr, *roll_h = nullptr, *roll_m = nullptr, *mode[2] = {}, *day[7] = {}, *recipe = nullptr,
           *s_name = nullptr, *s_time = nullptr, *s_policy = nullptr, *s_days = nullptr, *s_start_row = nullptr,
           *s_start = nullptr, *s_start_day = nullptr, *s_items = nullptr, *s_notice = nullptr, *confirm = nullptr,
           *autom[2] = {};  // ADR-030: Alert only / Start automatically
  Field name;
  SchedEdit e;
  bool ack_was_ok = true, can_confirm = false;
  lv_obj_t *pick = nullptr, *pick_list = nullptr;  // the recipe list (a28)
  std::vector<int> pick_order;
  int pick_built = 0;
  bool picking = false;
  lv_obj_t *detail = nullptr, *ask = nullptr;  // a schedule's page (a26) and its cancel question
  uint32_t detail_id = 0;
};
SchedEd g_se;
void sd_open(uint32_t id);
void se_open(const SchedEdit &e, bool ack_ok);
bool view_of(uint32_t id, SchedView &out) {
  if (!g_ph || !g_ph->list) return false;
  SchedView v[16];
  const int n = g_ph->list(v, 16);
  for (int i = 0; i < n; ++i)
    if (v[i].id == id) return out = v[i], true;
  return false;
}
SchedEdit edit_of(const SchedView &v) {
  SchedEdit e;
  e.id = v.id, e.recipe = v.recipe, e.hh = v.hh, e.mm = v.mm, e.days = v.days, e.ready = v.ready;
  e.paused = v.paused, e.skip_next = v.skip_next, e.autorun = v.autorun;
  snprintf(e.name, sizeof e.name, "%s", v.name);
  return e;
}
lv_obj_t *veil(lv_obj_t *parent) {  // the dim cover behind a list or a question
  lv_obj_t *o = plain(parent);
  lv_obj_set_size(o, W, H);
  lv_obj_set_pos(o, 0, 0);
  lv_obj_set_style_bg_color(o, hex(0x000000), 0);
  lv_obj_set_style_bg_opa(o, LV_OPA_60, 0);
  lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_base_dir(o, LV_BASE_DIR_LTR, 0);
  return o;
}
lv_obj_t *se_btn(lv_obj_t *p, int x, int y, int w, int h, const char *t, uint32_t bg, uint32_t fg, lv_event_cb_t cb,
                 void *data) {  // a placed button (coffee time, saver pages)
  lv_obj_t *b = box(p, x, y, w, h, bg, R_SM);
  if (cb) pressable(b, cb, data);
  lv_obj_center(label(b, t, F::B26, hex(fg)));
  return b;
}
lv_obj_t *flat_btn(lv_obj_t *parent, int w, int h, const char *t, uint32_t bg, uint32_t fg, F f, lv_event_cb_t cb, void *data) {
  lv_obj_t *b = box(parent, 0, 0, w, h, bg, R_SM);
  if (cb) pressable(b, cb, data);
  lv_obj_t *l = label(b, t, f, hex(fg));
  lv_obj_set_width(l, w - 12);
  lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_center(l);
  return b;
}
// A full-width row (as Rev 3's), so its start is the reading side's edge of the column.
lv_obj_t *row_of(lv_obj_t *parent, int gap, bool rtl, lv_flex_align_t main = LV_FLEX_ALIGN_START) {
  lv_obj_t *r = plain(parent);
  lv_obj_set_size(r, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(r, main, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(r, gap, 0);
  lv_obj_set_style_base_dir(r, rtl ? LV_BASE_DIR_RTL : LV_BASE_DIR_LTR, 0);
  return r;
}
lv_obj_t *col_of(lv_obj_t *parent, int w, int gap) {
  lv_obj_t *c = plain(parent);
  lv_obj_set_size(c, w, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(c, gap, 0);
  lv_obj_set_style_base_dir(c, ar() ? LV_BASE_DIR_RTL : LV_BASE_DIR_LTR, 0);
  return c;
}
void back_arrow(lv_obj_t *parent, lv_event_cb_t cb) {
  lv_obj_t *bk = plain(parent);
  lv_obj_set_size(bk, 56, 48);
  pressable(bk, cb, nullptr);
  lv_obj_t *a = lv_label_create(bk);
  lv_obj_set_style_text_font(a, &lv_font_montserrat_28, 0);
  lv_obj_set_style_text_color(a, hex(TEXT), 0);
  lv_label_set_text(a, ar() ? LV_SYMBOL_RIGHT : LV_SYMBOL_LEFT);
  lv_obj_center(a);
}
void item_row(lv_obj_t *parent, const char *title, const char *value, uint32_t col) {  // dot, title, dash, value
  lv_obj_t *r = row_of(parent, 8, ar());
  box(r, 0, 0, 8, 8, ACCENT, 4);
  label(r, title, F::M20, hex(col));
  if (value) {
    lv_obj_t *d = label(r, "\xE2\x80\x94", F::M20, hex(DIM));
    lv_obj_set_style_base_dir(d, LV_BASE_DIR_LTR, 0);
    label(r, value, F::M20, hex(col));
  }
}

// ---- the form (a27, a29)
std::string units(uint32_t v, const char *en, const char *a) {
  char b[24];
  snprintf(b, sizeof b, "%u %s", (unsigned)v, ar() ? a : en);
  return b;
}
void se_kb(bool on) {
  Field &f = g_se.name;
  if (on) {
    if (!f.box) return;
    if (!g_kb) kb_build();
    g_ff = &f;
    g_kb_mode = ar() ? 1 : 0;
    kb_apply();
    lv_obj_remove_flag(g_kb, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(g_kb);
    lv_obj_remove_flag(f.caret, LV_OBJ_FLAG_HIDDEN);
    if (!g_blink) g_blink = lv_timer_create(blink_cb, 500, nullptr);
    field_refresh();
  } else if (g_ff == &f) {
    if (g_kb) lv_obj_add_flag(g_kb, LV_OBJ_FLAG_HIDDEN);
    if (f.caret) lv_obj_add_flag(f.caret, LV_OBJ_FLAG_HIDDEN);
    if (g_blink) lv_timer_delete(g_blink), g_blink = nullptr;
    g_ff = &g_f;
  }
}
void se_kb_ok() { se_kb(false); }
void se_name_tap_cb(lv_event_t *) { se_kb(true); }
void se_paint() {
  SchedEd &s = g_se;
  if (!s.page) return;
  SchedEdit &e = s.e;
  e.hh = (uint8_t)lv_roller_get_selected(s.roll_h);
  e.mm = (uint8_t)lv_roller_get_selected(s.roll_m);
  for (int k = 0; k < 7; ++k) {
    const bool on = (e.days >> k) & 1;
    lv_obj_set_style_bg_color(s.day[k], hex(on ? TEXT : SEG_BG), 0);
    lv_obj_set_style_text_color(lv_obj_get_child(s.day[k], 0), hex(on ? 0x000000 : TEXT), 0);
  }
  for (int k = 0; k < 2; ++k) {
    const bool on = (k == 0) == e.ready;
    lv_obj_set_style_bg_color(s.mode[k], hex(on ? TEXT : SEG_BG), 0);
    lv_obj_set_style_text_color(lv_obj_get_child(s.mode[k], 0), hex(on ? 0x000000 : TEXT), 0);
  }
  for (int k = 0; k < 2 && s.autom[0]; ++k) {  // ADR-030
    const bool on = (k == 1) == e.autorun;
    lv_obj_set_style_bg_color(s.autom[k], hex(on ? TEXT : SEG_BG), 0);
    lv_obj_set_style_text_color(lv_obj_get_child(s.autom[k], 0), hex(on ? 0x000000 : TEXT), 0);
  }
  const bool picked = recipe_present(e.recipe);
  const std::string rn = picked ? recipe_title(e.recipe) : "";
  set_text(s.recipe, picked ? rn.c_str() : L("Choose a recipe", "اختر الوصفة"));
  lv_obj_set_style_text_color(s.recipe, hex(picked ? TEXT : ACCENT), 0);
  lv_obj_set_style_base_dir(s.recipe, picked && !has_rtl(rn.c_str()) ? LV_BASE_DIR_LTR : (ar() ? LV_BASE_DIR_RTL : LV_BASE_DIR_LTR), 0);
  // the summary
  set_text(s.s_name, picked ? rn.c_str() : L("No recipe chosen yet", "لم تختر وصفة بعد"));
  lv_label_set_text(s.s_time, hhmm(e.hh, e.mm).c_str());
  set_text(s.s_policy, e.ready ? L("Ready by", "جاهز عند") : L("Start at", "يبدأ عند"));
  set_text(s.s_days, days_text(e.days).c_str());
  lv_obj_clean(s.s_items);
  s.can_confirm = picked;
  if (!picked) {
    lv_obj_add_flag(s.s_start_row, LV_OBJ_FLAG_HIDDEN);
    set_text(s.s_notice, L("The recipe decides what the machine makes at this time.", "الوصفة تحدد ما سيحضّره الإكسبلوم في هذا الوقت."));
    lv_obj_set_style_text_color(s.s_notice, hex(SUB), 0);
  } else {
    lib::Recipe r;
    const bool have = detail_recipe(g_lib->find(e.recipe), r);
    if (e.ready) {  // the estimated start: the set time less the brew's length
      const uint32_t dur = g_ph && g_ph->brew_seconds ? g_ph->brew_seconds(e.recipe) : 240;
      int m = e.hh * 60 + e.mm - (int)((dur + 59) / 60);
      const bool before = m < 0;
      if (before) m += 1440;
      lv_label_set_text(s.s_start, hhmm(m / 60, m % 60).c_str());
      set_text(s.s_start_day, before ? L("(the day before)", "(اليوم السابق)") : "");
      lv_obj_remove_flag(s.s_start_row, LV_OBJ_FLAG_HIDDEN);
    } else {
      lv_obj_add_flag(s.s_start_row, LV_OBJ_FLAG_HIDDEN);
    }
    const bool coffee = have && r.kind != lib::Kind::WaterOnly;
    item_row(s.s_items, coffee ? L("Cup, dripper and filter in place", "الكوب والقمع والفلتر في مكانها")
                               : L("Cup or carafe in place", "الكوب أو الوعاء في مكانه"), nullptr, TEXT);
    if (coffee) {
      char g[24];
      if (r.dose_dg % 10) snprintf(g, sizeof g, ar() ? "%u.%u جم" : "%u.%u g", r.dose_dg / 10u, r.dose_dg % 10u);
      else snprintf(g, sizeof g, ar() ? "%u جم" : "%u g", r.dose_dg / 10u);
      item_row(s.s_items, L("Coffee ready", "البن جاهز"), g, TEXT);
    }
    item_row(s.s_items, L("Water available", "الماء متوفر"), units((r.water_dml() + 5) / 10, "ml", "مل").c_str(), TEXT);
    const bool changed = e.id && !s.ack_was_ok;
    set_text(s.s_notice, changed ? L("The recipe changed. Review this summary and confirm again.", "تغيرت الوصفة. راجع الملخص وأكد من جديد.")
                         : e.autorun ? L("Starts by itself at the next time only. Your confirmation, not a sensor reading.",
                                         "سيبدأ التحضير وحده في الموعد القادم فقط. هذا إقرار منك وليس قراءة مستشعر.")
                         : e.days ? L("Your confirmation, not a sensor reading. Prepare again before each day.", "هذا إقرار منك وليس قراءة مستشعر. جهّز من جديد قبل كل يوم.")
                                  : L("Your confirmation, not a sensor reading.", "هذا إقرار منك وليس قراءة مستشعر."));
    lv_obj_set_style_text_color(s.s_notice, hex(changed ? AMBER : SUB), 0);
  }
  lv_obj_set_style_bg_color(s.confirm, hex(s.can_confirm ? ACCENT : 0x5A4E40), 0);
  lv_obj_set_style_text_color(lv_obj_get_child(s.confirm, 0), hex(s.can_confirm ? 0x000000 : 0x2A2420), 0);
}
void se_roller_cb(lv_event_t *) { se_paint(); }
// One-minute steps that carry into the hour; past midnight a repeating schedule's days move with it (D13).
void se_minute(int dir) {
  SchedEd &s = g_se;
  int m = (int)lv_roller_get_selected(s.roll_h) * 60 + (int)lv_roller_get_selected(s.roll_m) + dir;
  if (m >= 1440 || m < 0) {
    m = (m + 1440) % 1440;
    const uint8_t d = s.e.days;
    if (d) s.e.days = dir > 0 ? (uint8_t)(((d << 1) | (d >> 6)) & 127) : (uint8_t)(((d >> 1) | (d << 6)) & 127);
  }
  lv_roller_set_selected(s.roll_h, (uint32_t)(m / 60), LV_ANIM_OFF);
  lv_roller_set_selected(s.roll_m, (uint32_t)(m % 60), LV_ANIM_OFF);
  se_paint();
}
void se_step_cb(lv_event_t *e) { se_minute((intptr_t)lv_event_get_user_data(e) ? 1 : -1); }
void se_auto_cb(lv_event_t *e) {  // ADR-030: Alert only / Start automatically
  g_se.e.autorun = (intptr_t)lv_event_get_user_data(e) == 1;
  se_paint();
}
void se_mode_cb(lv_event_t *e) {
  g_se.e.ready = (intptr_t)lv_event_get_user_data(e) == 0;
  se_paint();
}
void se_day_cb(lv_event_t *e) {
  g_se.e.days ^= (uint8_t)(1u << (int)(intptr_t)lv_event_get_user_data(e));
  se_paint();
}
void se_close() {
  SchedEd &s = g_se;
  se_kb(false);
  if (s.pick) lv_obj_delete(s.pick);
  if (s.page) lv_obj_delete(s.page);
  s.pick = s.pick_list = s.page = nullptr;
  s.picking = false;
  s.name = Field();
  if (s.detail && s.detail_id) {  // back on the schedule's own page, with what changed
    const uint32_t id = s.detail_id;
    lv_async_call([](void *p) { sd_open((uint32_t)(uintptr_t)p); }, (void *)(uintptr_t)id);
  }
}
void se_back_cb(lv_event_t *) {
  lv_async_call([](void *) { se_close(); }, nullptr);
}
bool se_save() {  // «أكدت التجهيز، فعّل الموعد»
  SchedEd &s = g_se;
  if (!s.page || !g_ph || !g_ph->save || !s.can_confirm) return false;
  se_paint();
  std::string n = s.name.text;
  for (char &c : n)
    if (c == '\n' || c == '\r') c = ' ';
  snprintf(s.e.name, sizeof s.e.name, "%s", n.c_str());
  s.e.paused = false;
  s.e.confirm = true;
  const char *why = g_ph->save(s.e);
  if (why) {
    set_text(s.s_notice, ar() ? (!strcmp(why, "full") ? "لا مكان لموعد آخر (16 موعدًا على الأكثر)." : "تعذر حفظ الموعد.") : why);
    lv_obj_set_style_text_color(s.s_notice, hex(AMBER), 0);
    return false;
  }
  if (s.detail) s.detail_id = s.e.id;
  se_close();
  plan_fill(true);
  return true;
}
void se_save_cb(lv_event_t *) {
  lv_async_call([](void *) { se_save(); }, nullptr);
}
// ---- the recipe list over the form (a28): favourites first, rows made as the list scrolls
void pick_close() {
  SchedEd &s = g_se;
  if (s.pick) lv_obj_delete(s.pick);
  s.pick = s.pick_list = nullptr;
  s.picking = false;
}
void pick_take_idx(int i) {
  SchedEd &s = g_se;
  if (g_lib && i >= 0 && i < (int)g_lib->size()) s.e.recipe = g_lib->row((size_t)i).id;
  pick_close();
  se_paint();
}
void pick_row_cb(lv_event_t *e) {
  lv_async_call([](void *p) { pick_take_idx((int)(intptr_t)p); }, lv_event_get_user_data(e));
}
void pick_more(int upto) {
  SchedEd &s = g_se;
  upto = std::min(upto, (int)s.pick_order.size());
  for (int n = s.pick_built; n < upto; ++n) {
    const int i = s.pick_order[(size_t)n];
    const demo::Recipe r = source_recipe(i);
    lv_obj_t *row = box(s.pick_list, 0, 0, 690, 74, CARD, R_SM);
    pressable(row, pick_row_cb, (void *)(intptr_t)i);
    lv_obj_t *c = col_of(row, 660, 0);
    lv_obj_center(c);
    name_label(c, r.name, F::B26, hex(TEXT), 660, 1);
    char b[96];
    meta_line(r, b, sizeof b);
    lv_obj_t *m = label(c, b, F::M20, hex(SUB));
    lv_obj_set_width(m, 660);
    lv_obj_set_style_text_align(m, ar() ? LV_TEXT_ALIGN_RIGHT : LV_TEXT_ALIGN_LEFT, 0);
    lv_label_set_long_mode(m, LV_LABEL_LONG_MODE_CLIP);
  }
  s.pick_built = std::max(s.pick_built, upto);
}
void pick_scroll_cb(lv_event_t *) {
  SchedEd &s = g_se;
  if (s.pick_list && s.pick_built < (int)s.pick_order.size() && lv_obj_get_scroll_bottom(s.pick_list) < 400)
    pick_more(s.pick_built + 8);
}
void pick_close_cb(lv_event_t *) {
  lv_async_call([](void *) { pick_close(); }, nullptr);
}
bool pick_open() {
  SchedEd &s = g_se;
  if (!s.page || s.pick || !g_lib) return false;
  se_kb(false);
  s.pick = veil(g_scr);
  lv_obj_t *m = box(s.pick, (W - 720) / 2, 20, 720, H - 40, CARD, R);
  lv_obj_set_style_pad_all(m, 14, 0);
  lv_obj_set_style_base_dir(m, LV_BASE_DIR_LTR, 0);
  lv_obj_t *t = label(m, L("Choose a recipe", "اختر الوصفة"), F::B32, hex(TEXT));
  lv_obj_align(t, ar() ? LV_ALIGN_TOP_RIGHT : LV_ALIGN_TOP_LEFT, 0, 4);
  lv_obj_t *x = box(m, 0, 0, 56, 48, SEG_BG, R_SM);
  pressable(x, pick_close_cb, nullptr);
  lv_obj_t *xl = lv_label_create(x);
  lv_obj_set_style_text_font(xl, &lv_font_montserrat_20, 0);
  lv_obj_set_style_text_color(xl, hex(TEXT), 0);
  lv_label_set_text(xl, LV_SYMBOL_CLOSE);
  lv_obj_center(xl);
  lv_obj_align(x, ar() ? LV_ALIGN_TOP_LEFT : LV_ALIGN_TOP_RIGHT, 0, 0);
  s.pick_list = plain(m);
  lv_obj_set_pos(s.pick_list, 0, 58);
  lv_obj_set_size(s.pick_list, 692, H - 40 - 28 - 58);
  lv_obj_add_flag(s.pick_list, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(s.pick_list, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(s.pick_list, LV_SCROLLBAR_MODE_OFF);
  lv_obj_set_flex_flow(s.pick_list, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(s.pick_list, 6, 0);
  lv_obj_add_event_cb(s.pick_list, pick_scroll_cb, LV_EVENT_SCROLL, nullptr);
  s.pick_order.clear();
  for (int pass = 0; pass < 2; ++pass)  // favourites first
    for (int i = 0; i < (int)g_lib->size(); ++i) {
      const lib::Row &rw = g_lib->row((size_t)i);
      if ((rw.flags & lib::kDeleted)) continue;
      if (((rw.flags & lib::kFavorite) != 0) == (pass == 0)) s.pick_order.push_back(i);
    }
  s.pick_built = 0;
  s.picking = true;
  pick_more(12);
  return true;
}
void se_pick_cb(lv_event_t *) {
  lv_async_call([](void *) { pick_open(); }, nullptr);
}
lv_obj_t *se_roller(lv_obj_t *parent, int n, int sel) {
  std::string opts;
  for (int k = 0; k < n; ++k) {
    char b[4];
    snprintf(b, sizeof b, "%02d", k);
    opts += b;
    if (k + 1 < n) opts += '\n';
  }
  lv_obj_t *r = lv_roller_create(parent);
  lv_obj_set_style_base_dir(r, LV_BASE_DIR_LTR, 0);
  lv_roller_set_options(r, opts.c_str(), LV_ROLLER_MODE_NORMAL);
  lv_roller_set_visible_row_count(r, 3);
  lv_roller_set_selected(r, (uint32_t)sel, LV_ANIM_OFF);
  lv_obj_set_width(r, 96);
  lv_obj_set_style_text_font(r, font(F::B26), 0);
  lv_obj_set_style_bg_color(r, hex(CARD), 0);
  lv_obj_set_style_bg_opa(r, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(r, 0, 0);
  lv_obj_set_style_radius(r, R_SM, 0);
  lv_obj_set_style_text_color(r, hex(MUTED), 0);
  lv_obj_set_style_text_align(r, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_style_bg_color(r, hex(SEG_BG), LV_PART_SELECTED);
  lv_obj_set_style_bg_opa(r, LV_OPA_COVER, LV_PART_SELECTED);
  lv_obj_set_style_text_color(r, hex(TEXT), LV_PART_SELECTED);
  lv_obj_add_event_cb(r, se_roller_cb, LV_EVENT_VALUE_CHANGED, nullptr);
  return r;
}
void se_open(const SchedEdit &e, bool ack_ok) {
  SchedEd &s = g_se;
  if (s.page) {
    se_kb(false);
    lv_obj_delete(s.page);
    s.page = nullptr;
  }
  if (g_searching && g_kb) kb_show(false);
  s.e = e;
  s.ack_was_ok = ack_ok;
  s.page = plain(g_scr);
  lv_obj_set_pos(s.page, 0, SB);
  lv_obj_set_size(s.page, W, H - SB);
  lv_obj_add_flag(s.page, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_bg_color(s.page, hex(BG), 0);
  lv_obj_set_style_bg_opa(s.page, LV_OPA_COVER, 0);
  lv_obj_set_style_base_dir(s.page, LV_BASE_DIR_LTR, 0);  // the two columns are placed by mx()
  constexpr int LW = 392, SW = 378, PAD = 10;
  // the choices
  lv_obj_t *left = col_of(s.page, LW, 7);
  lv_obj_set_pos(left, mx(PAD, LW), 4);
  lv_obj_t *top = row_of(left, 8, ar());
  back_arrow(top, se_back_cb);
  label(top, e.id ? L("Schedule setup", "تجهيز الموعد") : L("New schedule", "موعد جديد"), F::B26, hex(TEXT));
  lv_obj_t *nh = plain(left);
  lv_obj_set_size(nh, LW, FIELD_H);
  s.name = Field();
  s.name.max = 64;
  s.name.on_ok = se_kb_ok;
  field_make(s.name, nh, 0, 0, LW, L("Schedule name (optional)", "اسم الموعد (اختياري)"), se_name_tap_cb);
  s.name.text = e.name;
  s.name.cur = s.name.text.size();
  lv_obj_add_flag(s.name.caret, LV_OBJ_FLAG_HIDDEN);
  {  // field_refresh() works on the field being typed into; draw this one's text once by hand
    Field *keep = g_ff;
    g_ff = &s.name;
    field_refresh();
    g_ff = keep;
  }
  lv_obj_t *rc = box(left, 0, 0, LW, 54, CARD, R_SM);
  lv_obj_set_style_border_color(rc, hex(ACCENT), 0);
  lv_obj_set_style_border_width(rc, 1, 0);
  pressable(rc, se_pick_cb, nullptr);
  s.recipe = label(rc, "", F::B26, hex(TEXT));
  lv_obj_set_width(s.recipe, LW - 32);
  lv_label_set_long_mode(s.recipe, LV_LABEL_LONG_MODE_DOTS);
  lv_obj_set_style_text_align(s.recipe, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_center(s.recipe);
  lv_obj_t *times = row_of(left, 8, false, ar() ? LV_FLEX_ALIGN_END : LV_FLEX_ALIGN_START);  // the time reads left to right
  s.roll_h = se_roller(times, 24, e.hh);
  label(times, ":", F::B32, hex(TEXT));
  s.roll_m = se_roller(times, 60, e.mm);
  lv_obj_t *steps = plain(times);
  lv_obj_set_size(steps, 72, 108);
  lv_obj_t *up = box(steps, 0, 0, 72, 50, SEG_BG, R_SM);
  pressable(up, se_step_cb, (void *)1);
  lv_obj_center(label(up, LV_SYMBOL_UP, F::Sym20, hex(TEXT)));
  lv_obj_t *dn = box(steps, 0, 58, 72, 50, SEG_BG, R_SM);
  pressable(dn, se_step_cb, (void *)0);
  lv_obj_center(label(dn, LV_SYMBOL_DOWN, F::Sym20, hex(TEXT)));
  lv_obj_t *modes = row_of(left, 8, ar());
  s.mode[0] = flat_btn(modes, 192, 46, L("Ready by", "جاهز عند"), SEG_BG, TEXT, F::B26, se_mode_cb, (void *)0);
  s.mode[1] = flat_btn(modes, 192, 46, L("Start at", "يبدأ عند"), SEG_BG, TEXT, F::B26, se_mode_cb, (void *)1);
  lv_obj_t *days = row_of(left, 5, ar());  // from Saturday (D37), in reading order
  for (int k = 0; k < 7; ++k)
    s.day[k] = flat_btn(days, 51, 46, ar() ? DAY_SHORT_AR[k] : DAY_SHORT_EN[k], SEG_BG, TEXT, F::M20, se_day_cb, (void *)(intptr_t)k);

  // the summary
  lv_obj_t *sum = box(s.page, mx(PAD + LW + PAD, SW), 4, SW, H - SB - 12, CARD, R_SM);
  lv_obj_set_flex_flow(sum, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_all(sum, 12, 0);
  lv_obj_set_style_pad_row(sum, 8, 0);
  lv_obj_set_style_base_dir(sum, ar() ? LV_BASE_DIR_RTL : LV_BASE_DIR_LTR, 0);
  s.s_name = label(sum, "", F::B26, hex(TEXT));
  lv_obj_set_width(s.s_name, SW - 24);
  lv_label_set_long_mode(s.s_name, LV_LABEL_LONG_MODE_DOTS);
  lv_obj_t *wr = row_of(sum, 10, ar());
  s.s_time = label(wr, "", F::B40, hex(TEXT));
  lv_obj_set_style_base_dir(s.s_time, LV_BASE_DIR_LTR, 0);
  lv_obj_t *wc = col_of(wr, LV_SIZE_CONTENT, 0);
  s.s_policy = label(wc, "", F::M20, hex(SUB));
  s.s_days = label(wc, "", F::M20, hex(SUB));
  s.s_start_row = row_of(sum, 8, ar());
  label(s.s_start_row, L("Estimated start", "البدء التقديري"), F::M20, hex(SUB));
  s.s_start = label(s.s_start_row, "", F::M20, hex(SUB));
  lv_obj_set_style_base_dir(s.s_start, LV_BASE_DIR_LTR, 0);
  s.s_start_day = label(s.s_start_row, "", F::M20, hex(AMBER));
  s.s_items = col_of(sum, SW - 24, 6);
  s.s_notice = label(sum, "", F::M20, hex(SUB));
  lv_obj_set_width(s.s_notice, SW - 24);
  lv_obj_t *sp = plain(sum);
  lv_obj_set_flex_grow(sp, 1);
  s.autom[0] = s.autom[1] = nullptr;
  if (g_ph && g_ph->auto_get) {  // ADR-030: how it runs, alert only unless chosen
    constexpr int AW = (SW - 24 - 8) / 2;
    lv_obj_t *am = row_of(sum, 8, ar());
    s.autom[0] = flat_btn(am, AW, 46, L("Alert only", "تنبيه فقط"), SEG_BG, TEXT, F::M22, se_auto_cb, (void *)0);
    s.autom[1] = flat_btn(am, AW, 46, L("Start by itself", "تشغيل تلقائي"), SEG_BG, TEXT, F::M22, se_auto_cb, (void *)1);
  }
  s.confirm = flat_btn(sum, SW - 24, 60, L("Setup confirmed, activate", "أكدت التجهيز، فعّل الموعد"), ACCENT, 0x000000, F::B26,
                       se_save_cb, nullptr);
  lv_obj_move_foreground(s.page);
  se_paint();
}

// ---- a schedule's own page (a26)
void sd_close() {
  SchedEd &s = g_se;
  if (s.ask) lv_obj_delete(s.ask), s.ask = nullptr;
  if (s.detail) lv_obj_delete(s.detail), s.detail = nullptr;
  s.detail_id = 0;
}
void sd_back_cb(lv_event_t *) {
  lv_async_call([](void *) { sd_close(); }, nullptr);
}
void sd_answer(bool yes) {
  SchedEd &s = g_se;
  if (s.ask) lv_obj_delete(s.ask), s.ask = nullptr;
  if (!yes || !g_ph || !g_ph->remove) return;
  g_ph->remove(s.detail_id);
  sd_close();
  plan_fill(true);
}
void sd_keep_cb(lv_event_t *) {
  lv_async_call([](void *) { sd_answer(false); }, nullptr);
}
void sd_cancel_cb(lv_event_t *) {
  lv_async_call([](void *) { sd_answer(true); }, nullptr);
}
bool sd_action(int k) {
  SchedEd &s = g_se;
  SchedView v;
  if (!s.detail || !view_of(s.detail_id, v)) return false;
  SchedEdit e = edit_of(v);
  if (k == 1 || (k == 2 && (v.paused || !v.ack_ok || (v.autorun && !v.armed)))) {  // edit, or activate: always
                                                                                     // through the summary (Rev 3)
    se_open(e, v.ack_ok);
    return true;
  }
  if (k == 3) {  // cancel: ask first
    s.ask = veil(g_scr);
    lv_obj_t *m = box(s.ask, (W - 500) / 2, (H - 230) / 2, 500, 230, CARD, R);
    lv_obj_set_flex_flow(m, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(m, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(m, 14, 0);
    lv_obj_set_style_base_dir(m, ar() ? LV_BASE_DIR_RTL : LV_BASE_DIR_LTR, 0);
    label(m, L("Cancel this schedule?", "إلغاء هذا الموعد؟"), F::B32, hex(TEXT));
    lv_obj_t *n = name_label(m, recipe_title(v.recipe).c_str(), F::M22, hex(SUB), 460, 1);
    lv_obj_set_style_text_align(n, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_t *rw = row_of(m, 12, ar(), LV_FLEX_ALIGN_CENTER);
    flat_btn(rw, 200, 56, L("Keep", "إبقاء"), SEG_BG, TEXT, F::B26, sd_keep_cb, nullptr);
    flat_btn(rw, 220, 56, L("Cancel schedule", "إلغاء الموعد"), RED, TEXT, F::B26, sd_cancel_cb, nullptr);
    return true;
  }
  if (k == 0) e.skip_next = !e.skip_next;
  else e.paused = true;
  e.confirm = false;
  if (!g_ph || !g_ph->save || g_ph->save(e)) return false;
  plan_fill(true);
  sd_open(e.id);
  return true;
}
void sd_action_cb(lv_event_t *e) {
  lv_async_call([](void *p) { sd_action((int)(intptr_t)p); }, lv_event_get_user_data(e));
}
void sd_open(uint32_t id) {
  SchedEd &s = g_se;
  SchedView v;
  if (!view_of(id, v)) return;
  if (s.detail) lv_obj_delete(s.detail);
  if (g_searching && g_kb) kb_show(false);
  s.detail_id = id;
  s.detail = plain(g_scr);
  lv_obj_set_pos(s.detail, 0, SB);
  lv_obj_set_size(s.detail, W, H - SB);
  lv_obj_add_flag(s.detail, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_bg_color(s.detail, hex(BG), 0);
  lv_obj_set_style_bg_opa(s.detail, LV_OPA_COVER, 0);
  lv_obj_set_flex_flow(s.detail, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_all(s.detail, 16, 0);
  lv_obj_set_style_pad_row(s.detail, 12, 0);
  lv_obj_set_style_base_dir(s.detail, ar() ? LV_BASE_DIR_RTL : LV_BASE_DIR_LTR, 0);
  lv_obj_t *top = row_of(s.detail, 12, ar());
  back_arrow(top, sd_back_cb);
  lv_obj_t *t = label(top, hhmm(v.hh, v.mm).c_str(), F::B40, hex(TEXT));
  lv_obj_set_style_base_dir(t, LV_BASE_DIR_LTR, 0);
  label(top, v.ready ? L("Ready by", "جاهز عند") : L("Start at", "يبدأ عند"), F::M26, hex(SUB));
  if (v.name[0]) name_label(s.detail, v.name, F::B32, hex(TEXT), 760, 1);
  name_label(s.detail, recipe_title(v.recipe).c_str(), v.name[0] ? F::M26 : F::B32, hex(v.name[0] ? SUB : TEXT), 760, 1);
  label(s.detail, days_text(v.days).c_str(), F::M26, hex(SUB));
  uint32_t col;
  const std::string when = next_text(v, col);
  label(s.detail, when.c_str(), F::M26, hex(col));
  if (v.skip_next) label(s.detail, L("The next time will be skipped.", "سيتم تخطي الموعد التالي."), F::M22, hex(AMBER));
  lv_obj_t *rw = row_of(s.detail, 10, ar());
  flat_btn(rw, 182, 76, v.skip_next ? L("Undo skip", "تراجع عن التخطي") : L("Skip next", "تخطي التالي"), SEG_BG, TEXT, F::M22,
           sd_action_cb, (void *)0);
  flat_btn(rw, 182, 76, L("Edit", "تعديل"), SEG_BG, TEXT, F::M22, sd_action_cb, (void *)1);
  flat_btn(rw, 182, 76, v.paused || !v.ack_ok || (v.autorun && !v.armed) ? L("Review, activate", "مراجعة وتفعيل") : L("Pause", "إيقاف مؤقت"),
           SEG_BG, TEXT, F::M22, sd_action_cb, (void *)2);
  flat_btn(rw, 182, 76, L("Cancel", "إلغاء"), RED, TEXT, F::M22, sd_action_cb, (void *)3);
  // ADR-030: how this schedule runs, and why its last automatic time did not start
  const char *how;
  uint32_t hc;
  if (!v.autorun) how = L("Alert only: at its time the Coffee time page shows; nothing starts by itself.",
                          "تنبيه فقط: في الموعد تظهر صفحة وقت القهوة، ولا يبدأ شيء وحده."), hc = SUB;
  else if (!v.auto_on) how = L("Automatic schedules are off for the panel.", "التشغيل التلقائي معطّل لكل المواعيد."), hc = AMBER;
  else if (v.armed) how = L("Automatic: the next time starts by itself. Stop stays available.",
                            "تلقائي: يبدأ الموعد القادم وحده، والإيقاف متاح دائمًا."), hc = GREEN;
  else how = L("Automatic, but the next time is not confirmed. Prepare the cup, coffee, filter and water, then Review, activate.",
               "تلقائي، لكن الموعد القادم غير مؤكد. جهّز الكوب والبن والفلتر والماء، ثم اضغط مراجعة وتفعيل."), hc = AMBER;
  lv_obj_t *hl = label(s.detail, how, F::M22, hex(hc));
  lv_obj_set_width(hl, W - 32);
  if (v.autorun && v.last_why && v.last_why != AW_STARTED) {
    const std::string lw = std::string(L("Last time it did not start: ", "آخر مرة لم يبدأ: ")) + auto_why_text(v.last_why);
    lv_obj_t *ll = label(s.detail, lw.c_str(), F::M20, hex(AMBER));
    lv_obj_set_width(ll, W - 32);
  }
  lv_obj_move_foreground(s.detail);
}

// ---- coffee time: a due schedule. Brew opens the brew page with the recipe loaded; nothing starts by itself.
struct Coffee {
  lv_obj_t *page = nullptr;
  uint32_t sid = 0;
  lib::Id recipe;
};
Coffee g_cof;
void saver_hide();
void cof_close() {
  if (g_cof.page) lv_obj_delete(g_cof.page);
  g_cof = Coffee();
}
bool cof_brew() {
  if (!g_cof.page) return false;
  const uint32_t sid = g_cof.sid;
  const lib::Id id = g_cof.recipe;
  cof_close();
  if (!recipe_present(id) || g_bw.page) return false;
  if (g_ph && g_ph->coffee_accepted) g_ph->coffee_accepted(sid);
  return brew_open(g_lib->find(id));
}
void cof_brew_cb(lv_event_t *) {
  lv_async_call([](void *) { cof_brew(); }, nullptr);
}
void cof_later_cb(lv_event_t *) {
  lv_async_call([](void *) { cof_close(); }, nullptr);
}
bool cof_open(uint32_t sid, const lib::Id &id, int why = 0) {
  if (!recipe_present(id)) return false;
  cof_close();
  saver_hide();
  Coffee &c = g_cof;
  c.sid = sid;
  c.recipe = id;
  c.page = plain(g_scr);
  lv_obj_set_pos(c.page, 0, SB);
  lv_obj_set_size(c.page, W, H - SB);
  lv_obj_add_flag(c.page, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_bg_color(c.page, hex(BG), 0);
  lv_obj_set_style_bg_opa(c.page, LV_OPA_COVER, 0);
  lv_obj_set_style_base_dir(c.page, LV_BASE_DIR_LTR, 0);
  lv_obj_t *t = centered_label(c.page, F::B40, hex(ACCENT), W - 2 * M);
  set_text(t, L("Coffee time", "وقت القهوة"));
  lv_obj_set_pos(t, M, 50);
  lv_obj_t *n = name_label(c.page, recipe_title(id).c_str(), F::B32, hex(TEXT), W - 2 * M, 2);
  lv_obj_set_style_text_align(n, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_pos(n, M, 130);
  lv_obj_t *s = centered_label(c.page, F::M22, hex(SUB), W - 2 * M);
  lib::Recipe cr;
  const bool water = detail_recipe(g_lib ? g_lib->find(id) : -1, cr) && cr.kind == lib::Kind::WaterOnly;
  set_text(s, brew_prep_text(water));
  lv_obj_set_style_base_dir(s, ar() ? LV_BASE_DIR_RTL : LV_BASE_DIR_LTR, 0);
  lv_obj_set_pos(s, M, 230);
  if (why && why != AW_STARTED && why != AW_NOT_ARMED) {  // ADR-030: an automatic time that did not start
    lv_obj_t *wl = centered_label(c.page, F::M22, hex(AMBER), W - 2 * M);
    const std::string t2 = std::string(L("Did not start by itself: ", "لم يبدأ تلقائيًا: ")) + auto_why_text(why);
    set_text(wl, t2.c_str());
    lv_obj_set_style_base_dir(wl, ar() ? LV_BASE_DIR_RTL : LV_BASE_DIR_LTR, 0);
    lv_obj_set_pos(wl, M, 275);
  }
  constexpr int BTW = 340, BTH = 80, BTY = H - SB - 20 - BTH;
  se_btn(c.page, mx(M, BTW), BTY, BTW, BTH, L("Brew", "تحضير"), ACCENT, 0x000000, cof_brew_cb, nullptr);
  se_btn(c.page, mx(W - M - BTW, BTW), BTY, BTW, BTH, L("Not now", "ليس الآن"), SEG_BG, TEXT, cof_later_cb, nullptr);
  lv_obj_move_foreground(c.page);
  return true;
}

// ---- screen saver and sleep hours, as Rev 3's approved screens (screens_rev3_v4 a39-a43) and rules (saver_tick):
//   - when idle: the clock (digital, with the day, or hands; one of six colours), the screen off, or nothing;
//   - the clock appears after 1-30 minutes without a touch and, if chosen, the screen goes off 15, 30 or 60 minutes
//     later; in the sleep hours the screen goes off a minute after the last touch;
//   - a touch wakes it (that touch does nothing else); never over a brew, an edit, typing or coffee time;
//   - the clock moves a little every minute so the pixels do not burn in.
const uint32_t CLOCK_COLORS[6] = {0xFFFFFF, 0xE6C3A0, 0x7CC4AE, 0x7887C8, 0xE4A3A4, 0xE2B25C};
const char *saver_name(int m) {  // what happens when idle
  static const char *en[] = {"Clock", "Screen off", "None"};
  static const char *a[] = {"الساعة", "إطفاء الشاشة", "بدون"};
  if (m < 0 || m > 2) m = 2;
  return ar() ? a[m] : en[m];
}
struct Saver {
  lv_obj_t *obj = nullptr, *box = nullptr, *time = nullptr, *time_m = nullptr, *date = nullptr, *face = nullptr,
           *dots[2] = {};
  int style = 0, shown_min = -1, shift = 0;
  uint32_t color = 0xFFFFFF;
  bool off = false, preview = false;
  uint32_t preview_until = 0;  // a screen-off preview comes back by itself (Rev 3: 3 s)
};
Saver g_sv;
lv_timer_t *g_sv_timer = nullptr;
int g_face_h = 0, g_face_m = 0;
uint32_t g_face_col = 0xFFFFFF;
void face_cb(lv_event_t *e) {  // the clock with hands: ring, twelve marks, two hands in the chosen colour
  lv_obj_t *o = (lv_obj_t *)lv_event_get_current_target(e);
  lv_layer_t *layer = lv_event_get_layer(e);
  lv_area_t a;
  lv_obj_get_coords(o, &a);
  const int cx = (a.x1 + a.x2) / 2, cy = (a.y1 + a.y2) / 2, r = (a.x2 - a.x1) / 2 - 4;
  lv_draw_arc_dsc_t ring;
  lv_draw_arc_dsc_init(&ring);
  ring.color = hex(SUB);
  ring.width = 4;
  ring.center.x = cx;
  ring.center.y = cy;
  ring.radius = (uint16_t)r;
  ring.start_angle = 0;
  ring.end_angle = 360;
  lv_draw_arc(layer, &ring);
  lv_draw_line_dsc_t l;
  lv_draw_line_dsc_init(&l);
  l.round_start = l.round_end = 1;
  auto line = [&](double ang, int r0, int r1, int w, uint32_t col) {
    const double s = std::sin(ang), c = -std::cos(ang);
    l.width = w;
    l.color = hex(col);
    l.p1.x = (lv_value_precise_t)(cx + r0 * s);
    l.p1.y = (lv_value_precise_t)(cy + r0 * c);
    l.p2.x = (lv_value_precise_t)(cx + r1 * s);
    l.p2.y = (lv_value_precise_t)(cy + r1 * c);
    lv_draw_line(layer, &l);
  };
  constexpr double kPi = 3.14159265358979;
  for (int k = 0; k < 12; ++k) line(k * kPi / 6, r - 22, r - 8, k % 3 ? 3 : 6, k % 3 ? DIM : g_face_col);
  line((g_face_h % 12 + g_face_m / 60.0) * kPi / 6, 0, r * 52 / 100, 9, g_face_col);
  line(g_face_m * kPi / 30, 0, r * 80 / 100, 5, g_face_col);
}
void saver_paint() {
  Saver &s = g_sv;
  if (!s.obj || s.off) return;
  int hh = -1, mm = -1, wd = 0, d = 0, mo = 0, y = 0;
  const bool t = g_ph && g_ph->now && g_ph->now(hh, mm, wd, d, mo, y);
  const int now_min = t ? hh * 60 + mm : -1;
  if (now_min == s.shown_min && s.shown_min >= 0) return;
  s.shown_min = now_min;
  s.shift = (s.shift + 1) % 5;  // a small move every minute against burn-in
  lv_obj_align(s.box, LV_ALIGN_CENTER, (s.shift - 2) * 10, (s.shift % 2 ? 8 : -8));
  if (s.face) {
    g_face_h = t ? hh : 0, g_face_m = t ? mm : 0, g_face_col = s.color;
    lv_obj_invalidate(s.face);
  }
  if (s.time) {  // the 120 px numerals hold digits only: hours, a drawn colon, minutes
    char a[4], b[4];
    snprintf(a, sizeof a, "%02d", t ? hh : 0);
    snprintf(b, sizeof b, "%02d", t ? mm : 0);
    lv_label_set_text(s.time, t ? a : "");
    lv_label_set_text(s.time_m, t ? b : "");
  }
  if (s.date) {
    char b[64];
    if (t) snprintf(b, sizeof b, "%s %d/%d", day_name(wd), d, mo);
    else b[0] = 0;
    set_text(s.date, b);
  }
}
void saver_hide() {
  Saver &s = g_sv;
  if (!s.obj) return;
  lv_obj_delete(s.obj);
  s = Saver();
  if (g_ph && g_ph->backlight) g_ph->backlight(100);
}
void saver_press_cb(lv_event_t *) {  // any touch wakes; the touch itself does nothing else
  lv_async_call([](void *) { saver_hide(); }, nullptr);
}
// state 1: the clock in `style` and `color`; state 2: the screen off.
bool saver_open(int state, int style, uint32_t color, bool preview) {
  if (!g_scr || state < 1 || state > 2) return false;
  saver_hide();
  Saver &s = g_sv;
  s.style = style, s.color = color, s.preview = preview;
  s.obj = plain(g_scr);
  lv_obj_set_size(s.obj, W, H);
  lv_obj_set_pos(s.obj, 0, 0);
  lv_obj_set_style_bg_color(s.obj, hex(0x000000), 0);
  lv_obj_set_style_bg_opa(s.obj, LV_OPA_COVER, 0);
  lv_obj_add_flag(s.obj, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(s.obj, saver_press_cb, LV_EVENT_PRESSED, nullptr);
  lv_obj_move_foreground(s.obj);
  if (state == 2) {
    s.off = true;
    if (preview) s.preview_until = lv_tick_get() + 3000;
    if (g_ph && g_ph->backlight) g_ph->backlight(0);
    return true;
  }
  s.box = plain(s.obj);
  lv_obj_set_size(s.box, 480, 360);
  if (style == 2) {
    s.face = plain(s.box);
    lv_obj_set_size(s.face, 320, 320);
    lv_obj_center(s.face);
    lv_obj_add_event_cb(s.face, face_cb, LV_EVENT_DRAW_MAIN_END, nullptr);
  } else {
    lv_obj_t *row = plain(s.box);
    lv_obj_set_size(row, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_base_dir(row, LV_BASE_DIR_LTR, 0);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, 10, 0);
    s.time = label(row, "", F::NumB120, hex(color));
    lv_obj_t *colon = plain(row);
    lv_obj_set_size(colon, 18, 90);
    for (int k = 0; k < 2; ++k) s.dots[k] = box(colon, 0, k ? 62 : 16, 18, 18, color, 9);
    s.time_m = label(row, "", F::NumB120, hex(color));
    lv_obj_align(row, LV_ALIGN_CENTER, 0, style == 1 ? -30 : 0);
    if (style == 1) {
      s.date = label(s.box, "", F::M26, hex(color));
      lv_obj_set_style_base_dir(s.date, ar() ? LV_BASE_DIR_RTL : LV_BASE_DIR_LTR, 0);
      lv_obj_align(s.date, LV_ALIGN_CENTER, 0, 70);
    }
  }
  saver_paint();
  return true;
}
bool in_window(int m, int from, int to) {
  if (from == to) return false;
  return from < to ? (m >= from && m < to) : (m >= from || m < to);
}
void saver_tick(lv_timer_t *) {
  if (!g_ph || !g_ph->saver_get) return;
  SaverCfg c;
  g_ph->saver_get(c);
  // never over a brew in progress, an edit, typing, a schedule form or coffee time
  const bool blocked = g_bw.page || g_ed.page || g_se.page || g_cof.page || keyboard_shown();
  if (blocked) {
    if (g_sv.obj && !g_sv.preview) saver_hide();
    return;
  }
  int hh = 0, mm = 0, wd, d, mo, y;
  const bool t = g_ph->now && g_ph->now(hh, mm, wd, d, mo, y);
  const bool quiet = c.quiet_on && t && in_window(hh * 60 + mm, c.from, c.to);
  const uint32_t idle = lv_display_get_inactive_time(nullptr), MIN = 60000;
  int want = 0;  // 0 nothing, 1 the clock, 2 the screen off
  if (quiet && idle >= MIN) want = 2;
  else if (c.mode == 1 && idle >= c.idle_min * MIN) want = 2;
  else if (c.mode == 0 && idle >= c.idle_min * MIN)
    want = c.off_after && idle >= (uint32_t)(c.idle_min + c.off_after) * MIN ? 2 : 1;
  Saver &s = g_sv;
  if (s.preview && s.off && s.preview_until && (int32_t)(lv_tick_get() - s.preview_until) >= 0) return saver_hide();
  if (s.preview) return;
  // only a touch takes the saver away, except when the sleep hours end
  if (want == 0) {
    if (s.obj && s.off && !quiet && idle >= MIN) saver_hide();
    return;
  }
  if (want == 1 && !s.obj) saver_open(1, c.style, CLOCK_COLORS[c.color % 6], false);
  else if (want == 2 && !s.off) saver_open(2, 0, 0, false);
  if (s.obj && !s.off) saver_paint();
}

// ---- Settings > Screen saver (a39): a row per choice, the title on the reading side
SaverCfg g_sc;
void sc_save() {
  if (g_ph && g_ph->saver_set) g_ph->saver_set(g_sc);
}
void build_set_saver();
void build_set_quiet();
void sv_set_cb(lv_event_t *e) {
  const int v = (int)(intptr_t)lv_event_get_user_data(e), what = v >> 8, val = v & 255;
  if (what == 0) g_sc.mode = (uint8_t)val;
  else if (what == 1) g_sc.idle_min = (uint8_t)val;
  else if (what == 2) g_sc.off_after = (uint8_t)val;
  else if (what == 3) g_sc.style = (uint8_t)val;
  else g_sc.color = (uint8_t)val;
  sc_save();
  lv_async_call([](void *) { build_set_saver(); }, nullptr);
}
void sv_preview_cb(lv_event_t *) {
  lv_async_call([](void *) {
    if (g_sc.mode == 1) saver_open(2, 0, 0, true);
    else saver_open(1, g_sc.style, CLOCK_COLORS[g_sc.color % 6], true);
  }, nullptr);
}
void sv_row(lv_obj_t *p, int y, const char *title, int what, const int *vals, const char *const *names, int n, int sel) {
  lv_obj_t *l = label(p, title, F::M22, hex(TEXT));
  lv_obj_set_width(l, 170);
  lv_obj_set_pos(l, mx(M, 170), y + 12);
  lv_obj_set_style_text_align(l, ar() ? LV_TEXT_ALIGN_RIGHT : LV_TEXT_ALIGN_LEFT, 0);
  const int X0 = M + 176, tw = W - M - X0, bw = (tw - (n - 1) * 6) / n;
  for (int k = 0; k < n; ++k) {
    const bool on = vals[k] == sel;
    lv_obj_t *b = se_btn(p, mx(X0 + k * (bw + 6), bw), y, bw, 56, names[k], on ? 0xFFFFFF : SEG_BG, on ? 0x000000 : TEXT,
                         sv_set_cb, (void *)(intptr_t)((what << 8) | vals[k]));
    lv_obj_set_style_text_font(lv_obj_get_child(b, 0), font(F::M22), 0);
  }
}
void build_set_saver() {
  if (g_ph && g_ph->saver_get) g_ph->saver_get(g_sc);
  lv_obj_t *p = set_frame(L("Screen saver", "شاشة التوقف"));
  lv_obj_t *pv = se_btn(p, mx(W - M - 130, 130), 2, 130, 44, L("Preview", "معاينة"), ACCENT, 0x000000, sv_preview_cb, nullptr);
  lv_obj_set_style_text_font(lv_obj_get_child(pv, 0), font(F::M22), 0);
  constexpr int Y = 52, S = 64;
  {
    static const int v[3] = {0, 1, 2};
    const char *n[3] = {saver_name(0), saver_name(1), saver_name(2)};
    sv_row(p, Y, L("When idle", "عند الخمول"), 0, v, n, 3, g_sc.mode);
  }
  if (g_sc.mode != 2) {
    static const int v[5] = {1, 2, 5, 10, 30};
    const char *n[5] = {L("1 min", "1 د"), L("2 min", "2 د"), L("5 min", "5 د"), L("10 min", "10 د"), L("30 min", "30 د")};
    sv_row(p, Y + S, L("Starts after", "تبدأ بعد"), 1, v, n, 5, g_sc.idle_min);
  }
  if (g_sc.mode == 0) {
    static const int v[4] = {0, 15, 30, 60};
    const char *n[4] = {L("Never", "أبدًا"), L("15 min", "15 د"), L("30 min", "30 د"), L("1 hour", "ساعة")};
    sv_row(p, Y + 2 * S, L("Then screen off", "ثم تطفأ بعد"), 2, v, n, 4, g_sc.off_after);
    static const int sv[3] = {0, 1, 2};
    const char *sn[3] = {L("Digital", "رقمية"), L("With day", "مع اليوم"), L("Hands", "بعقارب")};
    sv_row(p, Y + 3 * S, L("Clock style", "شكل الساعة"), 3, sv, sn, 3, g_sc.style);
    lv_obj_t *l = label(p, L("Clock color", "لون الساعة"), F::M22, hex(TEXT));
    lv_obj_set_width(l, 170);
    lv_obj_set_pos(l, mx(M, 170), Y + 4 * S + 12);
    lv_obj_set_style_text_align(l, ar() ? LV_TEXT_ALIGN_RIGHT : LV_TEXT_ALIGN_LEFT, 0);
    for (int k = 0; k < 6; ++k) {
      lv_obj_t *c = box(p, mx(M + 176 + k * 72, 60), Y + 4 * S, 60, 56, CLOCK_COLORS[k], 28);
      pressable(c, sv_set_cb, (void *)(intptr_t)((4 << 8) | k));
      if (k == g_sc.color) {
        lv_obj_set_style_border_color(c, hex(TEXT), 0);
        lv_obj_set_style_border_width(c, 4, 0);
      }
    }
  }
  lv_obj_t *n = label(p, L("The clock moves a little every minute so the pixels do not burn in.",
                           "تتحرك الساعة قليلًا كل دقيقة حتى لا تحترق البكسلات."), F::M20, hex(SUB));
  lv_obj_set_width(n, W - 2 * M);
  lv_obj_set_pos(n, M, Y + 5 * S - 2);
  lv_obj_set_style_base_dir(n, ar() ? LV_BASE_DIR_RTL : LV_BASE_DIR_LTR, 0);
  lv_obj_set_style_text_align(n, ar() ? LV_TEXT_ALIGN_RIGHT : LV_TEXT_ALIGN_LEFT, 0);
}

// ---- Settings > Screen sleep hours (a43): Off / On, then two cards with time wheels
lv_obj_t *g_q_roll[4] = {};  // from hour, from minute, to hour, to minute
void sq_roller_cb(lv_event_t *) {
  if (!g_q_roll[0]) return;
  g_sc.from = (uint16_t)(lv_roller_get_selected(g_q_roll[0]) * 60 + lv_roller_get_selected(g_q_roll[1]));
  g_sc.to = (uint16_t)(lv_roller_get_selected(g_q_roll[2]) * 60 + lv_roller_get_selected(g_q_roll[3]));
  sc_save();
}
void sq_toggle_cb(lv_event_t *e) {
  g_sc.quiet_on = (intptr_t)lv_event_get_user_data(e) == 1;
  sc_save();
  lv_async_call([](void *) { build_set_quiet(); }, nullptr);
}
lv_obj_t *wheel(lv_obj_t *parent, int n, int sel, int w, lv_event_cb_t cb) {  // as the schedule form's wheels
  lv_obj_t *r = se_roller(parent, n, sel);
  lv_obj_remove_event_cb(r, se_roller_cb);
  lv_obj_add_event_cb(r, cb, LV_EVENT_VALUE_CHANGED, nullptr);
  lv_obj_set_width(r, w);
  return r;
}
void build_set_quiet() {
  if (g_ph && g_ph->saver_get) g_ph->saver_get(g_sc);
  for (lv_obj_t *&r : g_q_roll) r = nullptr;
  lv_obj_t *p = set_frame(L("Screen sleep hours", "أوقات نوم الشاشة"));
  const int BW = (W - 2 * M - 8) / 2;
  se_btn(p, mx(M, BW), 52, BW, 58, L("Off", "متوقف"), !g_sc.quiet_on ? 0xFFFFFF : SEG_BG, !g_sc.quiet_on ? 0x000000 : TEXT,
         sq_toggle_cb, (void *)0);
  se_btn(p, mx(M + BW + 8, BW), 52, BW, 58, L("On", "يعمل"), g_sc.quiet_on ? 0xFFFFFF : SEG_BG, g_sc.quiet_on ? 0x000000 : TEXT,
         sq_toggle_cb, (void *)1);
  if (!g_sc.quiet_on) {
    set_line(L("Choose the hours the screen turns off by itself.", "اختر الساعات التي تنطفئ فيها الشاشة من نفسها."), F::M26, SUB, 150);
    return;
  }
  const int CW = (W - 2 * M - 16) / 2, Y = 122;
  const char *names[2] = {L("Turns off at", "تنطفئ الساعة"), L("Turns on at", "تعمل الساعة")};
  for (int k = 0; k < 2; ++k) {
    lv_obj_t *c = box(p, mx(M + k * (CW + 16), CW), Y, CW, 240, CARD, R_SM);
    lv_obj_align(label(c, names[k], F::B26, hex(TEXT)), LV_ALIGN_TOP_MID, 0, 6);
    lv_obj_t *r = plain(c);
    lv_obj_set_size(r, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(r, 6, 0);
    lv_obj_set_style_base_dir(r, LV_BASE_DIR_LTR, 0);
    const int mins = k == 0 ? g_sc.from : g_sc.to;
    g_q_roll[2 * k] = wheel(r, 24, mins / 60, 120, sq_roller_cb);
    label(r, ":", F::B32, hex(TEXT));
    g_q_roll[2 * k + 1] = wheel(r, 60, mins % 60, 120, sq_roller_cb);
    lv_obj_align(r, LV_ALIGN_BOTTOM_MID, 0, -12);
  }
  set_line(L("A touch wakes the screen for a minute.", "اللمس يوقظ الشاشة لمدة دقيقة."), F::M22, SUB, Y + 248);
}

bool plan_busy() { return g_se.page || g_se.detail || g_cof.page || g_sv.obj; }
std::string plan_value(int page) {
  char b[64];
  SaverCfg c;
  if (g_ph && g_ph->saver_get) g_ph->saver_get(c);
  if (page == SP_SAVER) {  // as Rev 3: "Clock after 5 min"
    if (c.mode == 2) return saver_name(2);
    snprintf(b, sizeof b, L("%s after %d min", "%s بعد %d د"), saver_name(c.mode), c.idle_min);
    return b;
  }
  if (!c.quiet_on) return L("Off", "متوقفة");
  return hhmm(c.from / 60, c.from % 60) + " - " + hhmm(c.to / 60, c.to % 60);
}
}  // namespace

// ---- public (B3)
void set_plan(const PlanHooks *hooks) { g_ph = hooks; }
void plan_changed() { plan_fill(false); }
bool coffee_time(uint32_t sid, const lib::Id &recipe, int auto_why) { return cof_open(sid, recipe, auto_why); }
bool sched_auto_toggle() { return auto_toggle(); }
void sched_set_auto(bool on) {
  if (!g_se.page) return;
  g_se.e.autorun = on;
  se_paint();
}
bool coffee_shown() { return g_cof.page != nullptr; }
bool coffee_brew() { return cof_brew(); }
void coffee_dismiss() { cof_close(); }
bool sched_new(int pos) {
  if (!g_ph) return false;
  SchedEdit e;
  if (pos >= 0 && g_lib && (size_t)pos < g_view.size()) e.recipe = g_lib->row((size_t)g_view[(size_t)pos]).id;
  se_open(e, true);
  return true;
}
bool sched_edit(uint32_t id) {
  SchedView v;
  if (!view_of(id, v)) return false;
  se_open(edit_of(v), v.ack_ok);
  return true;
}
bool sched_detail(uint32_t id) {
  sd_open(id);
  return g_se.detail != nullptr;
}
bool sched_detail_shown() { return g_se.detail != nullptr; }
bool sched_detail_action(int k) { return sd_action(k); }
void sched_cancel_answer(bool yes) { sd_answer(yes); }
bool sched_editor_shown() { return g_se.page != nullptr; }
void sched_set(int hh, int mm, int days, bool ready) {
  SchedEd &s = g_se;
  if (!s.page) return;
  lv_roller_set_selected(s.roll_h, (uint32_t)hh, LV_ANIM_OFF);
  lv_roller_set_selected(s.roll_m, (uint32_t)mm, LV_ANIM_OFF);
  s.e.days = (uint8_t)days, s.e.ready = ready;
  se_paint();
}
void sched_set_name(const char *utf8) {
  if (!g_se.page) return;
  se_kb(true);
  g_se.name.text.clear();
  g_se.name.cur = 0;
  field_insert(utf8 ? utf8 : "");
  se_kb(false);
}
void sched_minute_step(int dir) { se_minute(dir); }
bool sched_save_press() { return se_save(); }
void sched_close() {  // the schedule's page first: closing the editor would open it again
  sd_close();
  se_close();
}
bool sched_pick_begin() { return pick_open(); }
bool sched_picking() { return g_se.picking; }
bool sched_pick(int n) {
  SchedEd &s = g_se;
  if (!s.picking || n < 0 || n >= (int)s.pick_order.size()) return false;
  pick_take_idx(s.pick_order[(size_t)n]);
  return true;
}
bool saver_show(int mode) {  // -1 the saved choice; 0..2 the clock in that style; 3 the screen off
  SaverCfg c;
  if (g_ph && g_ph->saver_get) g_ph->saver_get(c);
  if (mode < 0) {
    if (c.mode == 2) return false;
    return c.mode == 1 ? saver_open(2, 0, 0, false) : saver_open(1, c.style, CLOCK_COLORS[c.color % 6], false);
  }
  if (mode == 3) return saver_open(2, 0, 0, false);
  return saver_open(1, mode, CLOCK_COLORS[c.color % 6], false);
}
bool saver_shown() { return g_sv.obj != nullptr; }
void saver_wake() { saver_hide(); }
