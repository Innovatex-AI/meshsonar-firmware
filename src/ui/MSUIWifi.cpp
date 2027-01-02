// Wi-Fi page (P_WIFI, console "page wifi"): works like a phone's Wi-Fi screen.
//
// Andy, 2026-12-05: "the wifi settings fucking suck". The layout and flow follow wadamesh's Wi-Fi settings
// (https://github.com/ALLFATHER-BV/wadamesh, GPL-3.0, src/ui-touch/UITask.cpp: wifiRebuildNetworkList,
// openWifiJoinSheet, openWifiDetailsSheet, wifiPwdRevealCb), rewritten here for LVGL 9 and MSWifi:
//   - a Wi-Fi switch row at the top (off: a short note, no dead buttons)
//   - the network in use (signal, address, Disconnect, Forget), or the one being joined (Cancel)
//   - "Connect a phone or computer": one row for the radio's web page (maps, backups, updates) and the app over Wi-Fi
//   - Saved networks, out-of-range ones greyed, the last error in words
//   - Other networks from scans (every 15 s while the page is open, strongest first, a lock on secured ones)
//   - Add hidden network
// Tapping an open network joins it; a secured one opens the password screen (masked, an eye to show it, Join); a saved
// one opens its details (Connect, Change password, Forget, last error). A network is saved only once it has connected;
// when 5 are saved already the screen asks which one to replace.

#include "MSBig.h"
#include "MSUIPriv.h"
#include "MSIcons.h"
#include "MSWifi.h"
#include "MSTcp.h"

