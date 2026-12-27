// Firmware updates page (Settings > Device > Updates): this firmware, channel (stable / beta), check now, what is new, install
// with progress, restart, last result, daily check, and how to update from a computer or over USB.
// Offline map card: the map pack on the radio and a one-tap download of the pack for the radio's MeshSonar region or the
// region it is in (MSMapDl, docs/map-packs.md); "Other areas" lists the rest, nearest first when the position is known. The work is in
// src/net/MSOta.cpp; a 300 ms timer here keeps the page live and raises the banner / restart question / upload page.
#include "MSBoard.h"
#include "MSUIPriv.h"
#include "MSOta.h"
#include "MSWifi.h"
#include "MSMapDl.h"
#include "MSHandoff.h"
#include "MyMesh.h"   // FIRMWARE_VERSION (MeshCore core)
#include <esp_heap_caps.h>

#ifndef FIRMWARE_VERSION
#define FIRMWARE_VERSION "?"
#endif

namespace MSUI {

static lv_obj_t *u_sub, *u_this, *u_stable, *u_beta, *u_auto, *u_check, *u_status;
static lv_obj_t *u_offer, *u_offer_title, *u_offer_notes, *u_install, *u_restart;
static lv_obj_t *u_bar, *u_pct, *u_local;
static lv_timer_t* u_timer = nullptr;
static int u_last_state = -1, u_last_prog = -1;

// ---- offline map card
static lv_obj_t *m_cur, *m_get, *m_why, *m_other, *m_bar, *m_status, *m_list, *m_pager, *m_prev, *m_next, *m_page;
static int m_pick = -1;                  // region chosen (suggested or from the list)
static int* m_ord = nullptr;             // list order: nearest first with a position, else A-Z (PSRAM)
static int m_pg = 0, m_last_state = -1, m_last_prog = -1;
static bool m_list_open = false, m_tried = false, m_was_ready = false;
static const int M_ROWS = 6;
static void refresh_maps();

static void set_btn_text(lv_obj_t* b, const char* t) { lv_obj_t* l = lv_obj_get_child(b, 0); if (l) lv_label_set_text(l, t); }
static void set_btn_colors(lv_obj_t* b, bool on) {
  lv_obj_set_style_bg_color(b, C(on ? C_ACCENT : C_SURF_HI), 0);
  lv_obj_t* l = lv_obj_get_child(b, 0);
  if (l) lv_obj_set_style_text_color(l, C(on ? C_ON_ACCENT : C_TEXT), 0);
}
static void show(lv_obj_t* o, bool on) { if (on) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN); }

static void update_back(lv_event_t* e) { (void)e; if (settings_return == P_UPDATE) settings_return = -1; nav_back(); }
static void chan_cb(lv_event_t* e) {
  bool b = lv_event_get_user_data(e) != nullptr;
  if (MSOta::busy() || b == MSOta::beta()) return;
  MSOta::setBeta(b);
  refresh_update(true);
}
static void auto_cb(lv_event_t* e) { (void)e; MSOta::setAutoCheck(!MSOta::autoCheck()); refresh_update(true); }
static void check_cb(lv_event_t* e) {
  (void)e;
  if (!MSOta::checkNow(false)) toast("Updates", MSOta::lastResult());
  refresh_update(true);
}
static void restart_answer(bool yes, void* ud) { (void)ud; if (yes) MSOta::restartNow(); refresh_update(true); }
static void install_answer(bool yes, void* ud) {
  (void)ud;
  if (yes && !MSOta::install(false)) toast("Updates", MSOta::lastResult());
  refresh_update(true);
}
static void install_cb(lv_event_t* e) {
  (void)e;
  const MSOta::Offer& o = MSOta::offer();
  char q[200];
  snprintf(q, sizeof(q), "Download MeshSonar %s (%.1f MB) over Wi-Fi and install it? The radio keeps working while it downloads. "
           "Settings, contacts, messages and maps are kept.", o.version, o.size / 1048576.0);
  askYesNo("Install update?", q, "Install", "Cancel", install_answer, nullptr);
}
static void restart_cb(lv_event_t* e) { (void)e; MSOta::restartNow(); refresh_update(true); }

