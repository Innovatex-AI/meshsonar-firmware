// MeshSonar Firmware (GPL-3.0). First start: a new radio asks for the few things it needs, one at a time: country (MeshCore's radio
// presets), name, bytes per repeater in a path, and basics. Same order as MeshCore's own app. Every radio, upright and sideways.
//
// It opens by itself only on a radio that had no MeshCore settings at this start (DataStore::loadPrefs found no file), never after an
// update or on a radio that ran other MeshCore firmware. NVS "msui/fresh" keeps that true over a restart until Start or Skip.
// Settings > Set up opens it again. Each step is saved when Next is pressed. It lies under the keyboard and over the pages, and is
// made again with them (theme, text size, rotation): setup_build() at the end of build_ui().
#include "MSUIPriv.h"
#include "MSCmd.h"
#include "MSUIFocus.h"
#include "MSPresets.h"
#include "MSUnits.h"
#include "MSThemePal.h"
#include <Preferences.h>

extern bool ms_no_prefs;   // MSDataStore.cpp

namespace MSUI {
enum { S_HELLO, S_COUNTRY, S_NAME, S_PATH, S_BASICS, S_READY };
static bool on = false, redo = false;
static int step = 0, sel = 0, path = 1; static char nm[32] = "";
static lv_obj_t *ov = nullptr, *list = nullptr; static int keep_y = -1, last = -1; static lv_obj_t* foc = nullptr;

lv_obj_t* setup_box() { return on ? ov : nullptr; }
lv_obj_t* setup_focus() { return foc; }
bool setup_open() { return on; }
void setup_redraw() { if (on) redo = true; }

static void draw();
static void go(int s) { step = s; keep_y = -1; last = -1; setup_redraw(); }
static void finish(int then) {   // 0 chats, 1 Wi-Fi
  on = false; redo = true;
  Preferences p; if (p.begin("msui", false)) { p.remove("fresh"); p.end(); }
  Serial.println("SETUP done");
  showPage(then == 1 ? P_WIFI : P_CHATS);
}
static void country_save() {
  const MSPresets::Preset& r = MSPresets::LIST[sel];
  NodePrefs* p = T->prefs();
  if (!MSPresets::same(r, p->freq, p->bw, p->sf, p->cr)) MSCmd::setRadio(r.freq, r.bw, r.sf, r.cr, p->isRepeatEn());
}
static void path_save() { MSCmd::setPathHashMode(path - 1); T->prefs()->path_hash_mode = path - 1; }
static void country_pick(int i) {
  if (i == sel) return;
  sel = i; const MSPresets::Preset& r = MSPresets::LIST[i];
  path = r.path ? r.path : 1;
  // what people there use; the basics step shows it and can change it
  bool home = i < MSPresets::HOME_N;
  if (r.zone >= 0) tz_set(r.zone); else if (tz_get() >= 14) tz_set(0);
  clock_24 = !home; settings_save_now();
  MSUnits::setPref(!home || !strcmp(r.name, "Canada") ? MSUnits::METRIC : MSUnits::AUTO);
}
static void next_cb(lv_event_t*) {
  switch (step) {
    case S_COUNTRY: country_save(); break;
    case S_NAME: if (strcmp(nm, T->prefs()->node_name)) MSCmd::setName(nm); break;
    case S_PATH: path_save(); break;
    case S_READY: MSCmd::advert(true); toast("Advert sent", "Radios that hear it can add you", -1); finish(0); return;
  }
  go(step + 1);
}
void setup_back() { if (step > S_HELLO) go(step - 1); }
static void name_done(const char* t) { while (t && *t == ' ') t++; if (t && *t) utf8_copy(nm, t, sizeof(nm)); setup_redraw(); }
static void name_edit(lv_event_t*) { promptText("Your name or call sign", nm, name_done); }

static lv_obj_t* text(const char* t, const lv_font_t* f, uint32_t c) {
  lv_obj_t* l = label(list, f, c, t); lv_obj_set_width(l, DW - 24); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP); return l;
}
// one row: title, a gray line under it, a value or a check at the right
static lv_obj_t* srow(const char* title, const char* sub, const char* right, bool picked, lv_event_cb_t cb, int id) {
  int h = KEYSZ(40, 32); if (sub) h = lv_font_get_line_height(&ms_font_13) + lv_font_get_line_height(&ms_font_11) + 11;
  if (h < KEYSZ(40, 32)) h = KEYSZ(40, 32);
  lv_obj_t* r = card(list, DW - 16, h); pressable(r);
#ifndef MS_KEY_NAV   // with keys an orange frame is where the keys stand: there the choice is the orange name and its check mark
  if (picked) { lv_obj_set_style_border_color(r, C(C_ACCENT), 0); lv_obj_set_style_border_width(r, 2, 0); }
#endif
  lv_obj_add_event_cb(r, cb, LV_EVENT_CLICKED, (void*)(intptr_t)id);
  if (id == last) foc = r;
  int rw = 0;
  if (right) { lv_obj_t* v = label(r, &ms_font_13, picked ? C_ACCENT : C_MUTED, right); rw = lv_text_get_width(right, strlen(right), &ms_font_13, 0) + 10; lv_obj_align(v, LV_ALIGN_RIGHT_MID, -10, 0); }
  lv_obj_t* t = label(r, &ms_font_13, picked ? C_ACCENT : C_TEXT, title); lv_obj_set_size(t, DW - 40 - rw, lv_font_get_line_height(&ms_font_13)); lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
  lv_obj_align(t, LV_ALIGN_LEFT_MID, 10, sub ? -(lv_font_get_line_height(&ms_font_11) / 2) - 1 : 0);
  if (sub) { lv_obj_t* s = label(r, &ms_font_11, C_MUTED, sub); lv_obj_set_size(s, DW - 40 - rw, lv_font_get_line_height(&ms_font_11)); lv_label_set_long_mode(s, LV_LABEL_LONG_DOT); lv_obj_align(s, LV_ALIGN_LEFT_MID, 10, lv_font_get_line_height(&ms_font_13) / 2 + 1); }
  return r;
}
static int id_of(lv_event_t* e) { return last = (int)(intptr_t)lv_event_get_user_data(e); }   // the row pressed last keeps the outline
static void keep() { keep_y = list ? lv_obj_get_scroll_y(list) : -1; setup_redraw(); }
static void basics_cb(lv_event_t* e) {
  switch (id_of(e)) {
    case 0: tz_pick(); return;
    case 1: clock_24 = !clock_24; settings_save_now(); break;
    case 2: MSUnits::setPref(MSUnits::metric() ? MSUnits::US : MSUnits::METRIC); break;
    case 3: { static const char* L[8]; int n = 0; while (n < MSTheme::COUNT && n < 8) { L[n] = theme_name(n); n++; }
              pickList("Colors", L, n, theme_id, [](int i) { if (i >= 0 && i != theme_id) theme_set(i); setup_redraw(); }); return; }
    case 4: { NodePrefs* p = T->prefs(); uint8_t v = p->advert_loc_policy ? 0 : 1;
              MSCmd::setOther(p->manual_add_contacts, p->telemetry_mode_base, p->telemetry_mode_loc, p->telemetry_mode_env, v, p->multi_acks); p->advert_loc_policy = v; break; }
  }
  keep();
}