namespace MSUI {

static lv_obj_t *w_sw = nullptr, *w_sub = nullptr, *w_dyn = nullptr;
static lv_obj_t *w_cur_sub = nullptr, *w_phone_sub = nullptr;   // live lines inside the list (updated without a rebuild)
static uint32_t w_sig = 0;
static uint32_t w_scan_kick = 0;

// the network being joined from this screen (what was typed is kept, so a wrong password can be fixed, not retyped)
static char j_ssid[33] = "", j_pw[65] = "", j_replace[33] = "";
static bool j_hidden = false, j_secure = false, j_wait = false;

static const int ROW_H = KEYSZ(44, 40);

// ------------------------------------------------------------------ small parts
static int bars_of(int rssi) { return rssi == 0 ? 0 : rssi > -55 ? 4 : rssi > -67 ? 3 : rssi > -75 ? 2 : 1; }
static const char* signal_word(int rssi) {
  return rssi == 0 ? "" : rssi > -55 ? "Excellent signal" : rssi > -67 ? "Good signal" : rssi > -75 ? "Fair signal" : "Weak signal";
}

// four bars, the lit ones in color (level 0 = all dim: out of range)
static lv_obj_t* bars_icon(lv_obj_t* parent, int level, uint32_t color) {
  lv_obj_t* b = box(parent, 20, 16, NONE);
  for (int i = 0; i < 4; i++) {
    int h = 4 + i * 4;
    lv_obj_t* r = box(b, 3, h, i < level ? color : C_SURF_HST, 1);
    lv_obj_set_pos(r, 1 + i * 5, 16 - h);
  }
  return b;
}

static lv_obj_t* caption(lv_obj_t* parent, const char* t, lv_obj_t** right_out = nullptr) {
  lv_obj_t* h = box(parent, SW - 12, 20, NONE);
  lv_obj_t* l = label(h, &ms_font_11, C_ACCENT, t);
  lv_obj_align(l, LV_ALIGN_BOTTOM_LEFT, 4, 0);
  if (right_out) { *right_out = label(h, &ms_font_11, C_MUTED, ""); lv_obj_align(*right_out, LV_ALIGN_BOTTOM_RIGHT, -4, 0); }
  return h;
}

// a network row: bars, name, a small line under it, a lock on the right when secured
static lv_obj_t* net_row(lv_obj_t* parent, const char* ssid, int level, bool secure, const char* sub, uint32_t sub_color,
                         bool dim, lv_event_cb_t cb, void* ud, lv_obj_t** sub_out = nullptr) {
  lv_obj_t* r = card(parent, SW - 12, ROW_H);
  pressable(r);
  if (cb) lv_obj_add_event_cb(r, cb, LV_EVENT_CLICKED, ud);
  lv_obj_t* b = bars_icon(r, level, dim ? C_MUTED : C_TEXT);
  lv_obj_align(b, LV_ALIGN_LEFT_MID, 10, 0);
  int tw = SW - 12 - 40 - 34;
  lv_obj_t* t = label(r, &ms_font_13, dim ? C_MUTED : C_TEXT, ssid);
  lv_obj_set_size(t, tw, lv_font_get_line_height(&ms_font_13)); lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
  bool two = sub && *sub;
  lv_obj_align(t, two ? LV_ALIGN_TOP_LEFT : LV_ALIGN_LEFT_MID, 40, two ? 5 : 0);
  if (two || sub_out) {
    lv_obj_t* s = label(r, &ms_font_11, sub_color, sub ? sub : "");
    lv_obj_set_size(s, tw, lv_font_get_line_height(&ms_font_11)); lv_label_set_long_mode(s, LV_LABEL_LONG_DOT);
    lv_obj_align(s, LV_ALIGN_BOTTOM_LEFT, 40, -5);
    if (sub_out) *sub_out = s;
  }
  if (secure) { lv_obj_t* k = label(r, &ms_icons_14, C_MUTED, MSI_LOCK); lv_obj_align(k, LV_ALIGN_RIGHT_MID, -12, 0); }
  return r;
}

static lv_obj_t* note(lv_obj_t* parent, const char* t) {
  lv_obj_t* l = label(parent, &ms_font_13, C_MUTED, t);
  lv_obj_set_width(l, SW - 20); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_pad_hor(l, 4, 0);
  return l;
}

static void wifi_changed() { w_sig = 0; refresh_page(P_WIFI, true); }

// ------------------------------------------------------------------ sheets (full screen, on the top layer)
static lv_obj_t *sh_ov = nullptr, *sh_body = nullptr;
static lv_timer_t* sh_timer = nullptr;
static void (*sh_tick)() = nullptr;   // live refresh of the open sheet (every 500 ms)

static void sheet_close() {
  if (sh_timer) { lv_timer_delete(sh_timer); sh_timer = nullptr; }
  if (sh_ov) { lv_obj_delete(sh_ov); sh_ov = nullptr; }
  sh_body = nullptr; sh_tick = nullptr;
}
static void sheet_close_async(void*) { sheet_close(); }
static void sheet_timer_cb(lv_timer_t*) {
  if (cur_page != P_WIFI) { lv_async_call(sheet_close_async, nullptr); return; }   // the IO button left the page
  if (sh_tick) sh_tick();
}
static lv_obj_t* sheet_open(const char* title) {
  sheet_close();
  ui_wake();
  sh_ov = box(lv_layer_top(), DW, SH, C_BG);
  lv_obj_add_flag(sh_ov, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_t* hb = button(sh_ov, KEYSZ(44, 32), KEYSZ(34, 24), C_SURF_HI, C_TEXT, LV_SYMBOL_LEFT, [](lv_event_t*) { lv_async_call(sheet_close_async, nullptr); }, nullptr);
  lv_obj_set_pos(hb, 4, 2);
  lv_obj_t* t = label(sh_ov, &ms_font_15b, C_TEXT, title);
  lv_obj_set_width(t, DW - 64); lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
  lv_obj_set_pos(t, KEYSZ(56, 44), KEYSZ(10, 5));
  sh_body = scroll_list(sh_ov, DW, SH - KEYSZ(40, 30));
  lv_obj_set_pos(sh_body, 0, KEYSZ(40, 30));
  lv_obj_set_style_pad_all(sh_body, 8, 0);
  lv_obj_set_style_pad_row(sh_body, 8, 0);
  sh_timer = lv_timer_create(sheet_timer_cb, 500, nullptr);
  return sh_body;
}
static lv_obj_t* sheet_text(const char* t, uint32_t color = C_TEXT, const lv_font_t* f = &ms_font_13) {
  lv_obj_t* l = label(sh_body, f, color, t);
  lv_obj_set_width(l, DW - 16); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
  return l;
}
static lv_obj_t* sheet_button(const char* t, uint32_t bg, uint32_t fg, lv_event_cb_t cb) {
  return button(sh_body, DW - 16, KEYSZ(ROW_H, 28), bg, fg, t, cb, nullptr);
}

// ------------------------------------------------------------------ joining
static void do_join() {
  j_wait = true;
  MSWifi::join(j_ssid, j_pw, j_hidden, j_replace[0] ? j_replace : nullptr);
  wifi_changed();
}
static void pw_done(const char* text) {
  strlcpy(j_pw, text ? text : "", sizeof(j_pw));
  do_join();
}
static void ask_password(const char* note_txt, bool err) {
  static char t[48];
  snprintf(t, sizeof(t), "Password for %s", j_ssid);
  promptPassword(t, note_txt, err, err ? j_pw : "", pw_done);
}
static void continue_join() {
  if (j_secure) ask_password(j_hidden ? "Leave it empty for an open network" : "", false);
  else { j_pw[0] = 0; do_join(); }
}
// the list is full: which saved network gives way (only once this one has connected)
static void replace_picked(int i) {
  if (i < 0) return;   // Back: nothing joined
  if (i < MSWifi::savedCount()) strlcpy(j_replace, MSWifi::savedSsid(i), sizeof(j_replace));
  else j_replace[0] = 0;   // join without saving it
  continue_join();
}
static void start_join(const char* ssid, bool secure, bool hidden) {
  strlcpy(j_ssid, ssid, sizeof(j_ssid));
  j_secure = secure; j_hidden = hidden; j_replace[0] = 0; j_pw[0] = 0;
  if (!MSWifi::isSaved(ssid) && MSWifi::savedCount() >= MSWifi::MAX_SAVED) {
    static char rows[MSWifi::MAX_SAVED + 1][48];
    static const char* rp[MSWifi::MAX_SAVED + 1];
    int n = MSWifi::savedCount();
    for (int i = 0; i < n; i++) { snprintf(rows[i], sizeof(rows[i]), "Replace %s", MSWifi::savedSsid(i)); rp[i] = rows[i]; }
    snprintf(rows[n], sizeof(rows[n]), "Join this time, don't save it"); rp[n] = rows[n];
    pickList("5 networks saved: replace which?", rp, n + 1, -1, replace_picked);
    return;
  }
  continue_join();
}

// the outcome of a join from this screen: connected, or why not (a wrong password opens the password screen again with
// what was typed)
static void join_outcome() {
  if (!j_wait || cur_page != P_WIFI) return;
  char s[33];
  int r = MSWifi::takeJoinResult(s);
  if (!r) return;
  j_wait = false;
  char t[96];
  if (r == 1) { snprintf(t, sizeof(t), "Connected to %s", s); toast("Wi-Fi", t, -1); }
  else if (r == 2) { snprintf(t, sizeof(t), "Connected to %s (not saved)", s); toast("Wi-Fi", t, -1); }
  else if (-r == MSWifi::E_WRONG_PASSWORD && j_secure && strcmp(s, j_ssid) == 0) ask_password("Wrong password: check it and try again", true);
  else { snprintf(t, sizeof(t), "%s: %s", s, MSWifi::errText((uint8_t)-r)); toast("Wi-Fi", t, -1); }
  w_sig = 0;
}

// ------------------------------------------------------------------ details of a saved network
static char d_ssid[33] = "";
static void details_fill();
static void details_connect(lv_event_t*) {
  bool refused = MSWifi::lastError(d_ssid) == MSWifi::E_WRONG_PASSWORD || MSWifi::passwordRefused(d_ssid);
  MSWifi::SavedInfo si = {};
  for (int i = 0; i < MSWifi::savedCount(); i++) if (MSWifi::savedInfo(i, si) && strcmp(si.ssid, d_ssid) == 0) break;
  sheet_close();
  if (refused) { start_join(d_ssid, true, si.hidden); return; }   // the saved password was refused: type it again
  MSWifi::connectSaved(d_ssid);
  wifi_changed();
}
static void details_password(lv_event_t*) {
  MSWifi::SavedInfo si = {};
  for (int i = 0; i < MSWifi::savedCount(); i++) if (MSWifi::savedInfo(i, si) && strcmp(si.ssid, d_ssid) == 0) break;
  sheet_close();
  start_join(d_ssid, true, si.hidden);
}
static void details_disconnect(lv_event_t*) { sheet_close(); MSWifi::disconnect(); wifi_changed(); }
static void forget_ssid(const char* ssid) {
  static char fs[33]; strlcpy(fs, ssid, sizeof(fs));
  static char t[120]; snprintf(t, sizeof(t), "\"%s\" and its password are deleted from this radio.", fs);
  askHold("Forget this network?", t, "forget", [](void*) { sheet_close(); MSWifi::forget(fs); wifi_changed(); }, nullptr);
}
static void details_forget(lv_event_t*) { forget_ssid(d_ssid); }

static void open_details(const char* ssid) {
  strlcpy(d_ssid, ssid, sizeof(d_ssid));
  sheet_open(ssid);
  details_fill();
}
static void details_fill() {
  if (!sh_body) return;
  MSWifi::SavedInfo si = {}; bool found = false;
  for (int i = 0; i < MSWifi::savedCount(); i++) if (MSWifi::savedInfo(i, si) && strcmp(si.ssid, d_ssid) == 0) { found = true; break; }
  if (!found) { sheet_close(); return; }
  bool cur = MSWifi::connected() && strcmp(MSWifi::ssid(), d_ssid) == 0;
  char b[120];
  if (cur) snprintf(b, sizeof(b), "Connected · %s · %s", signal_word(MSWifi::rssi()), MSWifi::ip().c_str());
  else if (si.inRange) snprintf(b, sizeof(b), "Saved · in range · %s", signal_word(si.rssi));
  else snprintf(b, sizeof(b), "Saved · %s", si.hidden ? "hidden network (not shown in scans)" : "out of range");
  sheet_text(b, cur ? C_GOOD : C_MUTED);
  if (si.err) { snprintf(b, sizeof(b), "Last try: %s", MSWifi::errText(si.err)); sheet_text(b, C_DANGER); }
  if (cur) sheet_button("Disconnect", C_SURF_HI, C_TEXT, details_disconnect);
  else sheet_button(si.err == MSWifi::E_WRONG_PASSWORD ? "Type the password again" : "Connect", C_ACCENT, C_ON_ACCENT, details_connect);
  if (si.secure && si.err != MSWifi::E_WRONG_PASSWORD) sheet_button("Change password", C_SURF_HI, C_TEXT, details_password);
  lv_obj_t* f = sheet_button("Forget this network", C_SURF_HI, C_DANGER, details_forget);
  lv_obj_set_style_border_color(f, C(C_DANGER), 0); lv_obj_set_style_border_width(f, 1, 0);
  sheet_text("Saved networks join by themselves when they are in range.", C_MUTED, &ms_font_11);
}

// ------------------------------------------------------------------ "Connect a phone or computer"
// The radio's web page (maps, backups, updates, the app's Wi-Fi API) and the app link over TCP, in one sheet.
static uint32_t ph_sig = 0;
static void phone_fill();
static void phone_web(lv_event_t*) { if (MSWeb::isOpen()) MSWeb::close(); else MSWeb::open(10); ph_sig = 0; phone_fill(); }
static void phone_forget_apps(lv_event_t*) {
  askHold("Forget Wi-Fi apps?", "Apps that connect over Wi-Fi will have to be allowed on this screen again.", "forget",
          [](void*) { MSTcp::forgetTrusted(); toast("Wi-Fi apps", "Forgotten", -1); ph_sig = 0; phone_fill(); }, nullptr);
}
static void phone_fill() {
  if (!sh_body) return;
  bool up = MSWifi::connected(), open = MSWeb::isOpen(), busy = MSWeb::busy();
  uint32_t sig = (up ? 1 : 0) | (open ? 2 : 0) | (busy ? 4 : 0) | (MSTcp::clientConnected() ? 8 : 0) | (MSTcp::awaitingApproval() ? 16 : 0) |
                 ((uint32_t)MSWeb::minutesLeft() << 8) | ((uint32_t)MSWeb::progress() << 16) | ((uint32_t)MSTcp::trustedCount() << 24);
  for (const char* c = MSWeb::lastResult(); *c; c++) sig = sig * 31 + *c;
  if (sig == ph_sig && lv_obj_get_child_count(sh_body)) return;
  ph_sig = sig;
  lv_obj_clean(sh_body);
  char b[200];
  String ip = MSWifi::ip();
  if (!up) { sheet_text("Join a Wi-Fi network first: the phone or computer has to be on the same network.", C_MUTED); return; }

  label(sh_body, &ms_font_11, C_ACCENT, "WEB PAGE ON THIS RADIO");
  if (busy) { snprintf(b, sizeof(b), "Receiving a map pack... %d %%", MSWeb::progress()); sheet_text(b); }
  else if (open) {
    lv_obj_t* row = box(sh_body, DW - 16, LV_SIZE_CONTENT, NONE);
    flex(row, LV_FLEX_FLOW_ROW, 10, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    int qs = 92;
    lv_obj_t* frame = box(row, qs + 8, qs + 8, NONE, 4);
    lv_obj_set_style_bg_color(frame, lv_color_white(), 0); lv_obj_set_style_bg_opa(frame, LV_OPA_COVER, 0);
    lv_obj_t* qr = lv_qrcode_create(frame);
    lv_qrcode_set_size(qr, qs);
    lv_qrcode_set_dark_color(qr, lv_color_black());
    lv_qrcode_set_light_color(qr, lv_color_white());
    snprintf(b, sizeof(b), "http://%s", ip.c_str());
    lv_qrcode_update(qr, b, strlen(b));
    lv_obj_center(qr);
    snprintf(b, sizeof(b), "Open  http://%s  in a browser, or scan the code.\nCode to enter:  %s\nCloses after %u min with no use.%s%s",
             ip.c_str(), MSWeb::code(), (unsigned)MSWeb::minutesLeft(), MSWeb::lastResult()[0] ? "\n" : "", MSWeb::lastResult());
    lv_obj_t* t = label(row, &ms_font_13, C_TEXT, b);
    lv_obj_set_width(t, DW - 16 - qs - 8 - 10); lv_label_set_long_mode(t, LV_LABEL_LONG_WRAP);
    sheet_button("Close the web page", C_SURF_HI, C_TEXT, phone_web);
  } else {
    sheet_text("Load maps, back up, update, or use the app over Wi-Fi from a browser on this network.", C_MUTED);
    sheet_button("Open the web page for 10 min", C_ACCENT, C_ON_ACCENT, phone_web);
  }

  label(sh_body, &ms_font_11, C_ACCENT, "MESHCORE OR MESHSONAR APP OVER WI-FI");
  int nt = MSTcp::trustedCount();
  if (!MSTcp::listening()) sheet_text("Starting...", C_MUTED);
  else if (MSTcp::clientConnected()) { snprintf(b, sizeof(b), LV_SYMBOL_OK "  %s is connected (Bluetooth stays on)", MSTcp::clientAddress()); sheet_text(b, C_GOOD); }
  else if (MSTcp::awaitingApproval()) { snprintf(b, sizeof(b), "%s is waiting for you to allow it", MSTcp::clientAddress()); sheet_text(b, C_BEACON); }
  else { snprintf(b, sizeof(b), "In the app, add a Wi-Fi (TCP) connection to  %s  port  %u.", ip.c_str(), (unsigned)MSTcp::port()); sheet_text(b); }
  if (nt) {
    snprintf(b, sizeof(b), "Forget %d remembered app%s", nt, nt == 1 ? "" : "s");
    sheet_button(b, C_SURF_HI, C_TEXT, phone_forget_apps);
  }
}
static void open_phone(lv_event_t*) { sheet_open("Connect a phone or computer"); ph_sig = 0; phone_fill(); sh_tick = phone_fill; }

// ------------------------------------------------------------------ the page
MS_BIG(MSWifi::Net, w_nets, [16]); static int w_n = 0;
static char w_saved[MSWifi::MAX_SAVED][33];

static void wifi_back(lv_event_t*) { if (settings_return == P_WIFI) { settings_return = -1; showPage(P_SETTINGS); } else showPage(P_MORE); }
static void wifi_toggle(lv_event_t*) {
  MSWifi::setEnabled(!MSWifi::enabled());
  if (MSWifi::enabled()) { MSWifi::startScan(); w_scan_kick = millis(); }
  wifi_changed();
}
static void other_cb(lv_event_t* e) {
  int i = (int)(intptr_t) lv_event_get_user_data(e);
  if (i < 0 || i >= w_n) return;
  start_join(w_nets[i].ssid, w_nets[i].secure, false);
}
static void saved_cb(lv_event_t* e) {
  int i = (int)(intptr_t) lv_event_get_user_data(e);
  if (i < 0 || i >= MSWifi::MAX_SAVED || !w_saved[i][0]) return;
  open_details(w_saved[i]);
}
static void hidden_name_done(const char* name) {
  if (!name || !*name) return;
  char n[33]; strlcpy(n, name, sizeof(n));
  start_join(n, true, true);
}
static void hidden_cb(lv_event_t*) { promptText("Hidden network: its name (SSID)", "", hidden_name_done); }
static void cur_disconnect(lv_event_t*) { MSWifi::disconnect(); wifi_changed(); }
static void cur_forget(lv_event_t*) { forget_ssid(MSWifi::ssid()); }
static void cur_details(lv_event_t*) { if (MSWifi::isSaved(MSWifi::ssid())) open_details(MSWifi::ssid()); }

void build_wifi() {
  sheet_close();   // a rebuild (rotation, theme) makes the page again; a sheet would keep the old size
  lv_obj_t* p = pages[P_WIFI] = make_page(true);
  header(p, "Wi-Fi", wifi_back, nullptr, nullptr, nullptr);
  lv_obj_t* body = scroll_list(p, SW, FH() - 34);
  lv_obj_set_pos(body, 0, 34);
  lv_obj_set_style_pad_all(body, 6, 0);
  lv_obj_set_style_pad_row(body, 6, 0);

  // the switch row: the whole row toggles
  lv_obj_t* top = card(body, SW - 12, KEYSZ(48, 44));
  pressable(top);
  lv_obj_add_event_cb(top, wifi_toggle, LV_EVENT_CLICKED, nullptr);
  lv_obj_t* ic = label(top, &ms_icons_14, C_ACCENT, MSI_WIFI);
  lv_obj_align(ic, LV_ALIGN_LEFT_MID, 12, 0);
  lv_obj_t* t = label(top, &ms_font_15b, C_TEXT, "Wi-Fi");
  lv_obj_align(t, LV_ALIGN_TOP_LEFT, 36, 5);
  w_sub = label(top, &ms_font_11, C_MUTED, "");
  lv_obj_set_size(w_sub, SW - 12 - 36 - 66, lv_font_get_line_height(&ms_font_11)); lv_label_set_long_mode(w_sub, LV_LABEL_LONG_DOT);
  lv_obj_align(w_sub, LV_ALIGN_BOTTOM_LEFT, 36, -5);
  w_sw = lv_switch_create(top);
  lv_obj_set_size(w_sw, KEYSZ(50, 36), KEYSZ(26, 20));
  lv_obj_align(w_sw, LV_ALIGN_RIGHT_MID, -10, 0);
  lv_obj_remove_flag(w_sw, LV_OBJ_FLAG_CLICKABLE);   // taps go to the row
  lv_obj_set_style_bg_color(w_sw, C(C_SURF_HST), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(w_sw, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_border_color(w_sw, C(C_OUTLINE_V), LV_PART_MAIN);
  lv_obj_set_style_border_width(w_sw, BORDER_W > 1 ? BORDER_W : 0, LV_PART_MAIN);
  lv_obj_set_style_bg_color(w_sw, C(C_ACCENT), LV_PART_INDICATOR | LV_STATE_CHECKED);
  lv_obj_set_style_bg_color(w_sw, C(C_TEXT), LV_PART_KNOB);
  lv_obj_set_style_bg_color(w_sw, C(C_ON_ACCENT), LV_PART_KNOB | LV_STATE_CHECKED);
  lv_obj_set_style_pad_all(w_sw, -2, LV_PART_KNOB);

  w_dyn = box(body, SW - 12, LV_SIZE_CONTENT, NONE);
  flex(w_dyn, LV_FLEX_FLOW_COLUMN, 6, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  w_cur_sub = w_phone_sub = nullptr;
  w_sig = 0;
}

static void cur_line(char* b, size_t n) {
  if (MSWifi::connected())
  {
    snprintf(b, n, "%s · %s", signal_word(MSWifi::rssi()), MSWifi::ip().c_str());
    char* sp = strstr(b, " signal ");   // held upright with Large text the address has to stay whole
    if (sp && portrait() && font_large) memmove(sp, sp + 7, strlen(sp + 7) + 1);
  }
  else snprintf(b, n, "%s", MSWifi::stateText());
}
static void phone_line(char* b, size_t n) {
  if (MSWeb::busy()) snprintf(b, n, "Receiving a map pack... %d %%", MSWeb::progress());
  else if (MSTcp::clientConnected()) snprintf(b, n, "App connected · %s", MSTcp::clientAddress());
  else if (MSWeb::isOpen()) snprintf(b, n, "Web page open · code %s", MSWeb::code());
  else snprintf(b, n, "Maps and backups");
}

static void rebuild(bool on, bool conn, bool joining, int n_saved, const MSWifi::SavedInfo* si) {
  lv_obj_clean(w_dyn);
  w_cur_sub = w_phone_sub = nullptr;
  for (int i = 0; i < MSWifi::MAX_SAVED; i++) w_saved[i][0] = 0;
  if (!on) {
    note(w_dyn, "Wi-Fi is off. Turn it on to see networks and join one; saved networks then join by themselves.");
    return;
  }
  char b[120];
  const char* cur = conn ? MSWifi::ssid() : (joining ? MSWifi::connectingSsid() : "");

  // the network in use, or the one being joined
  if (cur[0]) {
    caption(w_dyn, conn ? "CONNECTED" : "CONNECTING");
    lv_obj_t* c = card(w_dyn, SW - 12, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_all(c, 8, 0);
    flex(c, LV_FLEX_FLOW_COLUMN, 6, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_t* top = box(c, SW - 28, 36, NONE);
    if (conn) { pressable(top); lv_obj_add_event_cb(top, cur_details, LV_EVENT_CLICKED, nullptr); }
    lv_obj_t* bi = bars_icon(top, conn ? bars_of(MSWifi::rssi()) : 0, C_GOOD);
    lv_obj_align(bi, LV_ALIGN_LEFT_MID, 2, 0);
    lv_obj_t* t = label(top, &ms_font_15b, conn ? C_GOOD : C_TEXT, cur);
    lv_obj_set_size(t, SW - 28 - 34, lv_font_get_line_height(&ms_font_15b)); lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 30, 0);
    cur_line(b, sizeof(b));
    w_cur_sub = label(top, &ms_font_11, C_MUTED, b);
    lv_obj_set_size(w_cur_sub, SW - 28 - 34, lv_font_get_line_height(&ms_font_11)); lv_label_set_long_mode(w_cur_sub, LV_LABEL_LONG_DOT);
    lv_obj_align(w_cur_sub, LV_ALIGN_BOTTOM_LEFT, 30, 0);
    lv_obj_t* row = box(c, SW - 28, KEYSZ(40, 26), NONE);
    if (conn) {
      int bw = (SW - 28 - 8) / 2;
      lv_obj_t* d = button(row, bw, KEYSZ(40, 26), C_SURF_HI, C_TEXT, "Disconnect", cur_disconnect, nullptr);
      lv_obj_align(d, LV_ALIGN_LEFT_MID, 0, 0);
      if (MSWifi::isSaved(cur)) {
        lv_obj_t* f = button(row, bw, KEYSZ(40, 26), C_SURF_HI, C_DANGER, "Forget", cur_forget, nullptr);
        lv_obj_align(f, LV_ALIGN_RIGHT_MID, 0, 0);
      }
    } else {
      lv_obj_t* d = button(row, SW - 28, KEYSZ(40, 26), C_SURF_HI, C_TEXT, "Cancel", cur_disconnect, nullptr);
      lv_obj_align(d, LV_ALIGN_LEFT_MID, 0, 0);
    }
  }
  if (conn) {
    phone_line(b, sizeof(b));
    lv_obj_t* r = card(w_dyn, SW - 12, ROW_H);
    pressable(r);
    lv_obj_add_event_cb(r, open_phone, LV_EVENT_CLICKED, nullptr);
    lv_obj_t* ic = label(r, &ms_icons_14, C_ACCENT, MSI_WORLD_UP);
    lv_obj_align(ic, LV_ALIGN_LEFT_MID, 13, 0);
    lv_obj_t* t = label(r, &ms_font_13, C_TEXT, "Phone or computer");
    lv_obj_set_size(t, SW - 12 - 40 - 30, lv_font_get_line_height(&ms_font_13)); lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    lbl_set_fit(t, &ms_font_13, &ms_font_11, "Phone or computer");
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 40, 5);
    w_phone_sub = label(r, &ms_font_11, C_MUTED, b);
    lv_obj_set_size(w_phone_sub, SW - 12 - 40 - 30, lv_font_get_line_height(&ms_font_11)); lv_label_set_long_mode(w_phone_sub, LV_LABEL_LONG_DOT);
    lv_obj_align(w_phone_sub, LV_ALIGN_BOTTOM_LEFT, 40, -5);
    lv_obj_t* ch = label(r, &ms_font_13, C_MUTED, LV_SYMBOL_RIGHT);
    lv_obj_align(ch, LV_ALIGN_RIGHT_MID, -12, 0);
  }

  // saved networks (not the one above): out-of-range ones greyed, the last error in red
  int shown = 0;
  for (int i = 0; i < n_saved; i++) if (strcmp(si[i].ssid, cur) != 0) shown++;
  if (shown) {
    caption(w_dyn, "SAVED NETWORKS");
    for (int i = 0; i < n_saved; i++) {
      if (strcmp(si[i].ssid, cur) == 0) continue;
      strlcpy(w_saved[i], si[i].ssid, sizeof(w_saved[i]));
      const char* sub; uint32_t col = C_MUTED;
      if (si[i].err) { sub = MSWifi::errText(si[i].err); col = C_DANGER; }
      else if (si[i].inRange) sub = MSWifi::userDisconnected() ? "Saved · " MS_TAP_L " to connect" : "Saved";
      else sub = si[i].hidden ? "Hidden network" : "Out of range";
      net_row(w_dyn, si[i].ssid, si[i].inRange ? bars_of(si[i].rssi) : 0, si[i].secure, sub, col, !si[i].inRange && !si[i].hidden,
              saved_cb, (void*)(intptr_t)i);
    }
  }

  // other networks from the scans
  lv_obj_t* scan_lbl = nullptr;
  caption(w_dyn, shown || cur[0] ? "OTHER NETWORKS" : "NETWORKS", &scan_lbl);
  if (MSWifi::scanning()) lv_label_set_text(scan_lbl, "Scanning...");
  int other = 0;
  for (int i = 0; i < w_n; i++) {
    if (w_nets[i].saved || strcmp(w_nets[i].ssid, cur) == 0) continue;
    net_row(w_dyn, w_nets[i].ssid, bars_of(w_nets[i].rssi), w_nets[i].secure, nullptr, C_MUTED, false, other_cb, (void*)(intptr_t)i);
    other++;
  }
  if (!other) note(w_dyn, MSWifi::scanning() || !MSWifi::lastScanMs() ? "Looking for networks..." : "No other networks found.");
  lv_obj_t* h = card(w_dyn, SW - 12, ROW_H);
  pressable(h);
  lv_obj_add_event_cb(h, hidden_cb, LV_EVENT_CLICKED, nullptr);
  lv_obj_t* pl = label(h, &ms_font_13, C_ACCENT, LV_SYMBOL_PLUS);
  lv_obj_align(pl, LV_ALIGN_LEFT_MID, 14, 0);
  lv_obj_t* ht = label(h, &ms_font_13, C_TEXT, "Add hidden network");
  lv_obj_align(ht, LV_ALIGN_LEFT_MID, 40, 0);
}

void refresh_wifi() {
  if (!w_dyn) return;
  bool on = MSWifi::enabled(), conn = MSWifi::connected(), joining = MSWifi::connecting();
  uint32_t now = millis();
  // scan when the page opens and every 15 s while it is open (not while a network is being joined)
  if (on && cur_page == P_WIFI && !MSWifi::scanning() && !joining && now - w_scan_kick > 15000 &&
      (!MSWifi::lastScanMs() || now - MSWifi::lastScanMs() > 15000)) {
    w_scan_kick = now;
    MSWifi::startScan();
  }
  join_outcome();

  if (on) lv_obj_add_state(w_sw, LV_STATE_CHECKED); else lv_obj_remove_state(w_sw, LV_STATE_CHECKED);
  char b[120];
  if (!on) snprintf(b, sizeof(b), "Off");
  else if (conn) snprintf(b, sizeof(b), "On · connected");
  else if (joining) snprintf(b, sizeof(b), "On · connecting to %s", MSWifi::connectingSsid());
  else snprintf(b, sizeof(b), "On · %s", MSWifi::stateText());
  lbl_set(w_sub, b);
  if (w_cur_sub) { cur_line(b, sizeof(b)); lbl_set(w_cur_sub, b); }
  if (w_phone_sub) { phone_line(b, sizeof(b)); lbl_set(w_phone_sub, b); }

  // rebuild the lists only when they changed (a rebuild under a finger cancels the tap)
  MSWifi::Net nets[16];
  int n = on ? MSWifi::scanResults(nets, 16) : 0;
  MSWifi::SavedInfo si[MSWifi::MAX_SAVED];
  int ns = 0;
  if (on) for (int i = 0; i < MSWifi::savedCount() && ns < MSWifi::MAX_SAVED; i++) if (MSWifi::savedInfo(i, si[ns])) ns++;
  uint32_t sig = 2166136261u;
  auto mix = [&](uint32_t v) { sig = (sig ^ v) * 16777619u; };
  auto mixs = [&](const char* s) { for (; *s; s++) mix((uint8_t)*s); mix(0); };
  mix(on); mix(conn); mix(joining); mix(MSWifi::scanning()); mix(MSWifi::userDisconnected()); mix(MSWifi::lastScanMs() != 0);
  mixs(conn ? MSWifi::ssid() : (joining ? MSWifi::connectingSsid() : ""));
  if (conn) { mix(bars_of(MSWifi::rssi())); mix(MSWifi::isSaved(MSWifi::ssid())); }
  for (int i = 0; i < n; i++) { mixs(nets[i].ssid); mix(nets[i].saved); mix(nets[i].secure); mix(bars_of(nets[i].rssi)); }
  for (int i = 0; i < ns; i++) { mixs(si[i].ssid); mix(si[i].inRange); mix(si[i].err); mix(si[i].secure); mix(si[i].inRange ? bars_of(si[i].rssi) : 0); }
  if (sig == w_sig) return;
  w_sig = sig;
  memcpy(w_nets, nets, sizeof(nets)); w_n = n;
  rebuild(on, conn, joining, ns, si);
}

}  // namespace MSUI