static void tick(lv_timer_t* t) {
  (void)t;
  if (MSOta::takeReceiveStart()) {          // a computer started sending firmware: show it on the radio
    showPage(P_UPDATE);
    toast("Firmware update", "Receiving new firmware from a computer");
  }
  if (MSOta::takeBanner()) {
    char b[64];
    snprintf(b, sizeof(b), "MeshSonar %s: Settings > Device > Updates", MSOta::offer().version);
    toast("Update available", b);
  }
  if (MSOta::takeReady()) {
    char q[200];
    snprintf(q, sizeof(q), "MeshSonar %s is installed. Restart to start it. If it does not start, the radio goes back to %s by itself.",
             MSOta::readyVersion(), MS_FW_VERSION);
    askYesNo("Restart now?", q, "Restart", "Later", restart_answer, nullptr);
  }
  if (cur_page == P_UPDATE && m_cur) {
    // the region list (about 25 KB) loads by itself the first time the page is open on Wi-Fi: then Download is one tap
    if (!m_tried && MSWifi::connected() && !MSMapDl::listReady() && !MSMapDl::working() && !MSOta::busy()) { m_tried = true; MSMapDl::fetchList(); }
    int ms = (int)MSMapDl::state() + (MSMapDl::listReady() ? 8 : 0) + (MSWeb::busy() ? 16 : 0) + (MSHandoff::mapBusy() ? 32 : 0);
    int mp = MSWeb::busy() ? MSWeb::progress() : 0;
    if (ms != m_last_state || mp != m_last_prog) refresh_maps();
  }
  if (MSMapDl::working() || MSWeb::busy()) last_activity = millis();   // keep the screen on while a map is written
  int s = (int)MSOta::state(), p = MSOta::progress();
  if (MSOta::busy()) last_activity = millis();   // keep the screen on while an update runs
  if (cur_page == P_UPDATE && pages[P_UPDATE] && (s != u_last_state || p != u_last_prog || MSOta::pendingVerify()))
    refresh_update(false);
}

static void map_sort() {
  int n = MSMapDl::count();
  free(m_ord);
  m_ord = n ? (int*)heap_caps_malloc(sizeof(int) * n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) : nullptr;
  if (!m_ord) return;
  for (int i = 0; i < n; i++) m_ord[i] = i;            // the list comes sorted by name
  double la, lo;
  if (!my_position(la, lo)) return;
  for (int i = 1; i < n; i++) {                        // insertion sort by distance (about 200 entries, once)
    int v = m_ord[i]; float dv = MSMapDl::distanceKm(v, la, lo); int j = i - 1;
    while (j >= 0 && MSMapDl::distanceKm(m_ord[j], la, lo) > dv) { m_ord[j + 1] = m_ord[j]; j--; }
    m_ord[j + 1] = v;
  }
}
static void map_get_answer(bool yes, void* ud) {
  (void)ud;
  if (yes && !MSMapDl::install(m_pick)) toast("Offline map", MSMapDl::lastResult());
  refresh_maps();
}
static void map_get_cb(lv_event_t* e) {
  (void)e;
  if (MSMapDl::working() || MSWeb::busy() || MSHandoff::mapBusy()) return;
  if (!MSMapDl::listReady() || m_pick < 0) {           // no list yet, or nothing to suggest: load it / open the list
    if (!MSMapDl::listReady()) { if (!MSMapDl::fetchList()) toast("Offline map", MSMapDl::lastResult()); }
    else { m_list_open = true; m_pg = 0; }
    refresh_maps();
    return;
  }
  const MSMapDl::Region* r = MSMapDl::at(m_pick);
  char cur[28]; uint32_t bytes = 0;
  bool have = MSMapDl::current(cur, sizeof(cur), bytes);
  char q[240];
  snprintf(q, sizeof(q), "Download the %s map (%.1f MB) over Wi-Fi? It takes a minute or two%s%s. Settings, contacts and messages are kept.",
           r->name, r->size / 1048576.0, have ? " and replaces the map on the radio, " : "", have ? cur : "");
  askYesNo("Download map?", q, "Download", "Cancel", map_get_answer, nullptr);
}
static void map_other_cb(lv_event_t* e) { (void)e; m_list_open = !m_list_open; m_pg = 0; refresh_maps(); }
static void map_pick_async(void* ud) { (void)ud; refresh_maps(); map_get_cb(nullptr); }
static void map_pick_cb(lv_event_t* e) {
  m_pick = (int)(intptr_t)lv_event_get_user_data(e);
  m_list_open = false;
  lv_async_call(map_pick_async, nullptr);   // the list rows are rebuilt: never delete the row whose event is running
}
static void map_page_cb(lv_event_t* e) {
  int d = lv_event_get_user_data(e) ? 1 : -1, pages = (MSMapDl::count() + M_ROWS - 1) / M_ROWS;
  if (pages < 1) return;
  m_pg = (m_pg + d + pages) % pages;
  refresh_maps();
}

