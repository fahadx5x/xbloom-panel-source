// B2 (N5a): Settings, after Rev 3's (UI_UX_SPEC.md "Navigation"): a tap on the machine name in the status bar opens a
// main list whose rows open their own pages. Included by ui.cpp (it shares the helpers there). A page is built when
// shown and deleted when left; only the values that change (Wi-Fi state, clock) are updated in place.
//
// The Wi-Fi password is typed into a masked field, handed to the network service once (Connect) and wiped; the UI keeps
// no copy. Nothing on these pages is logged.
namespace {
const SettingsHooks *g_sh = nullptr;
enum SetPage : int { SP_NONE = -1, SP_MAIN = 0, SP_WIFI = 1, SP_WIFI_PASS = 2, SP_UNUSED = 3, SP_SAVER = 4, SP_QUIET = 5, SP_ACCOUNT = 6, SP_HA = 7,
                     SP_HA_SET = 8, SP_UPDATE = 9, SP_MACHINE = 10 };
const MachineHooks *g_mch = nullptr;  // B02
void build_set_machine();
uint32_t mach_sig(const MachineView &v);
const char *mach_value();
const AccountHooks *g_ah = nullptr;  // B4
const UpdateHooks *g_uh = nullptr;   // B7
void build_set_update();
uint32_t upd_sig(const UpdateView &v);
uint32_t acc_sig(const AccountView &v);
void build_set_account();
// B3 pages (plan_pages.inc)
void build_set_saver();
void build_set_quiet();
bool plan_busy();
std::string plan_value(int page);
struct SetState {
  lv_obj_t *page = nullptr, *msg = nullptr, *v_wifi = nullptr, *v_clock = nullptr;
  lv_timer_t *timer = nullptr;
  int shown = SP_NONE;
  std::string pick;  // the network chosen on the password page
  Field pass, em;  // the Wi-Fi or account password; the account email (B4)
  Field host, port, user;  // unused in this build
  uint32_t sig = 0;
  std::vector<WifiNet> nets;
  std::vector<MachineSeen> macs;  // B02: the xBloom machines heard
  std::string shown_wifi, shown_clock;
};
SetState g_set;

void set_show(int p);
// The keyboard for a settings field (the Wi-Fi or account password, the account email); mode 0: English letters.
void field_kb(Field *f, bool on, int mode) {
  if (on) {
    if (!f->box) return;
    if (!g_kb) kb_build();
    if (g_ff != f && g_ff->caret &&
        (g_ff == &g_set.pass || g_ff == &g_set.em || g_ff == &g_set.host || g_ff == &g_set.port || g_ff == &g_set.user))
      lv_obj_add_flag(g_ff->caret, LV_OBJ_FLAG_HIDDEN);
    g_ff = f;
    g_kb_mode = mode;
    kb_apply();
    lv_obj_remove_flag(g_kb, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(g_kb);
    lv_obj_remove_flag(f->caret, LV_OBJ_FLAG_HIDDEN);
    if (!g_blink) g_blink = lv_timer_create(blink_cb, 500, nullptr);
    field_refresh();
  } else if (g_ff == f) {
    if (g_kb) lv_obj_add_flag(g_kb, LV_OBJ_FLAG_HIDDEN);
    if (f->caret) lv_obj_add_flag(f->caret, LV_OBJ_FLAG_HIDDEN);
    if (g_blink) lv_timer_delete(g_blink), g_blink = nullptr;
    g_ff = &g_f;
  }
}
void set_kb(bool on) {
  if (on) return field_kb(&g_set.pass, true, 0);  // passwords start on the English letters
  field_kb(&g_set.pass, false, 0);
  field_kb(&g_set.em, false, 0);
  field_kb(&g_set.host, false, 0);
  field_kb(&g_set.port, false, 0);
  field_kb(&g_set.user, false, 0);
}
void wipe_pass() {
  std::string &t = g_set.pass.text;
  for (char &c : t) c = 0;
  t.clear();
  t.shrink_to_fit();
  g_set.pass.cur = 0;
}
void set_close() {
  SetState &s = g_set;
  set_kb(false);
  wipe_pass();
  for (char &c : s.em.text) c = 0;
  if (s.timer) lv_timer_delete(s.timer);
  if (s.page) lv_obj_delete(s.page);
  s = SetState();
}
void set_back_async(void *) {
  if (g_set.shown == SP_WIFI_PASS) set_show(SP_WIFI);
  else if (g_set.shown != SP_MAIN) set_show(SP_MAIN);
  else set_close();
}
void set_back_cb(lv_event_t *) { lv_async_call(set_back_async, nullptr); }

// The page frame: back on the reading side's start, the title in the middle (as Rev 3).
lv_obj_t *set_frame(const char *title) {
  SetState &s = g_set;
  set_kb(false);
  if (!s.page) {
    s.page = plain(g_scr);
    lv_obj_set_pos(s.page, 0, SB);
    lv_obj_set_size(s.page, W, H - SB);
    lv_obj_add_flag(s.page, LV_OBJ_FLAG_CLICKABLE);  // taps never reach the page underneath
    lv_obj_set_style_bg_color(s.page, hex(BG), 0);
    lv_obj_set_style_bg_opa(s.page, LV_OPA_COVER, 0);
    lv_obj_set_style_base_dir(s.page, LV_BASE_DIR_LTR, 0);  // positions mirrored by mx()
  } else {
    lv_obj_clean(s.page);
  }
  s.pass = Field();
  s.em = Field();
  s.host = s.port = s.user = Field();
  s.msg = s.v_wifi = s.v_clock = nullptr;
  s.shown_wifi.clear();
  s.shown_clock.clear();
  lv_obj_t *bk = plain(s.page);
  lv_obj_set_size(bk, 60, 48);
  lv_obj_set_pos(bk, mx(M - 12, 60), 0);
  pressable(bk, set_back_cb, nullptr);
  lv_obj_t *arrow = lv_label_create(bk);
  lv_obj_set_style_text_font(arrow, &lv_font_montserrat_28, 0);
  lv_obj_set_style_text_color(arrow, hex(TEXT), 0);
  lv_label_set_text(arrow, ar() ? LV_SYMBOL_RIGHT : LV_SYMBOL_LEFT);
  lv_obj_center(arrow);
  lv_obj_align(label(s.page, title, F::B32, hex(TEXT)), LV_ALIGN_TOP_MID, 0, 4);
  return s.page;
}
// A line on the reading side of the page.
lv_obj_t *set_line(const char *t, F f, uint32_t col, int y) {
  lv_obj_t *l = label(g_set.page, t, f, hex(col));
  lv_obj_set_width(l, W - 2 * M);
  lv_obj_set_pos(l, M, y);
  lv_obj_set_style_base_dir(l, ar() ? LV_BASE_DIR_RTL : LV_BASE_DIR_LTR, 0);
  lv_obj_set_style_text_align(l, ar() ? LV_TEXT_ALIGN_RIGHT : LV_TEXT_ALIGN_LEFT, 0);
  return l;
}
lv_obj_t *set_button(lv_obj_t *parent, int x, int y, int w, int h, const char *t, uint32_t bg, uint32_t fg, lv_event_cb_t cb,
                     void *data) {
  lv_obj_t *b = box(parent, x, y, w, h, bg, R_SM);
  pressable(b, cb, data);
  lv_obj_center(label(b, t, F::B26, hex(fg)));
  return b;
}

// ---- main list
void set_row_cb(lv_event_t *e) {
  const int to = (int)(intptr_t)lv_event_get_user_data(e);
  lv_async_call([](void *p) { set_show((int)(intptr_t)p); }, (void *)(intptr_t)to);
}
// Title on the reading side, value on the far side, a chevron when the row opens a page.
lv_obj_t *set_row(lv_obj_t *list, const char *title, const char *value, int to, lv_obj_t **value_out = nullptr) {
  lv_obj_t *r = box(list, 0, 0, W - 2 * M, 60, CARD, R_SM);
  lv_obj_t *tl = label(r, title, F::B26, hex(TEXT));
  lv_obj_align(tl, ar() ? LV_ALIGN_RIGHT_MID : LV_ALIGN_LEFT_MID, ar() ? -16 : 16, 0);
  int inset = 16;
  if (to != SP_NONE) {
    pressable(r, set_row_cb, (void *)(intptr_t)to);
    lv_obj_t *ch = label(r, ar() ? LV_SYMBOL_LEFT : LV_SYMBOL_RIGHT, F::Sym20, hex(SUB));
    lv_obj_align(ch, ar() ? LV_ALIGN_LEFT_MID : LV_ALIGN_RIGHT_MID, ar() ? 16 : -16, 0);
    inset = 44;
  }
  lv_obj_t *v = label(r, value ? value : "", F::M22, hex(SUB));
  lv_obj_set_width(v, 400);
  lv_label_set_long_mode(v, LV_LABEL_LONG_MODE_DOTS);
  lv_obj_set_style_text_align(v, ar() ? LV_TEXT_ALIGN_LEFT : LV_TEXT_ALIGN_RIGHT, 0);
  lv_obj_align(v, ar() ? LV_ALIGN_LEFT_MID : LV_ALIGN_RIGHT_MID, ar() ? inset : -inset, 0);
  if (value_out) *value_out = v;
  return r;
}
const char *wifi_value(const NetView &v) {
  switch (v.state) {
    case 1: return L("Connecting...", "جارٍ الاتصال...");
    case 2: return v.ssid;
    case 3: return L("Connection lost", "انقطع الاتصال");
    case 4: return L("Could not connect", "تعذر الاتصال");
    default: return L("Not connected", "غير متصل");
  }
}
std::string clock_value(const NetView &v) {
  if (!v.time_ok || g_st.hh < 0) return L("Not set: needs Wi-Fi", "غير مضبوطة: تحتاج الواي فاي");
  char b[64];
  snprintf(b, sizeof b, "%s %02d:%02d", L("From the internet", "من الإنترنت"), g_st.hh, g_st.mm);
  return b;
}
void lang_async(void *) {
  const Lang l = ar() ? Lang::En : Lang::Ar;
  if (g_sh && g_sh->set_lang) g_sh->set_lang(l);
  build(l, g_st);  // a new screen: everything, this page too, is built again in the new language
  settings_open();
}
void lang_cb(lv_event_t *) { lv_async_call(lang_async, nullptr); }
void build_set_main() {
  lv_obj_t *p = set_frame(L("Settings", "الإعدادات"));
  lv_obj_t *lst = plain(p);
  lv_obj_set_pos(lst, M, 56);
  lv_obj_set_size(lst, W - 2 * M, H - SB - 56 - (g_sh && g_sh->simulated ? 34 : 0));
  lv_obj_add_flag(lst, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(lst, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(lst, LV_SCROLLBAR_MODE_OFF);
  lv_obj_set_flex_flow(lst, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(lst, 8, 0);
  lv_obj_set_style_pad_bottom(lst, 12, 0);
  NetView v;
  if (g_sh && g_sh->net) g_sh->net(v);
  const char *na = L("Not available yet", "غير متاح بعد");
  if (g_mch) {  // B02: the machine chosen for the manual pages (saved on the panel)
    lv_obj_t *mv;
    set_row(lst, L("Machine", "جهاز إكسبلوم"), mach_value(), SP_MACHINE, &mv);
    lv_obj_set_style_base_dir(mv, LV_BASE_DIR_LTR, 0);
  } else {
    set_row(lst, L("Machine", "جهاز إكسبلوم"), na, SP_NONE);
  }
  set_row(lst, L("Wi-Fi", "الواي فاي"), wifi_value(v), SP_WIFI, &g_set.v_wifi);
  g_set.shown_wifi = wifi_value(v);
  if (g_ah) {  // a30: the email, or "Sign in"
    AccountView av;
    g_ah->view(av);
    lv_obj_t *ev;
    set_row(lst, L("xBloom account", "حساب xBloom"), av.state == 1 ? av.email : L("Sign in", "تسجيل الدخول"), SP_ACCOUNT, &ev);
    if (av.state == 1) lv_obj_set_style_base_dir(ev, LV_BASE_DIR_LTR, 0);
  } else {
    set_row(lst, L("xBloom account", "حساب xBloom"), na, SP_NONE);
  }
  lv_obj_t *ver;
  set_row(lst, L("Software update", "تحديث البرنامج"), g_sh && g_sh->version ? g_sh->version : "", g_uh ? SP_UPDATE : SP_NONE,
          &ver);  // a30; the page: B7
  lv_obj_set_style_base_dir(ver, LV_BASE_DIR_LTR, 0);
  if (g_ph) {
    set_row(lst, L("Screen saver", "شاشة التوقف"), plan_value(SP_SAVER).c_str(), SP_SAVER);
    lv_obj_t *qv;
    set_row(lst, L("Screen sleep hours", "أوقات نوم الشاشة"), plan_value(SP_QUIET).c_str(), SP_QUIET, &qv);
    lv_obj_set_style_base_dir(qv, LV_BASE_DIR_LTR, 0);
  }
  lv_obj_t *lr = set_row(lst, L("Language", "اللغة"), nullptr, SP_NONE);
  lv_obj_t *lb = box(lr, 0, 0, 150, 46, SEG_BG, 23);
  pressable(lb, lang_cb, nullptr);
  lv_obj_center(label(lb, ar() ? "English" : "عربي", F::M22, hex(TEXT)));
  lv_obj_align(lb, ar() ? LV_ALIGN_LEFT_MID : LV_ALIGN_RIGHT_MID, ar() ? 8 : -8, 0);
  if (g_lib) {
    lv_obj_t *dv;
    set_row(lst, L("Data", "البيانات"), g_data_label ? g_data_label : g_badge, SP_NONE, &dv);
    lv_obj_set_style_base_dir(dv, LV_BASE_DIR_LTR, 0);
    lv_obj_set_style_text_color(dv, hex(AMBER), 0);
  }
}

// ---- Wi-Fi: the network in use (Disconnect forgets it), then the networks found
const char *wifi_line(const NetView &v) {
  if (v.state == 1) return L("Connecting...", "جارٍ الاتصال...");
  if (v.state == 3) return L("Connection lost. Trying again...", "انقطع الاتصال. تجري إعادة المحاولة...");
  if (v.state == 4)
    return v.fail == 1   ? L("Could not connect. Check the password.", "تعذر الاتصال. تحقق من كلمة المرور.")
           : v.fail == 2 ? L("Could not connect: network not found.", "تعذر الاتصال: لم يُعثر على الشبكة.")
                         : L("Could not connect.", "تعذر الاتصال.");
  if (v.state == 2 && v.internet == 2) return L("Connected, but the internet does not answer.", "متصل بالشبكة، لكن الإنترنت لا يستجيب.");
  if (v.state == 2 && v.internet == 0) return L("Connected. Checking the internet...", "متصل. جارٍ التحقق من الإنترنت...");
  if (v.state == 2 && !v.saved && !v.nvs_ok) return L("Connected for this session only (not saved).", "متصل لهذه الجلسة فقط (لم تُحفظ).");
  return "";
}
uint32_t wifi_sig(const NetView &v) {
  uint32_t h = 2166136261u;
  auto mix = [&](uint32_t x) { h = (h ^ x) * 16777619u; };
  mix(v.state), mix(v.fail), mix(v.saved), mix(v.scanning), mix(v.nvs_ok), mix(v.internet), mix((uint32_t)g_set.nets.size());
  for (const char *c = v.ssid; *c; ++c) mix((uint8_t)*c);
  return h;
}
void wifi_forget_cb(lv_event_t *) {
  if (g_sh && g_sh->forget) g_sh->forget();
  lv_async_call([](void *) { set_show(SP_WIFI); }, nullptr);
}
void wifi_scan_cb(lv_event_t *) {
  if (g_sh && g_sh->scan) g_sh->scan();
  lv_async_call([](void *) { set_show(SP_WIFI); }, nullptr);
}
void wifi_net_cb(lv_event_t *e) {
  const int i = (int)(intptr_t)lv_event_get_user_data(e);
  if (i < 0 || i >= (int)g_set.nets.size()) return;
  g_set.pick = g_set.nets[(size_t)i].ssid;
  if (g_set.nets[(size_t)i].open) {  // an open network needs no password
    if (g_sh && g_sh->join) g_sh->join(g_set.pick.c_str(), "");
    lv_async_call([](void *) { set_show(SP_WIFI); }, nullptr);
  } else {
    lv_async_call([](void *) { set_show(SP_WIFI_PASS); }, nullptr);
  }
}
lv_obj_t *ltr_name(lv_obj_t *parent, const char *t, uint32_t col, int w) {  // network names keep their own order
  lv_obj_t *n = label(parent, t, F::B26, hex(col));
  lv_obj_set_width(n, w);
  lv_label_set_long_mode(n, LV_LABEL_LONG_MODE_DOTS);
  lv_obj_set_style_base_dir(n, has_rtl(t) ? LV_BASE_DIR_RTL : LV_BASE_DIR_LTR, 0);
  lv_obj_set_style_text_align(n, ar() ? LV_TEXT_ALIGN_RIGHT : LV_TEXT_ALIGN_LEFT, 0);
  lv_obj_align(n, ar() ? LV_ALIGN_RIGHT_MID : LV_ALIGN_LEFT_MID, ar() ? -16 : 16, 0);
  return n;
}
void build_set_wifi() {
  lv_obj_t *p = set_frame(L("Wi-Fi", "الواي فاي"));
  set_button(p, mx(W - M - 132, 132), 0, 132, 44, L("Refresh", "تحديث"), SEG_BG, TEXT, wifi_scan_cb, nullptr);
  NetView v;
  if (g_sh && g_sh->net) g_sh->net(v);
  int y = 56;
  const char *line = wifi_line(v);
  if (*line) {
    g_set.msg = set_line(line, F::M22, v.state == 1 ? ACCENT : AMBER, y);
    y += 40;
  }
  const bool current = v.ssid[0] && v.state != 4;
  if (current) {
    lv_obj_t *r = box(p, M, y, W - 2 * M, 60, CARD, R_SM);
    ltr_name(r, v.ssid, v.state == 2 ? GREEN : AMBER, W - 2 * M - 230);
    lv_obj_t *dis = set_button(r, 0, 0, 190, 46, L("Disconnect", "قطع الاتصال"), SEG_BG, TEXT, wifi_forget_cb, nullptr);
    lv_obj_align(dis, ar() ? LV_ALIGN_LEFT_MID : LV_ALIGN_RIGHT_MID, ar() ? 8 : -8, 0);
    y += 68;
  }
  if (v.scanning) {
    set_line(L("Looking for networks...", "جارٍ البحث عن الشبكات..."), F::M22, SUB, y);
    y += 40;
  } else if (g_set.nets.empty()) {
    set_line(L("No networks found. Tap Refresh.", "لم يُعثر على شبكات. اضغط تحديث."), F::M22, SUB, y);
    y += 40;
  }
  lv_obj_t *lst = plain(p);
  lv_obj_set_pos(lst, M, y);
  lv_obj_set_size(lst, W - 2 * M, H - SB - y - (g_sh && g_sh->simulated ? 34 : 0));
  lv_obj_add_flag(lst, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(lst, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(lst, LV_SCROLLBAR_MODE_OFF);
  lv_obj_set_flex_flow(lst, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(lst, 8, 0);
  for (size_t k = 0; k < g_set.nets.size(); ++k) {
    const WifiNet &n = g_set.nets[k];
    if (current && !strcmp(n.ssid, v.ssid)) continue;
    lv_obj_t *r = box(lst, 0, 0, W - 2 * M, 60, CARD, R_SM);
    pressable(r, wifi_net_cb, (void *)(intptr_t)k);
    ltr_name(r, n.ssid, TEXT, W - 2 * M - 120);
    const uint32_t col = n.rssi > -60 ? TEXT : n.rssi > -75 ? SUB : DIM;  // signal strength
    lv_obj_t *ic = label(r, LV_SYMBOL_WIFI, F::Sym20, hex(col));
    lv_obj_align(ic, ar() ? LV_ALIGN_LEFT_MID : LV_ALIGN_RIGHT_MID, ar() ? 16 : -16, 0);
  }
  g_set.sig = wifi_sig(v);
}

// ---- B02: Settings > Machine, a31's layout. The machine in use (Forget), then the xBloom machines heard by a passive
// scan (the panel sends nothing while listening). A tap chooses one for the manual pages; the choice is saved.
const char *mach_value() {
  static char b[48];
  MachineView v;
  g_mch->view(v);
  if (!v.chosen) return L("Not chosen", "غير محدد");
  snprintf(b, sizeof b, "%s", v.name[0] ? v.name : v.addr);
  return b;
}
uint32_t mach_sig(const MachineView &v) {
  uint32_t h = 2166136261u;
  auto mix = [&](uint32_t x) { h = (h ^ x) * 16777619u; };
  mix(v.chosen), mix(v.scanning), mix(v.scan_failed), mix(v.real), mix((uint32_t)g_set.macs.size());
  mix((uint32_t)(g_st.bt + 1));  // the link's words follow the status bar
  for (const char *c = v.addr; *c; ++c) mix((uint8_t)*c);
  for (const MachineSeen &m : g_set.macs)
    for (const char *c = m.addr; *c; ++c) mix((uint8_t)*c);
  return h;
}
void mach_scan_cb(lv_event_t *) {
  if (g_mch) g_mch->scan();
  lv_async_call([](void *) { set_show(SP_MACHINE); }, nullptr);
}
void mach_forget_cb(lv_event_t *) {
  if (g_mch) g_mch->forget();
  lv_async_call([](void *) { set_show(SP_MACHINE); }, nullptr);
}
void mach_pick_cb(lv_event_t *e) {
  const int i = (int)(intptr_t)lv_event_get_user_data(e);
  if (g_mch) g_mch->pick(i);
  lv_async_call([](void *) { set_show(SP_MACHINE); }, nullptr);
}
void build_set_machine() {
  lv_obj_t *p = set_frame(L("Machine", "جهاز إكسبلوم"));
  set_button(p, mx(W - M - 132, 132), 0, 132, 44, L("Refresh", "تحديث"), SEG_BG, TEXT, mach_scan_cb, nullptr);
  MachineView v;
  g_mch->view(v);
  int y = 56;
  if (v.chosen) {
    lv_obj_t *r = box(p, M, y, W - 2 * M, 60, CARD, R_SM);
    char t[52];
    snprintf(t, sizeof t, "%s  %s", v.name[0] ? v.name : "xBloom", v.addr);
    ltr_name(r, t, GREEN, W - 2 * M - 230);
    lv_obj_t *f = set_button(r, 0, 0, 190, 46, L("Forget", "إلغاء الاختيار"), SEG_BG, TEXT, mach_forget_cb, nullptr);
    lv_obj_align(f, ar() ? LV_ALIGN_LEFT_MID : LV_ALIGN_RIGHT_MID, ar() ? 8 : -8, 0);
    y += 68;
    if (g_st.bt >= 0) {  // the link's state, as the status bar says it
      std::string s = std::string(L("Bluetooth: ", "البلوتوث: ")) + bt_text(g_st.bt);
      set_line(s.c_str(), F::M20, bt_color(g_st.bt), y);
      y += 32;
    }
    if (g_st.bt == 1) {  // closed as usual: say so (the owner, 2026-11-27)
      lv_obj_t *d = set_line(L("The machine is saved. Bluetooth connects automatically when needed and disconnects "
                               "after the operation.",
                               "الماكينة محفوظة. يتم الاتصال بها تلقائيًا عند الحاجة، ثم يُغلق الاتصال بعد انتهاء العملية."),
                             F::M20, SUB, y);
      lv_obj_update_layout(d);
      y += lv_obj_get_height(d) + 10;
    } else {
      set_line(L("Saved on the panel.", "محفوظ في الشاشة."), F::M20, SUB, y);
      y += 34;
    }
  }
  if (v.scanning) {
    set_line(L("Looking for the machine...", "جارٍ البحث عن الماكينة..."), F::M22, SUB, y);
    y += 40;
  } else if (v.scan_failed) {
    set_line(L("Bluetooth could not start. Tap Refresh.", "تعذر تشغيل البلوتوث. اضغط تحديث."), F::M22, AMBER, y);
    y += 40;
  } else if (g_set.macs.empty() && !v.chosen) {
    set_line(L("No xBloom machine found. Tap Refresh.", "لم يُعثر على ماكينة xBloom. اضغط تحديث."), F::M22, SUB, y);
    y += 40;
  }
  lv_obj_t *lst = plain(p);
  lv_obj_set_pos(lst, M, y);
  lv_obj_set_size(lst, W - 2 * M, H - SB - y - (g_sh && g_sh->simulated ? 34 : 0));
  lv_obj_add_flag(lst, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(lst, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(lst, LV_SCROLLBAR_MODE_OFF);
  lv_obj_set_flex_flow(lst, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(lst, 8, 0);
  for (size_t k = 0; k < g_set.macs.size(); ++k) {
    const MachineSeen &m = g_set.macs[k];
    if (v.chosen && !strcmp(m.addr, v.addr)) continue;
    lv_obj_t *r = box(lst, 0, 0, W - 2 * M, 60, CARD, R_SM);
    pressable(r, mach_pick_cb, (void *)(intptr_t)k);
    char t[52];
    snprintf(t, sizeof t, "%s  %s", m.name, m.addr);
    ltr_name(r, t, TEXT, W - 2 * M - 120);
    const uint32_t col = m.rssi > -60 ? TEXT : m.rssi > -75 ? SUB : DIM;  // signal strength
    lv_obj_t *ic = label(r, LV_SYMBOL_BLUETOOTH, F::Sym20, hex(col));
    lv_obj_align(ic, ar() ? LV_ALIGN_LEFT_MID : LV_ALIGN_RIGHT_MID, ar() ? 16 : -16, 0);
  }
  g_set.sig = mach_sig(v);
}

// ---- the password for the chosen network; the keyboard covers the bottom
bool set_connect() {
  Field &f = g_set.pass;
  if (g_set.shown != SP_WIFI_PASS || !g_sh || !g_sh->join) return false;
  const size_t n = f.text.size();
  if (n > 0 && n < 8) {
    if (g_set.msg) set_text(g_set.msg, L("The password needs at least 8 characters.", "كلمة المرور 8 أحرف على الأقل."));
    return false;
  }
  const bool ok = g_sh->join(g_set.pick.c_str(), f.text.c_str());
  wipe_pass();
  lv_async_call([](void *) { set_show(SP_WIFI); }, nullptr);
  return ok;
}
void set_connect_ok() { set_connect(); }
void set_connect_cb(lv_event_t *) { set_connect(); }
void pass_tap_cb(lv_event_t *) { set_kb(true); }
void build_set_pass() {
  lv_obj_t *p = set_frame(L("Wi-Fi", "الواي فاي"));
  lv_obj_t *nl = label(p, g_set.pick.c_str(), F::B26, hex(TEXT));
  lv_obj_set_width(nl, W - 2 * M);
  lv_obj_set_pos(nl, M, 52);
  lv_obj_set_style_base_dir(nl, LV_BASE_DIR_LTR, 0);
  lv_obj_set_style_text_align(nl, ar() ? LV_TEXT_ALIGN_RIGHT : LV_TEXT_ALIGN_LEFT, 0);
  g_set.msg = set_line("", F::M20, AMBER, 84);
  Field &f = g_set.pass;
  f = Field();
  f.mask = true;
  f.max = 64;
  f.on_ok = set_connect_ok;
  kb_prepare();
  field_make(f, p, M, 112, W - 2 * M, L("Network password", "كلمة مرور الشبكة"), pass_tap_cb);
  const int bw = (W - 2 * M - 12) / 2;
  set_button(p, mx(M, bw), 172, bw, 52, L("Back", "رجوع"), SEG_BG, TEXT, set_back_cb, nullptr);
  set_button(p, mx(M + bw + 12, bw), 172, bw, 52, L("Connect", "اتصال"), ACCENT, 0x000000, set_connect_cb, nullptr);
  set_kb(true);
}

void set_timer_cb(lv_timer_t *) {
  SetState &s = g_set;
  if (!s.page || !g_sh || !g_sh->net) return;
  NetView v;
  g_sh->net(v);
  if (s.shown == SP_MAIN) {
    const char *w = wifi_value(v);
    if (s.v_wifi && s.shown_wifi != w) set_text(s.v_wifi, w), s.shown_wifi = w;
    const std::string c = clock_value(v);
    if (s.v_clock && s.shown_clock != c) set_text(s.v_clock, c.c_str()), s.shown_clock = c;
  } else if (s.shown == SP_ACCOUNT && g_ah && g_ah->view) {  // rebuilt only when something shown changes
    AccountView av;
    g_ah->view(av);
    if (acc_sig(av) != s.sig) build_set_account();
  } else if (s.shown == SP_UPDATE && g_uh) {
    UpdateView uv;
    g_uh->view(uv);
    if (upd_sig(uv) != s.sig) build_set_update();
  } else if (s.shown == SP_MACHINE && g_mch) {
    MachineView mv;
    g_mch->view(mv);
    MachineSeen buf[8];
    const int n = g_mch->results(buf, 8);
    if (n >= 0) s.macs.assign(buf, buf + n);
    if (mach_sig(mv) != s.sig) build_set_machine();
  } else if (s.shown == SP_WIFI) {
    if (!v.scanning && g_sh->scan_results) {
      WifiNet buf[24];
      const int n = g_sh->scan_results(buf, 24);
      if (n >= 0) s.nets.assign(buf, buf + n);
    }
    if (wifi_sig(v) != s.sig) build_set_wifi();
  }
}

void set_show(int p) {
  if (!g_sh || !g_scr) return;
  SetState &s = g_set;
  const int was = s.shown;
  s.shown = p;
  if (p == SP_WIFI && was == SP_MAIN && g_sh->scan) g_sh->scan();  // a fresh list each time the page is opened
  if (p == SP_MACHINE && was == SP_MAIN && g_mch) {
    MachineView mv;
    g_mch->view(mv);
    if (!mv.chosen) g_mch->scan();  // listens only (passive): nothing is sent to any device
  }
  if (p == SP_MAIN) build_set_main();
  else if (p == SP_WIFI) build_set_wifi();
  else if (p == SP_WIFI_PASS) build_set_pass();
  else if (p == SP_SAVER) build_set_saver();
  else if (p == SP_QUIET) build_set_quiet();
  else if (p == SP_ACCOUNT) build_set_account();
  else if (p == SP_UPDATE) build_set_update();
  else if (p == SP_MACHINE) build_set_machine();
  lv_obj_move_foreground(s.page);
  if (g_kb && (g_ff == &s.pass || g_ff == &s.host)) lv_obj_move_foreground(g_kb);
  if (!s.timer) s.timer = lv_timer_create(set_timer_cb, 500, nullptr);
}
void sb_dev_cb(lv_event_t *) {
  if (g_bw.page || g_ed.page || g_set.page || plan_busy()) return;  // not over a brew or an edit in progress
  lv_async_call([](void *) { settings_open(); }, nullptr);
}

// ---- B4: the xBloom account, as Rev 3's a32 (signed in) and a33/a34 (sign in). The password goes to the account
// service once and is wiped here; nothing on these pages is logged.
uint32_t acc_sig(const AccountView &v) {
  uint32_t h = 2166136261u;
  auto mix = [&](uint32_t x) { h = (h ^ x) * 16777619u; };
  mix(v.state), mix(v.busy), mix(v.waiting_brew), mix(v.created), mix(v.shared), mix(v.conflicts);
  mix(v.preview), mix((uint32_t)v.pv_receive), mix((uint32_t)v.pv_send);
  mix(v.err_kind);
  for (const char *c = v.last_sync; *c; ++c) mix((uint8_t)*c);
  return h;
}
const char *acc_err(int k) {
  switch (k) {
    case 1: return L("No connection to the xBloom server. Check the Wi-Fi.", "لا اتصال بخادم xBloom. تحقق من Wi-Fi.");
    case 2: return L("Wrong email or password.", "البريد الإلكتروني أو كلمة المرور غير صحيحة.");
    case 3: return L("The session expired. Sign in again.", "انتهت الجلسة. سجّل الدخول من جديد.");
    case 4: return L("The sync did not finish. It will try again.", "لم تكتمل المزامنة. ستُعاد المحاولة.");
    default: return "";
  }
}
std::string g_acc_em;  // the email typed last (not secret): kept in the field after a refused sign-in
void acc_sign_in() {
  SetState &s = g_set;
  if (!g_ah || !g_ah->sign_in) return;
  set_kb(false);
  g_acc_em = s.em.text;
  const bool ok = !s.em.text.empty() && !s.pass.text.empty() && g_ah->sign_in(s.em.text.c_str(), s.pass.text.c_str());
  wipe_pass();
  if (!ok && s.msg) {
    set_text(s.msg, L("Enter the email and the password.", "أدخل البريد الإلكتروني وكلمة المرور."));
    lv_obj_set_style_text_color(s.msg, hex(AMBER), 0);
  }
}
void acc_sign_in_cb(lv_event_t *) {
  lv_async_call([](void *) { acc_sign_in(); }, nullptr);
}
void acc_em_ok() { field_kb(&g_set.pass, true, 0); }  // OK on the email moves to the password
void acc_pass_ok() { acc_sign_in(); }
void acc_em_tap(lv_event_t *) { field_kb(&g_set.em, true, 0); }
void acc_pass_tap(lv_event_t *) { field_kb(&g_set.pass, true, 0); }
void acc_sync_cb(lv_event_t *) {
  if (g_ah && g_ah->sync) g_ah->sync();
}
void acc_out_cb(lv_event_t *) {
  if (g_ah && g_ah->sign_out) g_ah->sign_out();
}
void build_set_account() {
  SetState &s = g_set;
  AccountView v;
  if (g_ah && g_ah->view) g_ah->view(v);
  lv_obj_t *p = set_frame(L("xBloom account", "حساب xBloom"));
  s.sig = acc_sig(v);
  char b[320];
  if (v.state == 1) {  // a32
    lv_obj_t *e = set_line(v.email, F::B32, TEXT, 60);
    lv_obj_set_style_base_dir(e, LV_BASE_DIR_LTR, 0);
    snprintf(b, sizeof b, L("%d created   |   %d shared", "%d أنشأتها   |   %d مشاركة"), v.created, v.shared);
    set_line(b, F::M26, SUB, 108);
    snprintf(b, sizeof b, "%s%s", L("Last sync: ", "آخر مزامنة: "),
             v.busy ? L("syncing...", "جارية...") : v.last_sync[0] ? v.last_sync : L("not yet", "لم تتم بعد"));
    set_line(b, F::M22, SUB, 154);
    const int bw = (W - 2 * M - 12) / 2;
    set_button(p, mx(M, bw), 220, bw, 84, L("Sync now", "مزامنة الآن"), v.busy ? 0x8A7A68 : ACCENT, 0x000000,
               acc_sync_cb, nullptr);
    set_button(p, mx(M + bw + 12, bw), 220, bw, 84, L("Sign out", "تسجيل الخروج"), SEG_BG, 0xFF7B72, acc_out_cb, nullptr);
    std::string note;
    if (v.preview) {
      snprintf(b, sizeof b,
               L("First sync: %d to receive, %d to send (%d test recipes stay on the panel). Tap Sync now to go ahead.",
                 "أول مزامنة: %d وصفة ستُستقبل، و%d ستُرسل (%d وصفة اختبار تبقى في الشاشة). اضغط «مزامنة الآن» للمتابعة."),
               v.pv_receive, v.pv_send, v.pv_test);
      note = b;
    } else if (v.waiting_brew) note = L("The sync waits until the brew is over.", "تنتظر المزامنة انتهاء التحضير.");
    else if (v.conflicts) {
      snprintf(b, sizeof b, L("%d recipes changed on both sides: both copies kept.", "%d وصفات تغيرت في الجهتين: احتُفظ بالنسختين."), v.conflicts);
      note = b;
    } else if (v.err_kind) note = acc_err(v.err_kind);
    if (!note.empty()) s.msg = set_line(note.c_str(), F::M22, AMBER, 318);
    return;
  }
  // a33 / a34: sign in
  s.em = Field();
  s.em.max = 95;
  s.em.on_ok = acc_em_ok;
  field_make(s.em, p, M, 52, W - 2 * M, L("Email", "البريد الإلكتروني"), acc_em_tap);
  if (v.email[0] || !g_acc_em.empty()) {  // an expired session, or a refused sign-in, keeps the email
    s.em.text = v.email[0] ? v.email : g_acc_em;
    s.em.cur = s.em.text.size();
    Field *keep = g_ff;
    g_ff = &s.em;
    field_refresh();
    g_ff = keep;
  }
  lv_obj_add_flag(s.em.caret, LV_OBJ_FLAG_HIDDEN);
  s.pass = Field();
  s.pass.mask = true;
  s.pass.max = 95;
  s.pass.on_ok = acc_pass_ok;
  field_make(s.pass, p, M, 108, W - 2 * M, L("Password", "كلمة المرور"), acc_pass_tap);
  lv_obj_add_flag(s.pass.caret, LV_OBJ_FLAG_HIDDEN);
  set_button(p, M, 164, W - 2 * M, 60, L("Sign in", "تسجيل الدخول"), v.busy ? 0x8A7A68 : ACCENT, 0x000000, acc_sign_in_cb, nullptr);
  const char *note = v.busy ? L("Signing in...", "جارٍ تسجيل الدخول...")
                     : v.err_kind ? acc_err(v.err_kind)
                     : v.state == 2 ? acc_err(3)
                                    : L("Your recipes and the shared ones sync after you sign in.", "تتزامن وصفاتك والوصفات المشاركة بعد تسجيل الدخول.");
  s.msg = set_line(note, F::M22, v.err_kind || v.state == 2 ? AMBER : SUB, 240);
}


// ---- B7: software update, as Rev 3's a37 (current version, Check) and a38 (a version found, Install)
uint32_t upd_sig(const UpdateView &v) {
  uint32_t h = 2166136261u;
  auto mix = [&](uint32_t x) { h = (h ^ x) * 16777619u; };
  mix(v.phase), mix(v.err), mix(v.progress / 5);
  for (const char *c = v.next; *c; ++c) mix((uint8_t)*c);
  return h;
}
const char *upd_err(int k) {
  switch (k) {
    case 1: return L("No Wi-Fi connection.", "لا يوجد اتصال Wi-Fi.");
    case 2: return L("No release has been published yet.", "لم يُنشر أي إصدار بعد.");
    case 3: return L("The release server could not be read. Try again later.", "تعذرت قراءة خادم الإصدارات. حاول لاحقًا.");
    case 4: return L("A brew is running: update after it.", "يوجد تحضير جارٍ: حدّث بعد انتهائه.");
    case 5: return L("Not enough memory now. Try again shortly.", "الذاكرة لا تكفي الآن. حاول بعد قليل.");
    case 6: return L("The download did not pass its checks. Nothing was changed.", "لم يجتز التنزيل فحوصه. لم يتغير شيء.");
    case 7: return L("The update could not be written. Nothing was changed.", "تعذرت كتابة التحديث. لم يتغير شيء.");
    case 8: return L("This release is not for this panel.", "هذا الإصدار ليس لهذه الشاشة.");
    default: return "";
  }
}
void upd_check_cb(lv_event_t *) {
  if (g_uh) g_uh->check();
  lv_async_call([](void *) { build_set_update(); }, nullptr);
}
void upd_install_cb(lv_event_t *) {
  if (g_uh) g_uh->install();
  lv_async_call([](void *) { build_set_update(); }, nullptr);
}
void build_set_update() {
  SetState &s = g_set;
  UpdateView v;
  if (g_uh) g_uh->view(v);
  lv_obj_t *p = set_frame(L("Software update", "تحديث البرنامج"));
  s.sig = upd_sig(v);
  char b[160];
  snprintf(b, sizeof b, "%s%s", L("Current version: ", "الإصدار الحالي: "), v.now);
  set_line(b, F::M26, SUB, 52);
  const bool found = v.phase == 3 || v.phase == 4 || v.phase == 5;
  if (found) {  // a38
    snprintf(b, sizeof b, L("Version %s available", "الإصدار %s متوفر"), v.next);
    set_line(b, F::B32, TEXT, 100);
  }
  const char *note = "";
  uint32_t col = SUB;
  char pct[96];
  switch (v.phase) {
    case 1: note = L("Checking...", "جارٍ البحث عن تحديث..."), col = ACCENT; break;
    case 2: note = L("You have the latest version.", "لديك أحدث إصدار."), col = GREEN; break;
    case 4:
      snprintf(pct, sizeof pct, L("Installing... %d%%  Keep the panel on.", "جارٍ التثبيت... %d%%  أبقِ الشاشة موصولة."), v.progress);
      note = pct, col = ACCENT;
      break;
    case 5: note = L("Installed. Restarting...", "اكتمل التثبيت. تُعاد التشغيل..."), col = GREEN; break;
    case 6: note = upd_err(v.err), col = AMBER; break;
    default: break;
  }
  if (*note) s.msg = set_line(note, F::M22, col, found ? 150 : 104);
  if (v.phase == 4) {  // progress
    lv_obj_t *bar = box(p, M, 192, W - 2 * M, 10, SEG_BG, 5);
    lv_obj_t *fill = box(bar, 0, 0, (W - 2 * M) * (v.progress < 0 ? 0 : v.progress > 100 ? 100 : v.progress) / 100, 10, ACCENT, 5);
    if (ar()) lv_obj_align(fill, LV_ALIGN_RIGHT_MID, 0, 0);
  }
  if (v.phase == 1 || v.phase == 4 || v.phase == 5) return;  // working: no button
  if (v.phase == 3)
    set_button(p, M, 220, W - 2 * M, 84, L("Install", "تثبيت"), ACCENT, 0x000000, upd_install_cb, nullptr);
  else
    set_button(p, M, 220, W - 2 * M, 84, L("Check for update", "البحث عن تحديث"), ACCENT, 0x000000, upd_check_cb, nullptr);
}
}  // namespace

void set_settings(const SettingsHooks *hooks) { g_sh = hooks; }
void set_account(const AccountHooks *hooks) { g_ah = hooks; }
void set_update(const UpdateHooks *hooks) { g_uh = hooks; }
bool update_press(int k) {
  if (!g_uh || g_set.shown != SP_UPDATE) return false;
  const bool ok = k == 0 ? g_uh->check() : g_uh->install();
  build_set_update();
  return ok;
}
bool account_sign_in_press(const char *email, const char *pass) {
  if (g_set.shown != SP_ACCOUNT || !g_set.em.box) return false;
  g_set.em.text = email ? email : "";
  g_set.pass.text = pass ? pass : "";
  acc_sign_in();
  return true;
}
bool settings_open() {
  if (!g_sh || !g_scr) return false;
  if (g_searching && g_kb) kb_show(false);
  set_show(SP_MAIN);
  return true;
}
bool settings_page(int p) {
  if (!g_sh || p < SP_MAIN || p > SP_MACHINE || p == SP_WIFI_PASS || p == SP_UNUSED ||  // page 3: unused
      (p >= SP_SAVER && p <= SP_QUIET && !g_ph) ||
      p == SP_HA || p == SP_HA_SET ||  // not in this build
      (p == SP_ACCOUNT && !g_ah) || (p == SP_UPDATE && !g_uh) ||
      (p == SP_MACHINE && !g_mch))
    return false;
  set_show(p);
  return true;
}
int settings_shown() { return g_set.page ? g_set.shown : -1; }
void set_machine(const MachineHooks *hooks) { g_mch = hooks; }
bool machine_pick(int i) {
  if (!g_mch || !g_mch->pick(i)) return false;
  if (g_set.shown == SP_MACHINE) set_show(SP_MACHINE);
  return true;
}
void settings_close() { set_close(); }
void settings_language() { lang_async(nullptr); }
bool wifi_pick(const char *ssid) {
  if (!g_sh || !ssid) return false;
  g_set.pick = ssid;
  set_show(SP_WIFI_PASS);
  return true;
}
void wifi_type(const char *utf8) {
  if (g_ff == &g_set.pass && utf8) field_insert(utf8);
}
bool wifi_connect_press() { return set_connect(); }