static void draw() {
  foc = nullptr;
  if (ov) { lv_obj_delete(ov); ov = nullptr; list = nullptr; }
  if (!on) return;
  static const char* const TITLE[] = { "Welcome to MeshSonar", "Where are you?", "Your name", "Path bytes", "Basics", "Ready" };
  ov = box(lv_screen_active(), DW, SH, C_BG); lv_obj_add_flag(ov, LV_OBJ_FLAG_CLICKABLE);
  if (compose_object()) lv_obj_move_to_index(ov, lv_obj_get_index(compose_object()));
  const int HH = KEYSZ(38, 32), FHT = KEYSZ(46, 38);
  bool first = step == S_HELLO;
  if (!first) { lv_obj_t* b = button(ov, KEYSZ(44, 32), HH - 8, C_SURF_HI, C_TEXT, LV_SYMBOL_LEFT, [](lv_event_t*) { setup_back(); }, nullptr); lv_obj_set_pos(b, 4, 4); }
  int tx = first ? 12 : KEYSZ(56, 44), room = DW - tx - (step > S_HELLO && step < S_READY ? 14 + lv_text_get_width("4 of 4", 6, &ms_font_11, 0) : 6);
  const lv_font_t* tf = lv_text_get_width(TITLE[step], strlen(TITLE[step]), &ms_font_15b, 0) > room ? &ms_font_13 : &ms_font_15b;   // upright with Large text
  lv_obj_t* t = label(ov, tf, C_TEXT, TITLE[step]); lv_obj_set_pos(t, tx, (HH - lv_font_get_line_height(tf)) / 2);
  if (step > S_HELLO && step < S_READY) { lv_obj_t* n = label(ov, &ms_font_11, C_MUTED, ""); lv_label_set_text_fmt(n, "%d of 4", step); lv_obj_align(n, LV_ALIGN_TOP_RIGHT, -10, (HH - lv_font_get_line_height(&ms_font_11)) / 2); }
  list = scroll_list(ov, DW, SH - HH - FHT); lv_obj_set_pos(list, 0, HH);
  lv_obj_set_style_pad_hor(list, 8, 0); lv_obj_set_style_pad_ver(list, 2, 0); lv_obj_set_style_pad_row(list, 5, 0);
  lv_obj_t* mark = nullptr;
  const char* main = "Next"; const char* other = nullptr; lv_event_cb_t other_cb = nullptr;
  char b[96];
  switch (step) {
    case S_HELLO:
      text("Four short steps and you are on the mesh. You can change everything later in Settings.", &ms_font_13, C_TEXT);
#ifdef MS_TDECK_UI
      text("A backup on the memory card? Skip, then Tools > Backup.", &ms_font_11, C_MUTED);
#endif
      main = "Start"; other = "Skip"; other_cb = [](lv_event_t*) { finish(0); };
      break;
    case S_COUNTRY:
      text("This sets the radio. Everyone you talk to must use the same.", &ms_font_11, C_MUTED);
      for (int i = 0; i < MSPresets::N; i++) {
        const MSPresets::Preset& r = MSPresets::LIST[i];
        snprintf(b, sizeof(b), DW < 300 ? "%.3f \xC2\xB7 SF%d \xC2\xB7 %g \xC2\xB7 CR%d" : "%.3f MHz \xC2\xB7 SF%d \xC2\xB7 %g kHz \xC2\xB7 CR%d", r.freq, r.sf, r.bw, r.cr);
        lv_obj_t* o = srow(r.name, b, i == sel ? LV_SYMBOL_OK : nullptr, i == sel, [](lv_event_t* e) { country_pick(id_of(e)); keep(); }, i);
        if (i == sel) mark = o;
      }
      break;
    case S_NAME:
      srow(nm, MS_TAP " to change it", LV_SYMBOL_EDIT, true, name_edit, 0);
      text("Others see this name on your messages and on the map. A call sign or a nickname works well.", &ms_font_11, C_MUTED);
      break;
    case S_PATH: {
      text("Repeaters older than 1.14 pass on only 1 byte.", &ms_font_11, C_MUTED);
      static const char* const S[3] = { "Every repeater. Up to 64 hops", "Fewer mix-ups. Up to 32 hops", "Fewest mix-ups. Up to 21 hops" };
      int usual = MSPresets::LIST[sel].path ? MSPresets::LIST[sel].path : 1;
      for (int i = 1; i <= 3; i++) { snprintf(b, sizeof(b), "%d byte%s%s", i, i > 1 ? "s" : "", i == usual ? " \xC2\xB7 usual here" : ""); lv_obj_t* o = srow(b, DW < 300 ? strstr(S[i - 1], "Up to") : S[i - 1], i == path ? LV_SYMBOL_OK : nullptr, i == path, [](lv_event_t* e) { path = id_of(e); keep(); }, i); if (i == path) mark = o; }
      break; }
    case S_BASICS:
      srow("Time zone", nullptr, tz_name(), false, basics_cb, 0);
      srow("Clock", nullptr, clock_24 ? "24-hour" : "12-hour", false, basics_cb, 1);
      srow("Distances", nullptr, MSUnits::metric() ? "Kilometers" : "Miles", false, basics_cb, 2);
      srow("Colors", nullptr, theme_name(theme_id), false, basics_cb, 3);
      srow("Share my position", "In the adverts you send", T->prefs()->advert_loc_policy ? "On" : "Off", false, basics_cb, 4);
      break;
    case S_READY:
      snprintf(b, sizeof(b), "%s \xC2\xB7 %s \xC2\xB7 %d byte%s", nm, MSPresets::LIST[sel].name, path, path > 1 ? "s" : ""); text(b, &ms_font_13, C_ACCENT);
      snprintf(b, sizeof(b), "Phone: open any MeshCore app, choose this radio over Bluetooth, PIN %06u.", (unsigned)the_mesh.getBLEPin()); text(b, &ms_font_13, C_TEXT);
      srow("Connect to Wi-Fi", "For maps and updates", LV_SYMBOL_RIGHT, false, [](lv_event_t*) { finish(1); }, 0);
      text("An advert tells the mesh your name, so others can add you.", &ms_font_11, C_MUTED);
      main = "Send advert"; other = "Not now"; other_cb = [](lv_event_t*) { finish(0); };
      break;
  }
  int bw = other ? (DW - 24) / 2 : DW - 16;
  lv_obj_t* m = button(ov, bw, FHT - 8, C_ACCENT, C_ON_ACCENT, main, next_cb, nullptr); lv_obj_align(m, LV_ALIGN_BOTTOM_RIGHT, -8, -4);
  if (other) { lv_obj_t* o = button(ov, bw, FHT - 8, C_SURF_HI, C_TEXT, other, other_cb, nullptr); lv_obj_align(o, LV_ALIGN_BOTTOM_LEFT, 8, -4); }
  if (!foc) foc = m;
#ifdef MS_KEY_NAV
  if (step == S_HELLO) focus_show();   // the first OK presses Start
#endif
  lv_obj_update_layout(ov);
  if (keep_y >= 0) lv_obj_scroll_to_y(list, keep_y, LV_ANIM_OFF); else if (mark) lv_obj_scroll_to_view(mark, LV_ANIM_OFF);
}
void setup_build() { ov = list = nullptr; draw(); }   // build_ui cleared the screen