static void build_maps_card(lv_obj_t* l, int W) {
  lv_obj_t* c = card(l, W, LV_SIZE_CONTENT);
  lv_obj_set_style_pad_all(c, 8, 0);
  flex(c, LV_FLEX_FLOW_COLUMN, 6, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  lv_obj_t* t = label(c, &ms_font_15b, C_TEXT, "Offline map");
  (void)t;
  m_cur = label(c, &ms_font_13, C_MUTED, "");
  lv_obj_set_width(m_cur, W - 18);
  lv_label_set_long_mode(m_cur, LV_LABEL_LONG_WRAP);
  m_get = button(c, W - 18, KEYSZ(40, 28), C_ACCENT, C_ON_ACCENT, "", map_get_cb, nullptr);
  lv_obj_t* gl = lv_obj_get_child(m_get, 0);
  if (gl) { lv_obj_set_width(gl, W - 34); lv_label_set_long_mode(gl, LV_LABEL_LONG_DOT); lv_obj_set_style_text_align(gl, LV_TEXT_ALIGN_CENTER, 0); }
  m_why = label(c, &ms_font_11, C_MUTED, "");
  lv_obj_set_width(m_why, W - 18);
  lv_label_set_long_mode(m_why, LV_LABEL_LONG_WRAP);
  m_bar = lv_bar_create(c);
  lv_obj_set_size(m_bar, W - 18, 12);
  lv_bar_set_range(m_bar, 0, 100);
  lv_obj_set_style_bg_color(m_bar, C(C_SURF_HST), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(m_bar, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_bg_color(m_bar, C(C_ACCENT), LV_PART_INDICATOR);
  lv_obj_set_style_radius(m_bar, 6, LV_PART_MAIN);
  lv_obj_set_style_radius(m_bar, 6, LV_PART_INDICATOR);
  m_status = label(c, &ms_font_13, C_TEXT, "");
  lv_obj_set_width(m_status, W - 18);
  lv_label_set_long_mode(m_status, LV_LABEL_LONG_WRAP);
  m_other = button(c, W - 18, KEYSZ(34, 26), C_SURF_HI, C_TEXT, "Other areas", map_other_cb, nullptr);
  m_list = box(c, W - 18, LV_SIZE_CONTENT, NONE);
  flex(m_list, LV_FLEX_FLOW_COLUMN, 4, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  m_pager = box(c, W - 18, KEYSZ(34, 26), NONE);
  m_prev = button(m_pager, 60, KEYSZ(34, 26), C_SURF_HI, C_TEXT, LV_SYMBOL_LEFT, map_page_cb, nullptr);
  lv_obj_align(m_prev, LV_ALIGN_LEFT_MID, 0, 0);
  m_page = label(m_pager, &ms_font_13, C_MUTED, "");
  lv_obj_align(m_page, LV_ALIGN_CENTER, 0, 0);
  m_next = button(m_pager, 60, KEYSZ(34, 26), C_SURF_HI, C_TEXT, LV_SYMBOL_RIGHT, map_page_cb, (void*)1);
  lv_obj_align(m_next, LV_ALIGN_RIGHT_MID, 0, 0);
#ifdef MS_BOARD_M9
  #define MAPS_CARD false   // the M9's card is taped in, and some came with a Windows virus: it stays in the radio
#else
  #define MAPS_CARD MSBoard::caps().has_sd
#endif
  lv_obj_t* sd = label(c, &ms_font_11, C_MUTED, MAPS_CARD
    ? "Also: install a map from meshsonar.com/firmware over USB, or copy a pack to the microSD card as /maps/map.msmp."
    : "Or pick your area when you install over USB at\nmeshsonar.com/firmware");
  lv_obj_set_width(sd, W - 18);
  lv_label_set_long_mode(sd, LV_LABEL_LONG_WRAP);
  m_last_state = -1; m_last_prog = -1;
}

static void refresh_maps() {
  if (!m_cur) return;
  bool wifi = MSWifi::connected(), work = MSMapDl::working(), writing = MSWeb::busy(), bt = MSHandoff::mapBusy();
  int pr = writing ? MSWeb::progress() : 0;
  m_last_state = (int)MSMapDl::state() + (MSMapDl::listReady() ? 8 : 0) + (writing ? 16 : 0) + (bt ? 32 : 0); m_last_prog = pr;
  char cur[28]; uint32_t bytes = 0;
  if (writing || bt) lbl_set(m_cur, bt ? "A map is arriving over Bluetooth. Keep the radio powered." : "Writing a new map into the radio. Keep it powered.");
  else if (MSMapDl::current(cur, sizeof(cur), bytes)) {
    char b[80]; snprintf(b, sizeof(b), "On the radio: %s · %.1f MB", cur, bytes / 1048576.0); lbl_set(m_cur, b);
  } else lbl_set(m_cur, "No offline map on the radio. Download the one for your area.");

  bool ready = MSMapDl::listReady();
  if (ready && !m_was_ready) map_sort();              // a new list: order it once
  m_was_ready = ready;
  char why[48] = "";
  if (ready && (m_pick < 0 || !MSMapDl::at(m_pick))) {
    double la = 0, lo = 0; bool pos = my_position(la, lo);
    m_pick = MSMapDl::suggest(pos, la, lo, why, sizeof(why));
  } else if (ready && m_pick >= 0) {
    double la = 0, lo = 0; char w2[48];
    bool pos = my_position(la, lo);
    if (MSMapDl::suggest(pos, la, lo, w2, sizeof(w2)) == m_pick) strcpy(why, w2);
  }
  const MSMapDl::Region* r = MSMapDl::at(m_pick);
  char g[80];
  if (!ready) snprintf(g, sizeof(g), work ? "Loading areas..." : LV_SYMBOL_DOWNLOAD "  Find my area");
  else if (r) snprintf(g, sizeof(g), LV_SYMBOL_DOWNLOAD "  %s · %.1f MB", r->name, r->size / 1048576.0);
  else snprintf(g, sizeof(g), "Choose your area");
  set_btn_text(m_get, g);
  lv_obj_set_style_bg_color(m_get, C(wifi && !work && !writing && !bt ? C_ACCENT : C_SURF_HST), 0);
  if (r && why[0]) { char w[80]; snprintf(w, sizeof(w), "Suggested: %s.", why); lbl_set(m_why, w); }
  else if (ready && !r) lbl_set(m_why, "Turn the GPS on for a suggestion, or pick below.");
  else lbl_set(m_why, "");
  show(m_why, lv_label_get_text(m_why)[0] != 0);

  show(m_bar, writing);
  if (writing) lv_bar_set_value(m_bar, pr, LV_ANIM_OFF);
  const char* line = MSMapDl::stateText();
  if (writing && !line[0]) line = "Receiving a map pack from a computer...";
  if (!line[0]) line = MSMapDl::lastResult();
  if (!line[0] && !wifi) line = "Connect to Wi-Fi (Settings > Phone and Wi-Fi) to download a map.";
  char sl[150];
  if (writing && pr > 0) { snprintf(sl, sizeof(sl), "%s %d %%", line, pr); line = sl; }
  lbl_set(m_status, line);
  show(m_status, line[0] != 0);

  show(m_other, ready && !work && !writing);
  set_btn_text(m_other, m_list_open ? "Close the list" : "Other areas");
  bool lst = ready && m_list_open && !work && !writing;
  show(m_list, lst); show(m_pager, lst);
  if (!lst) { lv_obj_clean(m_list); return; }
  int n = MSMapDl::count(), pages = (n + M_ROWS - 1) / M_ROWS;
  if (m_pg >= pages) m_pg = 0;
  lv_obj_clean(m_list);
  double la = 0, lo = 0; bool pos = my_position(la, lo) && m_ord;
  for (int k = m_pg * M_ROWS; k < n && k < (m_pg + 1) * M_ROWS; k++) {
    int i = m_ord ? m_ord[k] : k;
    const MSMapDl::Region* x = MSMapDl::at(i);
    if (!x) continue;
    char t[80];
    float d = pos ? MSMapDl::distanceKm(i, la, lo) : -1;
    if (d == 0) snprintf(t, sizeof(t), "%s · here · %.1f MB", x->name, x->size / 1048576.0);
    else if (d > 0) { char ds[16]; fmt_dist_m(ds, sizeof(ds), d * 1000.0); snprintf(t, sizeof(t), "%s · %s · %.1f MB", x->name, ds, x->size / 1048576.0); }
    else snprintf(t, sizeof(t), "%s · %.1f MB", x->name, x->size / 1048576.0);
    lv_obj_t* b = button(m_list, lv_obj_get_width(m_pager) > 0 ? lv_obj_get_width(m_pager) : SW - 34, KEYSZ(34, 26), i == m_pick ? C_ACCENT_CT : C_SURF_HI,
                         C_TEXT, t, map_pick_cb, (void*)(intptr_t)i);
    lv_obj_t* bl = lv_obj_get_child(b, 0);
    if (bl) { lv_obj_set_width(bl, lv_obj_get_width(b) - 12); lv_label_set_long_mode(bl, LV_LABEL_LONG_DOT); }
  }
  char pg[40]; snprintf(pg, sizeof(pg), "%d / %d%s", m_pg + 1, pages, pos ? " · nearest first" : " · A-Z");
  lbl_set(m_page, pg);
}

void build_update() {
  lv_obj_t* p = pages[P_UPDATE] = make_page(true);
  header(p, "Updates", update_back, nullptr, nullptr, &u_sub);
  int W = SW - 16;
  lv_obj_t* l = scroll_list(p, SW, FH() - 34);
  lv_obj_set_pos(l, 0, 34);
  lv_obj_set_style_pad_all(l, 8, 0);
  flex(l, LV_FLEX_FLOW_COLUMN, 8, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

  // this firmware
  lv_obj_t* c = card(l, W, LV_SIZE_CONTENT);
  lv_obj_set_style_pad_all(c, 8, 0);
  u_this = label(c, &ms_font_13, C_TEXT, "");
  lv_obj_set_width(u_this, W - 18);
  lv_label_set_long_mode(u_this, LV_LABEL_LONG_WRAP);

  // channel
  lv_obj_t* row = box(l, W, KEYSZ(36, 28), NONE);
  lv_obj_t* cl = label(row, &ms_font_13, C_MUTED, "Channel");
  lv_obj_align(cl, LV_ALIGN_LEFT_MID, 0, 0);
  int bw = (W - 70 - 6) / 2;
  u_stable = button(row, bw, KEYSZ(34, 26), C_SURF_HI, C_TEXT, "Stable", chan_cb, nullptr);
  lv_obj_align(u_stable, LV_ALIGN_LEFT_MID, 70, 0);
  u_beta = button(row, bw, KEYSZ(34, 26), C_SURF_HI, C_TEXT, "Beta", chan_cb, (void*)1);
  lv_obj_align(u_beta, LV_ALIGN_RIGHT_MID, 0, 0);

  // check now + daily check
  lv_obj_t* row2 = box(l, W, KEYSZ(40, 28), NONE);
  int cw = (W - 6) * 3 / 5;
  u_check = button(row2, cw, KEYSZ(40, 28), C_ACCENT, C_ON_ACCENT, LV_SYMBOL_REFRESH "  Check now", check_cb, nullptr);
  lv_obj_align(u_check, LV_ALIGN_LEFT_MID, 0, 0);
  u_auto = button(row2, W - 6 - cw, KEYSZ(40, 28), C_SURF_HI, C_TEXT, "Daily: on", auto_cb, nullptr);
  lv_obj_align(u_auto, LV_ALIGN_RIGHT_MID, 0, 0);
  lv_obj_add_flag(u_auto, LV_OBJ_FLAG_HIDDEN);   // no daily check any more

  // progress
  u_bar = lv_bar_create(l);
  lv_obj_set_size(u_bar, W, 12);
  lv_bar_set_range(u_bar, 0, 100);
  lv_obj_set_style_bg_color(u_bar, C(C_SURF_HST), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(u_bar, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_bg_color(u_bar, C(C_ACCENT), LV_PART_INDICATOR);
  lv_obj_set_style_radius(u_bar, 6, LV_PART_MAIN);
  lv_obj_set_style_radius(u_bar, 6, LV_PART_INDICATOR);
  u_pct = label(l, &ms_font_13, C_ACCENT, "");

  // status / last result
  u_status = label(l, &ms_font_13, C_TEXT, "");
  lv_obj_set_width(u_status, W);
  lv_label_set_long_mode(u_status, LV_LABEL_LONG_WRAP);

  // restart (installed, waiting)
  u_restart = button(l, W, KEYSZ(40, 28), C_ACCENT, C_ON_ACCENT, LV_SYMBOL_POWER "  Restart to finish", restart_cb, nullptr);

  // the offer
  u_offer = card(l, W, LV_SIZE_CONTENT);
  lv_obj_set_style_pad_all(u_offer, 8, 0);
  flex(u_offer, LV_FLEX_FLOW_COLUMN, 6, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  u_offer_title = label(u_offer, &ms_font_15b, C_TEXT, "");
  lv_obj_set_width(u_offer_title, W - 18);
  lv_label_set_long_mode(u_offer_title, LV_LABEL_LONG_WRAP);
  u_offer_notes = label(u_offer, &ms_font_13, C_MUTED, "");
  lv_obj_set_width(u_offer_notes, W - 18);
  lv_label_set_long_mode(u_offer_notes, LV_LABEL_LONG_WRAP);
  u_install = button(u_offer, W - 18, KEYSZ(40, 28), C_ACCENT, C_ON_ACCENT, LV_SYMBOL_DOWNLOAD "  Install", install_cb, nullptr);

  // offline map for the owner's area
  build_maps_card(l, W);

  // other ways
  u_local = label(l, &ms_font_11, C_ON_ACCENT_CT, "");
  lv_obj_set_width(u_local, W);
  lv_label_set_long_mode(u_local, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_bg_color(u_local, C(C_ACCENT_CT), 0);
  lv_obj_set_style_bg_opa(u_local, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(u_local, 8, 0);
  lv_obj_set_style_pad_all(u_local, 8, 0);
  lv_obj_t* usb = label(l, &ms_font_11, C_MUTED,
    "No Wi-Fi? Plug the radio into a computer and use Chrome or Edge at\nmeshsonar.com/firmware");
  lv_obj_set_width(usb, W);
  lv_label_set_long_mode(usb, LV_LABEL_LONG_WRAP);

  u_last_state = -1; u_last_prog = -1;
  if (!u_timer) u_timer = lv_timer_create(tick, 300, nullptr);
}

void refresh_update(bool lists) {
  (void)lists;
  if (!pages[P_UPDATE]) return;
  refresh_maps();
  MSOta::State s = MSOta::state();
  bool busy = MSOta::busy();
  int pr = MSOta::progress();
  u_last_state = (int)s; u_last_prog = pr;
  const MSOta::Offer& o = MSOta::offer();

  lv_label_set_text_fmt(u_sub, "MeshSonar %s · %s", MS_FW_VERSION, MSOta::beta() ? "beta" : "stable");
  char t[220];
  uint32_t vin = MSOta::validInSeconds();
  if (MSOta::pendingVerify())
    snprintf(t, sizeof(t), "MeshSonar %s\nMeshCore %s\nNew version: kept in %u s if it keeps running",
             MS_FW_VERSION, MS_CORE_VERSION, (unsigned)vin);
  else
    snprintf(t, sizeof(t), "MeshSonar %s\nMeshCore %s", MS_FW_VERSION, MS_CORE_VERSION);
  lv_label_set_text(u_this, t);

  set_btn_colors(u_stable, !MSOta::beta());
  set_btn_colors(u_beta, MSOta::beta());
  set_btn_text(u_auto, MSOta::autoCheck() ? "Daily: on" : "Daily: off");
  bool wifi = MSWifi::connected();
  set_btn_text(u_check, s == MSOta::CHECKING ? "Checking..." : LV_SYMBOL_REFRESH "  Check now");
  lv_obj_set_style_bg_color(u_check, C(wifi && !busy ? C_ACCENT : C_SURF_HST), 0);

  bool show_bar = s == MSOta::DOWNLOADING || s == MSOta::RECEIVING || (s == MSOta::REBOOTING && pr > 0);
  show(u_bar, show_bar); show(u_pct, show_bar);
  if (show_bar) {
    lv_bar_set_value(u_bar, pr, LV_ANIM_OFF);
    lv_label_set_text_fmt(u_pct, "%d %%", pr);
  }

  const char* line = MSOta::stateText();
  if (!line[0]) {
    // the last over-the-air result, unless it is about another version (installed over USB since: stale and misleading)
    const char* r = MSOta::lastResult();
    bool stale = strncmp(r, "Updated to MeshSonar ", 21) == 0 && strncmp(r + 21, MS_FW_VERSION, strlen(MS_FW_VERSION)) != 0;
    if (!stale) line = r;
  }
  if (!line[0]) line = wifi ? MS_TAP " Check now to look for a newer version." : "Connect to Wi-Fi (Settings > Phone and Wi-Fi) to check for updates.";
  lv_label_set_text(u_status, line);

  show(u_restart, s == MSOta::READY);

  bool offer_vis = o.valid && !busy && s != MSOta::READY && s != MSOta::REBOOTING;
  show(u_offer, offer_vis);
  if (offer_vis) {
    if (o.newer) { char b[64]; snprintf(b, sizeof(b), "New: MeshSonar %s (%s) · %.1f MB", o.version, o.channel, o.size / 1048576.0); lv_label_set_text(u_offer_title, b); }
    else lv_label_set_text_fmt(u_offer_title, "Up to date · newest %s is %s", o.channel, o.version);
    if (o.newer && !o.allowed) {
      static char* n2 = nullptr;   // PSRAM: the notes can be long
      if (!n2) n2 = (char*)heap_caps_malloc(600, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
      if (!n2) { lv_label_set_text(u_offer_notes, o.notes); show(u_install, false); return; }
      snprintf(n2, 600, "This radio needs %s or newer first. Install it with the USB web flasher.\n\n%s", o.min_version, o.notes);
      lv_label_set_text(u_offer_notes, n2);
    } else {
      lv_label_set_text(u_offer_notes, o.notes[0] ? o.notes : "No notes for this build.");
    }
    show(u_install, o.newer && o.allowed);
  }

  if (s == MSOta::RECEIVING) lv_label_set_text(u_local, "Receiving firmware from a computer. Keep the radio powered.");
  else if (wifi) lv_label_set_text_fmt(u_local, "From a computer on this Wi-Fi: open  http://%s/update  and enter code  %s",
                                       MSWifi::ip().c_str(), MSWeb::code());
  else lv_label_set_text(u_local, "From a computer: connect the radio to Wi-Fi, then open its address /update in a browser.");
}

}  // namespace MSUI