void setup_start() {
  NodePrefs* p = T->prefs();
  path = p->path_hash_mode % 3 + 1; strlcpy(nm, p->node_name, sizeof(nm));
  sel = MSPresets::find(p->freq, p->bw, p->sf, p->cr, path); if (sel < 0) sel = 0;
  on = true; step = S_HELLO; keep_y = -1; redo = true;
}
void setup_loop() {
  static bool looked = false;
  if (!looked && millis() > 1500) {
    looked = true;
    Preferences p; bool f = ms_no_prefs;
    if (p.begin("msui", false)) { if (f) p.putBool("fresh", true); else f = p.getBool("fresh", false); p.end(); }
    if (f) { Serial.println("SETUP new radio"); showPage(P_CHATS); setup_start(); }
  }
  if (redo) { redo = false; draw(); }
  // the tabs and a map's strip come to the front by themselves: stay over them, under the keyboard and the lock screen
  if (ov && cur_page != P_HOME && !compose_object() && lv_obj_get_index(ov) != (int)lv_obj_get_child_count(lv_obj_get_parent(ov)) - 1) lv_obj_move_foreground(ov);
}
// console: setup = where it stands; setup start | next | back | skip | pick <preset> | bytes <1-3> | name <text>
bool setup_console(const char* cmd, const char* arg) {
  if (strcmp(cmd, "setup")) return false;
  if (arg && !strcmp(arg, "start")) setup_start();
  else if (on && arg && !strcmp(arg, "next")) next_cb(nullptr);
  else if (on && arg && !strcmp(arg, "back")) setup_back();
  else if (on && arg && !strcmp(arg, "skip")) finish(0);
  else if (on && arg && !strncmp(arg, "pick ", 5)) { int i = atoi(arg + 5); if (i >= 0 && i < MSPresets::N) { country_pick(i); setup_redraw(); } }
  else if (on && arg && !strncmp(arg, "bytes ", 6)) { int i = atoi(arg + 6); if (i >= 1 && i <= 3) { path = i; setup_redraw(); } }
  else if (on && arg && !strncmp(arg, "name ", 5)) name_done(arg + 5);
  NodePrefs* p = T->prefs();
  Serial.printf("SETUP %s step %d, %s, %d bytes, \"%s\"; radio %.3f MHz %g kHz SF%d CR%d path %d, %s\n", on ? "open" : "closed", step, MSPresets::LIST[sel].name, path, nm,
                p->freq, p->bw, p->sf, p->cr, p->path_hash_mode + 1, tz_name());
  return true;
}
}  // namespace MSUI
