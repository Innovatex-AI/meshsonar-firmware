// MeshSonar touch UI (LVGL 9). Screens follow the MeshSonar Firmware mockups (320x240 landscape).
#include "MSUI.h"
#include "UITask.h"
#include "MSDisplay.h"
#include "MSTouch.h"
#include <lvgl.h>
#include <target.h>
#include <esp_heap_caps.h>
#include <time.h>
#include <math.h>

extern MyMesh the_mesh;

LV_FONT_DECLARE(ms_font_11);
LV_FONT_DECLARE(ms_font_13);
LV_FONT_DECLARE(ms_font_15b);
LV_FONT_DECLARE(ms_font_22c);
LV_FONT_DECLARE(ms_font_52c);

namespace MSUI {

// ---- MeshSonar app palette (theme.dart, dark) ----
static const uint32_t C_BG = 0x0A1620, C_SURF = 0x0F1E2A, C_SURF_HI = 0x152836, C_SURF_HST = 0x1D3343;
static const uint32_t C_OUTLINE = 0x5D7A8A, C_OUTLINE_V = 0x263E4E, C_TEXT = 0xE8F1F4, C_MUTED = 0x9FB6C2;
static const uint32_t C_ACCENT = 0x3EE0CF, C_ON_ACCENT = 0x00201C, C_ACCENT_CT = 0x0E4B47, C_ON_ACCENT_CT = 0xA8F5EB;
static const uint32_t C_DANGER = 0xFF6B5B, C_BEACON = 0xFFB547;

static UITask* T = nullptr;
static MSDisplay* D = nullptr;
static MSTouch TOUCH;
static lv_display_t* disp = nullptr;
static lv_indev_t* indev = nullptr;

// injected taps from the serial console
static volatile int inj_x = -1, inj_y = -1;
static volatile uint32_t inj_until = 0;
static bool touch_log = false;

// screen power
static uint32_t last_activity = 0;
static bool screen_off = false;
static const uint32_t SCREEN_TIMEOUT_MS = 60000;

// ---- UI objects ----
static lv_obj_t* scr;
static lv_obj_t* status_time; static lv_obj_t* status_icons; static lv_obj_t* status_ble;
static lv_obj_t* nav; static lv_obj_t* nav_btn[5]; static lv_obj_t* nav_badge;
static lv_obj_t* pages[P_COUNT];
static Page cur_page = P_HOME, back_page = P_CHATS;

// home
static lv_obj_t *h_name, *h_preset, *h_chip, *h_chip_lbl, *h_unread, *h_heard, *h_contacts, *h_last_peer, *h_last_text, *h_last_when, *h_gps, *h_batt;
// chats
static lv_obj_t* c_list;
// thread
static lv_obj_t *t_title, *t_sub, *t_list;
static int t_kind = 0; static uint8_t t_key[6];
static char t_name[32];
// compose overlay
static lv_obj_t *k_overlay, *k_ta, *k_kb, *k_to;
// nodes
static lv_obj_t *n_list, *n_tab_c, *n_tab_h; static int n_mode = 0;
// map
static lv_obj_t *m_canvas_box, *m_info;
// more
static lv_obj_t* mo_ble_lbl; static lv_obj_t* mo_bright_lbl;
// info
static lv_obj_t* i_text;

static uint32_t last_seq = 0, last_refresh = 0, last_status = 0;

// ------------------------------------------------------------------ helpers
static lv_color_t C(uint32_t hex) { return lv_color_hex(hex); }

static lv_obj_t* box(lv_obj_t* parent, int w, int h, uint32_t bg, int radius = 0) {
  lv_obj_t* o = lv_obj_create(parent);
  lv_obj_remove_style_all(o);
  lv_obj_set_size(o, w, h);
  if (bg != 0xFFFFFFFF) { lv_obj_set_style_bg_color(o, C(bg), 0); lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0); }
  lv_obj_set_style_radius(o, radius, 0);
  lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
  return o;
}

static lv_obj_t* card(lv_obj_t* parent, int w, int h) {
  lv_obj_t* o = box(parent, w, h, C_SURF, 8);
  lv_obj_set_style_border_color(o, C(C_OUTLINE_V), 0);
  lv_obj_set_style_border_width(o, 1, 0);
  return o;
}

static lv_obj_t* label(lv_obj_t* parent, const lv_font_t* f, uint32_t color, const char* txt) {
  lv_obj_t* l = lv_label_create(parent);
  lv_obj_set_style_text_font(l, f, 0);
  lv_obj_set_style_text_color(l, C(color), 0);
  lv_label_set_text(l, txt);
  return l;
}

static void flex(lv_obj_t* o, lv_flex_flow_t flow, int gap, lv_flex_align_t main = LV_FLEX_ALIGN_START,
                 lv_flex_align_t cross = LV_FLEX_ALIGN_CENTER) {
  lv_obj_set_flex_flow(o, flow);
  lv_obj_set_flex_align(o, main, cross, cross);
  lv_obj_set_style_pad_row(o, gap, 0);
  lv_obj_set_style_pad_column(o, gap, 0);
}

static lv_obj_t* button(lv_obj_t* parent, int w, int h, uint32_t bg, uint32_t fg, const char* txt, lv_event_cb_t cb, void* ud) {
  lv_obj_t* b = box(parent, w, h, bg, 7);
  lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_bg_color(b, C(C_SURF_HST), LV_STATE_PRESSED);
  if (txt) { lv_obj_t* l = label(b, &ms_font_13, fg, txt); lv_obj_center(l); }
  if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
  return b;
}

static void fmt_age(char* out, size_t n, uint32_t then) {
  uint32_t now = rtc_clock.getCurrentTime();
  if (then == 0 || now < then) { snprintf(out, n, "now"); return; }
  uint32_t d = now - then;
  if (d < 60) snprintf(out, n, "%us", (unsigned)d);
  else if (d < 3600) snprintf(out, n, "%um", (unsigned)(d / 60));
  else if (d < 86400) snprintf(out, n, "%uh", (unsigned)(d / 3600));
  else snprintf(out, n, "%ud", (unsigned)(d / 86400));
}

static void fmt_clock(char* out, size_t n, uint32_t t) {
  if (t < 1700000000UL) { snprintf(out, n, "--:--"); return; }
  time_t tt = t; struct tm lt; localtime_r(&tt, &lt);
  snprintf(out, n, "%02d:%02d", lt.tm_hour, lt.tm_min);
}

static int batt_pct() {
  int mv = T->board()->getBattMilliVolts();
  int p = (mv - 3300) * 100 / (4150 - 3300);
  return p < 0 ? 0 : (p > 100 ? 100 : p);
}

static void wake() {
  last_activity = millis();
  if (screen_off) { screen_off = false; D->turnOn(); lv_obj_invalidate(scr); }
}

// ------------------------------------------------------------------ LVGL glue
static void flush_cb(lv_display_t* d, const lv_area_t* a, uint8_t* px) {
  D->pushPixels(a->x1, a->y1, lv_area_get_width(a), lv_area_get_height(a), (const uint16_t*)px);
  lv_display_flush_ready(d);
}

static void touch_cb(lv_indev_t* i, lv_indev_data_t* data) {
  (void)i;
  if (inj_x >= 0 && millis() < inj_until) {
    data->point.x = inj_x; data->point.y = inj_y; data->state = LV_INDEV_STATE_PRESSED;
    wake();
    return;
  }
  if (inj_x >= 0) { inj_x = -1; data->state = LV_INDEV_STATE_RELEASED; return; }
  int x = -1, y = -1;
  bool down = TOUCH.read(x, y);
  if (touch_log) {
    // print whenever the controller's raw report or the INT line changes, whatever the parse said
    static uint8_t prev[8]; static int prev_int = -1;
    const uint8_t* r = TOUCH.lastRaw();
    int irq = digitalRead(PIN_TOUCH_INT);
    if (memcmp(prev, r, 8) != 0 || irq != prev_int) {
      memcpy(prev, r, 8); prev_int = irq;
      Serial.printf("TOUCH %s x=%d y=%d int=%d raw=%02X %02X %02X %02X %02X %02X %02X %02X\n", down ? "down" : "up",
                    x, y, irq, r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7]);
    }
  }
  if (down) {
    bool was_off = screen_off;
    wake();
    if (was_off) { data->state = LV_INDEV_STATE_RELEASED; return; }   // first touch only wakes the screen
    data->point.x = x; data->point.y = y; data->state = LV_INDEV_STATE_PRESSED;
  } else {
    data->state = LV_INDEV_STATE_RELEASED;
  }
}

static uint32_t tick_cb() { return millis(); }

// ------------------------------------------------------------------ navigation
static void nav_cb(lv_event_t* e) { showPage((Page)(intptr_t)lv_event_get_user_data(e)); }

static const Page NAV_PAGES[5] = { P_HOME, P_CHATS, P_MAP, P_NODES, P_MORE };

static void refresh_page(Page p);

void showPage(Page p) {
  for (int i = 0; i < P_COUNT; i++) if (pages[i]) lv_obj_add_flag(pages[i], LV_OBJ_FLAG_HIDDEN);
  lv_obj_remove_flag(pages[p], LV_OBJ_FLAG_HIDDEN);
  bool full = (p == P_THREAD || p == P_INFO);
  if (full) lv_obj_add_flag(nav, LV_OBJ_FLAG_HIDDEN); else lv_obj_remove_flag(nav, LV_OBJ_FLAG_HIDDEN);
  for (int i = 0; i < 5; i++) {
    lv_obj_t* l = lv_obj_get_child(nav_btn[i], 0);
    lv_obj_set_style_text_color(l, C(NAV_PAGES[i] == p ? C_ACCENT : C_MUTED), 0);
  }
  if (p == P_CHATS || p == P_THREAD) T->markRead();
  cur_page = p;
  refresh_page(p);
}

bool pageByName(const char* n) {
  static const char* names[P_COUNT] = { "home", "chats", "thread", "nodes", "map", "more", "info" };
  for (int i = 0; i < P_COUNT; i++) if (strcmp(n, names[i]) == 0) { showPage((Page)i); return true; }
  return false;
}

static lv_obj_t* make_page(bool full) {
  lv_obj_t* p = box(scr, 320, full ? 222 : 186, C_BG);
  lv_obj_set_pos(p, 0, 18);
  lv_obj_add_flag(p, LV_OBJ_FLAG_HIDDEN);
  return p;
}

static lv_obj_t* header(lv_obj_t* page, const char* title, Page back, lv_obj_t** title_out, lv_obj_t** sub_out) {
  lv_obj_t* h = box(page, 320, 32, C_SURF);
  lv_obj_set_style_border_side(h, LV_BORDER_SIDE_BOTTOM, 0);
  lv_obj_set_style_border_color(h, C(C_OUTLINE_V), 0);
  lv_obj_set_style_border_width(h, 1, 0);
  lv_obj_t* b = button(h, 36, 30, C_SURF, C_TEXT, LV_SYMBOL_LEFT, nav_cb, (void*)(intptr_t)back);
  lv_obj_align(b, LV_ALIGN_LEFT_MID, 2, 0);
  lv_obj_t* col = box(h, 270, 30, 0xFFFFFFFF);
  lv_obj_align(col, LV_ALIGN_LEFT_MID, 40, 0);
  flex(col, LV_FLEX_FLOW_COLUMN, 0, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START);
  lv_obj_t* t = label(col, &ms_font_15b, C_TEXT, title);
  lv_obj_t* s = label(col, &ms_font_11, C_MUTED, "");
  if (title_out) *title_out = t;
  if (sub_out) *sub_out = s;
  return h;
}

static lv_obj_t* scroll_list(lv_obj_t* parent, int w, int h) {
  lv_obj_t* l = box(parent, w, h, 0xFFFFFFFF);
  lv_obj_add_flag(l, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(l, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(l, LV_SCROLLBAR_MODE_OFF);
  flex(l, LV_FLEX_FLOW_COLUMN, 0, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  return l;
}

// ------------------------------------------------------------------ status bar and nav
static void build_chrome() {
  lv_obj_t* sb = box(scr, 320, 18, C_BG);
  status_time = label(sb, &ms_font_11, C_TEXT, "--:--");
  lv_obj_align(status_time, LV_ALIGN_LEFT_MID, 6, 0);
  status_icons = label(sb, &ms_font_11, C_MUTED, "");
  lv_obj_align(status_icons, LV_ALIGN_RIGHT_MID, -6, 0);
  status_ble = label(sb, &ms_font_11, C_MUTED, "");

  nav = box(scr, 320, 36, C_SURF);
  lv_obj_set_pos(nav, 0, 204);
  lv_obj_set_style_border_side(nav, LV_BORDER_SIDE_TOP, 0);
  lv_obj_set_style_border_color(nav, C(C_OUTLINE_V), 0);
  lv_obj_set_style_border_width(nav, 1, 0);
  static const char* names[5] = { LV_SYMBOL_HOME "\nHome", LV_SYMBOL_ENVELOPE "\nChats", LV_SYMBOL_GPS "\nMap", LV_SYMBOL_LIST "\nNodes", LV_SYMBOL_SETTINGS "\nMore" };
  for (int i = 0; i < 5; i++) {
    lv_obj_t* b = box(nav, 64, 36, 0xFFFFFFFF);
    lv_obj_set_pos(b, i * 64, 0);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(b, nav_cb, LV_EVENT_CLICKED, (void*)(intptr_t)NAV_PAGES[i]);
    lv_obj_t* l = label(b, &ms_font_11, C_MUTED, names[i]);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_line_space(l, -1, 0);
    lv_obj_center(l);
    nav_btn[i] = b;
  }
  nav_badge = box(nav, 16, 14, C_ACCENT, 7);
  lv_obj_set_pos(nav_badge, 64 + 38, 2);
  lv_obj_t* bl = label(nav_badge, &ms_font_11, C_ON_ACCENT, "0");
  lv_obj_center(bl);
  lv_obj_add_flag(nav_badge, LV_OBJ_FLAG_HIDDEN);
}

static void update_status() {
  char buf[64];
  fmt_clock(buf, sizeof(buf), rtc_clock.getCurrentTime());
  lv_label_set_text(status_time, buf);
  int p = batt_pct();
  const char* batt = p > 80 ? LV_SYMBOL_BATTERY_FULL : p > 55 ? LV_SYMBOL_BATTERY_3 : p > 30 ? LV_SYMBOL_BATTERY_2 : p > 10 ? LV_SYMBOL_BATTERY_1 : LV_SYMBOL_BATTERY_EMPTY;
  bool gps = T->sensors() && T->sensors()->getLocationProvider() && T->sensors()->getLocationProvider()->isValid();
  snprintf(buf, sizeof(buf), "%s  %s %d%%", gps ? LV_SYMBOL_GPS : "", batt, p);
  lv_label_set_text(status_icons, buf);
  lv_obj_align(status_icons, LV_ALIGN_RIGHT_MID, -6, 0);
  lv_label_set_text(status_ble, T->bleOn() ? LV_SYMBOL_BLUETOOTH : "");
  lv_obj_set_style_text_color(status_ble, C(T->hasConnection() ? C_ACCENT : C_MUTED), 0);
  lv_obj_align_to(status_ble, status_icons, LV_ALIGN_OUT_LEFT_MID, -6, 0);

  int u = T->unread();
  if (u > 0 && cur_page != P_CHATS && cur_page != P_THREAD) {
    lv_label_set_text_fmt(lv_obj_get_child(nav_badge, 0), "%d", u > 99 ? 99 : u);
    lv_obj_remove_flag(nav_badge, LV_OBJ_FLAG_HIDDEN);
  } else {
    lv_obj_add_flag(nav_badge, LV_OBJ_FLAG_HIDDEN);
  }
}

// ------------------------------------------------------------------ home
static lv_obj_t* stat_tile(lv_obj_t* parent, const char* cap, lv_obj_t** val, Page target) {
  lv_obj_t* t = card(parent, 98, 54);
  lv_obj_add_flag(t, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(t, nav_cb, LV_EVENT_CLICKED, (void*)(intptr_t)target);
  lv_obj_t* c = label(t, &ms_font_11, C_MUTED, cap);
  lv_obj_align(c, LV_ALIGN_TOP_LEFT, 8, 5);
  *val = label(t, &ms_font_22c, C_TEXT, "0");
  lv_obj_align(*val, LV_ALIGN_BOTTOM_LEFT, 8, -3);
  return t;
}

static void build_home() {
  lv_obj_t* p = pages[P_HOME] = make_page(false);
  lv_obj_set_style_pad_all(p, 6, 0);
  flex(p, LV_FLEX_FLOW_COLUMN, 6, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

  lv_obj_t* id = card(p, 308, 46);
  h_name = label(id, &ms_font_15b, C_TEXT, "");
  lv_obj_align(h_name, LV_ALIGN_TOP_LEFT, 10, 4);
  h_preset = label(id, &ms_font_11, C_MUTED, "");
  lv_obj_align(h_preset, LV_ALIGN_BOTTOM_LEFT, 10, -5);
  h_chip = box(id, 110, 26, C_ACCENT_CT, 13);
  lv_obj_align(h_chip, LV_ALIGN_RIGHT_MID, -8, 0);
  h_chip_lbl = label(h_chip, &ms_font_11, C_ON_ACCENT_CT, "");
  lv_obj_center(h_chip_lbl);

  lv_obj_t* row = box(p, 308, 54, 0xFFFFFFFF);
  flex(row, LV_FLEX_FLOW_ROW, 7);
  stat_tile(row, "Unread", &h_unread, P_CHATS);
  stat_tile(row, "Heard 1 h", &h_heard, P_NODES);
  stat_tile(row, "Contacts", &h_contacts, P_NODES);
  lv_obj_set_style_text_color(h_unread, C(C_ACCENT), 0);

  lv_obj_t* row2 = box(p, 308, 62, 0xFFFFFFFF);
  flex(row2, LV_FLEX_FLOW_ROW, 6);
  lv_obj_t* last = card(row2, 184, 62);
  lv_obj_add_flag(last, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(last, nav_cb, LV_EVENT_CLICKED, (void*)(intptr_t)P_CHATS);
  h_last_when = label(last, &ms_font_11, C_MUTED, "Last message");
  lv_obj_align(h_last_when, LV_ALIGN_TOP_LEFT, 9, 4);
  h_last_peer = label(last, &ms_font_13, C_TEXT, "No messages yet");
  lv_obj_align(h_last_peer, LV_ALIGN_TOP_LEFT, 9, 19);
  h_last_text = label(last, &ms_font_11, C_MUTED, "");
  lv_obj_set_width(h_last_text, 166);
  lv_label_set_long_mode(h_last_text, LV_LABEL_LONG_DOT);
  lv_obj_align(h_last_text, LV_ALIGN_TOP_LEFT, 9, 38);

  lv_obj_t* g = card(row2, 118, 62);
  lv_obj_t* gc = label(g, &ms_font_11, C_MUTED, "GPS and battery");
  lv_obj_align(gc, LV_ALIGN_TOP_LEFT, 8, 4);
  h_gps = label(g, &ms_font_11, C_TEXT, "");
  lv_obj_align(h_gps, LV_ALIGN_TOP_LEFT, 8, 20);
  h_batt = label(g, &ms_font_13, C_TEXT, "");
  lv_obj_align(h_batt, LV_ALIGN_BOTTOM_LEFT, 8, -4);
}

static int heard_last_hour() {
  AdvertPath ap[16];
  int n = the_mesh.getRecentlyHeard(ap, 16);
  uint32_t now = rtc_clock.getCurrentTime();
  int c = 0;
  for (int i = 0; i < n; i++) if (ap[i].recv_timestamp && now - ap[i].recv_timestamp < 3600) c++;
  return c;
}

static void refresh_home() {
  NodePrefs* pr = T->prefs();
  lv_label_set_text(h_name, pr->node_name);
  char buf[96];
  snprintf(buf, sizeof(buf), "%.3f MHz · SF%d · BW%g · CR%d", pr->freq, pr->sf, pr->bw, pr->cr);
  lv_label_set_text(h_preset, buf);
  if (T->hasConnection()) lv_label_set_text(h_chip_lbl, LV_SYMBOL_BLUETOOTH " App connected");
  else if (T->bleOn()) lv_label_set_text_fmt(h_chip_lbl, "BLE PIN %06u", (unsigned)the_mesh.getBLEPin());
  else lv_label_set_text(h_chip_lbl, "Bluetooth off");
  lv_label_set_text_fmt(h_unread, "%d", T->unread());
  lv_label_set_text_fmt(h_heard, "%d", heard_last_hour());
  lv_label_set_text_fmt(h_contacts, "%d", the_mesh.getNumContacts());

  const MSMessage* m = T->message(T->messageCount() - 1);
  if (m) {
    char age[12]; fmt_age(age, sizeof(age), m->ts);
    lv_label_set_text_fmt(h_last_when, "Last message · %s", age);
    lv_label_set_text(h_last_peer, m->peer);
    lv_label_set_text(h_last_text, m->text);
  }
  LocationProvider* lp = T->sensors() ? T->sensors()->getLocationProvider() : nullptr;
  if (lp && lp->isValid()) snprintf(buf, sizeof(buf), "%.4f, %.4f", lp->getLatitude() / 1e6, lp->getLongitude() / 1e6);
  else snprintf(buf, sizeof(buf), T->prefs()->gps_enabled ? "GPS searching" : "GPS off");
  lv_label_set_text(h_gps, buf);
  lv_label_set_text_fmt(h_batt, "%d%% · %.2f V", batt_pct(), T->board()->getBattMilliVolts() / 1000.0f);
}

// ------------------------------------------------------------------ chats and thread
struct Conv { int kind; uint8_t key[6]; char name[32]; char last[80]; uint32_t ts; };

static void open_thread(int kind, const uint8_t* key, const char* name) {
  t_kind = kind; memcpy(t_key, key, 6); strncpy(t_name, name, sizeof(t_name) - 1);
  back_page = cur_page == P_THREAD ? back_page : cur_page;
  showPage(P_THREAD);
}

static void conv_cb(lv_event_t* e) {
  Conv* c = (Conv*) lv_event_get_user_data(e);
  open_thread(c->kind, c->key, c->name);
}

static Conv convs[16];
static int conv_n = 0;

static void collect_convs() {
  conv_n = 0;
  for (int i = T->messageCount() - 1; i >= 0 && conv_n < 16; i--) {
    const MSMessage* m = T->message(i);
    int kind = (m->kind <= 1) ? 0 : 1;
    bool seen = false;
    for (int j = 0; j < conv_n; j++) {
      if (convs[j].kind == kind && (kind == 0 ? memcmp(convs[j].key, m->key, 6) == 0 : convs[j].key[0] == m->key[0])) { seen = true; break; }
    }
    if (seen) continue;
    Conv& c = convs[conv_n++];
    c.kind = kind; memcpy(c.key, m->key, 6); strncpy(c.name, m->peer, 31); c.name[31] = 0;
    snprintf(c.last, sizeof(c.last), "%s%s", (m->kind == 1 || m->kind == 3) ? "You: " : "", m->text);
    c.ts = m->ts;
  }
  // channels with no traffic yet are still listed so a first message can be sent
  for (int i = 0; i < MAX_GROUP_CHANNELS && conv_n < 16; i++) {
    ChannelDetails d;
    if (!the_mesh.getChannel(i, d) || d.name[0] == 0) continue;
    bool seen = false;
    for (int j = 0; j < conv_n; j++) if (convs[j].kind == 1 && convs[j].key[0] == i) seen = true;
    if (seen) continue;
    Conv& c = convs[conv_n++];
    c.kind = 1; memset(c.key, 0, 6); c.key[0] = i; strncpy(c.name, d.name, 31); c.name[31] = 0;
    snprintf(c.last, sizeof(c.last), "No messages yet"); c.ts = 0;
  }
}

static lv_obj_t* list_row(lv_obj_t* list, const char* tag, uint32_t tag_bg, uint32_t tag_fg, const char* title, const char* sub, const char* right) {
  lv_obj_t* r = box(list, 320, 38, 0xFFFFFFFF);
  lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_bg_color(r, C(C_SURF_HI), LV_STATE_PRESSED);
  lv_obj_set_style_bg_opa(r, LV_OPA_COVER, LV_STATE_PRESSED);
  lv_obj_set_style_border_side(r, LV_BORDER_SIDE_BOTTOM, 0);
  lv_obj_set_style_border_color(r, C(C_SURF_HI), 0);
  lv_obj_set_style_border_width(r, 1, 0);
  lv_obj_t* tg = box(r, 28, 28, tag_bg, 6);
  lv_obj_align(tg, LV_ALIGN_LEFT_MID, 6, 0);
  lv_obj_t* tl = label(tg, &ms_font_11, tag_fg, tag); lv_obj_center(tl);
  lv_obj_t* t = label(r, &ms_font_13, C_TEXT, title);
  lv_obj_set_width(t, 220); lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
  lv_obj_align(t, LV_ALIGN_TOP_LEFT, 42, 3);
  lv_obj_t* s = label(r, &ms_font_11, C_MUTED, sub);
  lv_obj_set_width(s, 230); lv_label_set_long_mode(s, LV_LABEL_LONG_DOT);
  lv_obj_align(s, LV_ALIGN_BOTTOM_LEFT, 42, -3);
  if (right) { lv_obj_t* rl = label(r, &ms_font_11, C_MUTED, right); lv_obj_align(rl, LV_ALIGN_RIGHT_MID, -8, 0); }
  return r;
}

static void build_chats() {
  lv_obj_t* p = pages[P_CHATS] = make_page(false);
  lv_obj_t* h = box(p, 320, 28, C_BG);
  lv_obj_t* t = label(h, &ms_font_15b, C_TEXT, "Chats");
  lv_obj_align(t, LV_ALIGN_LEFT_MID, 8, 0);
  c_list = scroll_list(p, 320, 158);
  lv_obj_set_pos(c_list, 0, 28);
}

static void refresh_chats() {
  collect_convs();
  lv_obj_clean(c_list);
  if (conv_n == 0) {
    lv_obj_t* l = label(c_list, &ms_font_13, C_MUTED, "No chats yet. Messages and channels show here.");
    lv_obj_set_style_pad_all(l, 10, 0);
  }
  for (int i = 0; i < conv_n; i++) {
    Conv& c = convs[i];
    char age[12]; fmt_age(age, sizeof(age), c.ts);
    char tag[4];
    if (c.kind == 1) snprintf(tag, sizeof(tag), "#");
    else snprintf(tag, sizeof(tag), "%c%c", c.name[0] ? c.name[0] : '?', c.name[1] && c.name[1] != ' ' ? c.name[1] : ' ');
    lv_obj_t* r = list_row(c_list, tag, c.kind == 1 ? C_ACCENT_CT : C_SURF_HST, c.kind == 1 ? C_ON_ACCENT_CT : C_TEXT, c.name, c.last, c.ts ? age : "");
    lv_obj_add_event_cb(r, conv_cb, LV_EVENT_CLICKED, &convs[i]);
  }
}

static void compose_open(lv_event_t* e);

static void build_thread() {
  lv_obj_t* p = pages[P_THREAD] = make_page(true);
  lv_obj_t* hb = header(p, "", P_CHATS, &t_title, &t_sub);
  // the back button goes to wherever the thread was opened from
  lv_obj_t* back = lv_obj_get_child(hb, 0);
  lv_obj_remove_event_cb(back, nav_cb);
  lv_obj_add_event_cb(back, [](lv_event_t* e) { (void)e; showPage(back_page); }, LV_EVENT_CLICKED, nullptr);

  t_list = scroll_list(p, 320, 154);
  lv_obj_set_pos(t_list, 0, 32);
  lv_obj_set_style_pad_all(t_list, 6, 0);
  lv_obj_set_style_pad_row(t_list, 5, 0);

  lv_obj_t* bar = box(p, 320, 36, C_SURF);
  lv_obj_set_pos(bar, 0, 186);
  lv_obj_t* field = button(bar, 262, 28, C_SURF_HI, C_MUTED, nullptr, compose_open, nullptr);
  lv_obj_set_style_radius(field, 14, 0);
  lv_obj_align(field, LV_ALIGN_LEFT_MID, 6, 0);
  lv_obj_t* fl = label(field, &ms_font_13, C_MUTED, "Message");
  lv_obj_align(fl, LV_ALIGN_LEFT_MID, 10, 0);
  lv_obj_t* send = button(bar, 40, 28, C_ACCENT, C_ON_ACCENT, LV_SYMBOL_EDIT, compose_open, nullptr);
  lv_obj_set_style_radius(send, 14, 0);
  lv_obj_align(send, LV_ALIGN_RIGHT_MID, -6, 0);
}

static const char* status_text(const MSMessage* m, char* buf, size_t n) {
  char clk[8]; fmt_clock(clk, sizeof(clk), m->ts);
  switch (m->status) {
    case 0: snprintf(buf, n, "%s · sending", clk); break;
    case 1: snprintf(buf, n, "%s · sent by flood", clk); break;
    case 2: snprintf(buf, n, "%s · sent direct", clk); break;
    case 3: snprintf(buf, n, "%s · delivered %.1f s", clk, m->timeout_ms / 1000.0f); break;
    default: snprintf(buf, n, "%s · not delivered", clk); break;
  }
  return buf;
}

static void refresh_thread() {
  lv_label_set_text(t_title, t_name);
  if (t_kind == 0) {
    ContactInfo* c = the_mesh.lookupContactByPubKey(t_key, 6);
    if (c && c->out_path_len != 0xFF) lv_label_set_text_fmt(t_sub, "Direct path · %d hops", c->out_path_len & 63);
    else lv_label_set_text(t_sub, "No path yet · sends by flood");
  } else {
    lv_label_set_text(t_sub, "Channel");
  }
  lv_obj_clean(t_list);
  int shown = 0;
  for (int i = 0; i < T->messageCount(); i++) {
    const MSMessage* m = T->message(i);
    bool mine;
    if (t_kind == 0) { if (m->kind > 1 || memcmp(m->key, t_key, 6) != 0) continue; mine = m->kind == 1; }
    else { if (m->kind < 2 || m->key[0] != t_key[0]) continue; mine = m->kind == 3; }
    lv_obj_t* rowb = box(t_list, 308, LV_SIZE_CONTENT, 0xFFFFFFFF);
    flex(rowb, LV_FLEX_FLOW_ROW, 0, mine ? LV_FLEX_ALIGN_END : LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_t* b = box(rowb, LV_SIZE_CONTENT, LV_SIZE_CONTENT, mine ? C_ACCENT_CT : C_SURF_HI, 10);
    lv_obj_set_style_max_width(b, 236, 0);
    lv_obj_set_style_pad_hor(b, 8, 0);
    lv_obj_set_style_pad_ver(b, 5, 0);
    flex(b, LV_FLEX_FLOW_COLUMN, 1, LV_FLEX_ALIGN_START, mine ? LV_FLEX_ALIGN_END : LV_FLEX_ALIGN_START);
    lv_obj_t* tx = label(b, &ms_font_13, C_TEXT, m->text);
    lv_obj_set_style_max_width(tx, 220, 0);
    lv_label_set_long_mode(tx, LV_LABEL_LONG_WRAP);
    char meta[48];
    if (mine) status_text(m, meta, sizeof(meta));
    else { char clk[8]; fmt_clock(clk, sizeof(clk), m->ts); snprintf(meta, sizeof(meta), "%s · %.1f dB · %d hops", clk, m->snr4 / 4.0f, m->hops); }
    uint32_t mc = mine ? (m->status == 4 ? C_DANGER : (m->status == 3 ? C_ON_ACCENT_CT : C_BEACON)) : C_MUTED;
    label(b, &ms_font_11, mc, meta);
    shown++;
  }
  if (shown == 0) label(t_list, &ms_font_13, C_MUTED, "No messages yet. Tap Message to write one.");
  lv_obj_update_layout(t_list);
  lv_obj_scroll_to_y(t_list, LV_COORD_MAX, LV_ANIM_OFF);
}

// ------------------------------------------------------------------ compose overlay (on-screen keyboard)
static void compose_close() { lv_obj_add_flag(k_overlay, LV_OBJ_FLAG_HIDDEN); }

static void compose_send() {
  const char* txt = lv_textarea_get_text(k_ta);
  if (txt && *txt) {
    if (t_kind == 0) T->sendDM(t_key, txt); else T->sendChannel(t_key[0], txt);
  }
  lv_textarea_set_text(k_ta, "");
  compose_close();
  refresh_thread();
}

static void kb_cb(lv_event_t* e) {
  lv_event_code_t code = lv_event_get_code(e);
  if (code == LV_EVENT_READY) compose_send();
  else if (code == LV_EVENT_CANCEL) compose_close();
}

static void compose_open(lv_event_t* e) {
  (void)e;
  lv_label_set_text_fmt(k_to, "To %s", t_name);
  lv_obj_remove_flag(k_overlay, LV_OBJ_FLAG_HIDDEN);
  lv_obj_move_foreground(k_overlay);
}

static void build_compose() {
  k_overlay = box(scr, 320, 240, C_BG);
  lv_obj_add_flag(k_overlay, LV_OBJ_FLAG_HIDDEN);
  lv_obj_add_flag(k_overlay, LV_OBJ_FLAG_CLICKABLE);
  k_to = label(k_overlay, &ms_font_11, C_MUTED, "To");
  lv_obj_set_pos(k_to, 8, 4);
  k_ta = lv_textarea_create(k_overlay);
  lv_obj_set_size(k_ta, 308, 40);
  lv_obj_set_pos(k_ta, 6, 20);
  lv_textarea_set_max_length(k_ta, 150);
  lv_textarea_set_placeholder_text(k_ta, "Message");
  lv_obj_set_style_text_font(k_ta, &ms_font_13, 0);
  lv_obj_set_style_bg_color(k_ta, C(C_SURF_HI), 0);
  lv_obj_set_style_text_color(k_ta, C(C_TEXT), 0);
  lv_obj_set_style_border_color(k_ta, C(C_ACCENT), 0);
  lv_obj_set_style_pad_all(k_ta, 6, 0);
  k_kb = lv_keyboard_create(k_overlay);
  lv_obj_set_size(k_kb, 320, 176);
  lv_obj_align(k_kb, LV_ALIGN_BOTTOM_MID, 0, 0);
  lv_keyboard_set_textarea(k_kb, k_ta);
  lv_obj_set_style_bg_color(k_kb, C(C_SURF), 0);
  lv_obj_set_style_text_font(k_kb, &ms_font_13, 0);
  lv_obj_set_style_bg_color(k_kb, C(C_SURF_HST), LV_PART_ITEMS);
  lv_obj_set_style_text_color(k_kb, C(C_TEXT), LV_PART_ITEMS);
  lv_obj_set_style_border_width(k_kb, 0, LV_PART_ITEMS);
  lv_obj_set_style_pad_all(k_kb, 3, 0);
  lv_obj_set_style_pad_gap(k_kb, 3, 0);
  lv_obj_add_event_cb(k_kb, kb_cb, LV_EVENT_ALL, nullptr);
}

// ------------------------------------------------------------------ nodes
static ContactInfo* node_cache = nullptr;
static int node_n = 0;

static void node_cb(lv_event_t* e) {
  int i = (int)(intptr_t) lv_event_get_user_data(e);
  if (i < 0 || i >= node_n) return;
  open_thread(0, node_cache[i].id.pub_key, node_cache[i].name);
}

static void ntab_cb(lv_event_t* e) { n_mode = (int)(intptr_t) lv_event_get_user_data(e); refresh_page(P_NODES); }

static void build_nodes() {
  lv_obj_t* p = pages[P_NODES] = make_page(false);
  lv_obj_t* h = box(p, 320, 30, C_BG);
  n_tab_c = button(h, 96, 24, C_ACCENT, C_ON_ACCENT, "Contacts", ntab_cb, (void*)0);
  lv_obj_align(n_tab_c, LV_ALIGN_LEFT_MID, 6, 0);
  n_tab_h = button(h, 96, 24, C_SURF_HI, C_MUTED, "Heard", ntab_cb, (void*)1);
  lv_obj_align(n_tab_h, LV_ALIGN_LEFT_MID, 106, 0);
  lv_obj_t* adv = button(h, 96, 24, C_SURF_HI, C_ACCENT, LV_SYMBOL_UPLOAD " Advert", [](lv_event_t* e) {
    (void)e; the_mesh.advert();
  }, nullptr);
  lv_obj_align(adv, LV_ALIGN_RIGHT_MID, -6, 0);
  n_list = scroll_list(p, 320, 156);
  lv_obj_set_pos(n_list, 0, 30);
  node_cache = (ContactInfo*) heap_caps_calloc(MAX_CONTACTS, sizeof(ContactInfo), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

static const char* type_name(uint8_t t) {
  switch (t) { case ADV_TYPE_CHAT: return "Companion"; case ADV_TYPE_REPEATER: return "Repeater"; case ADV_TYPE_ROOM: return "Room"; case ADV_TYPE_SENSOR: return "Sensor"; default: return "Node"; }
}

static void refresh_nodes() {
  lv_obj_set_style_bg_color(n_tab_c, C(n_mode == 0 ? C_ACCENT : C_SURF_HI), 0);
  lv_obj_set_style_text_color(lv_obj_get_child(n_tab_c, 0), C(n_mode == 0 ? C_ON_ACCENT : C_MUTED), 0);
  lv_obj_set_style_bg_color(n_tab_h, C(n_mode == 1 ? C_ACCENT : C_SURF_HI), 0);
  lv_obj_set_style_text_color(lv_obj_get_child(n_tab_h, 0), C(n_mode == 1 ? C_ON_ACCENT : C_MUTED), 0);
  lv_obj_clean(n_list);
  char sub[64], age[12];
  if (n_mode == 0) {
    node_n = 0;
    ContactsIterator it = the_mesh.startContactsIterator();
    ContactInfo c;
    while (node_cache && node_n < MAX_CONTACTS && it.hasNext(&the_mesh, c)) node_cache[node_n++] = c;
    // newest first
    for (int i = 1; i < node_n; i++) for (int j = i; j > 0 && node_cache[j].lastmod > node_cache[j - 1].lastmod; j--) { ContactInfo t = node_cache[j]; node_cache[j] = node_cache[j - 1]; node_cache[j - 1] = t; }
    int shown = node_n < 40 ? node_n : 40;
    for (int i = 0; i < shown; i++) {
      ContactInfo& c2 = node_cache[i];
      const char* path = c2.out_path_len == 0xFF ? "no path" : (c2.out_path_len == 0 ? "direct" : "");
      if (c2.out_path_len != 0xFF && c2.out_path_len != 0) snprintf(sub, sizeof(sub), "%s · %d hops", type_name(c2.type), c2.out_path_len & 63);
      else snprintf(sub, sizeof(sub), "%s · %s", type_name(c2.type), path);
      fmt_age(age, sizeof(age), c2.lastmod);
      const char* tag = c2.type == ADV_TYPE_REPEATER ? "RPT" : c2.type == ADV_TYPE_ROOM ? "RM" : c2.type == ADV_TYPE_SENSOR ? "SN" : "";
      char tg[4];
      if (!*tag) { snprintf(tg, sizeof(tg), "%c%c", c2.name[0] ? c2.name[0] : '?', c2.name[1] && c2.name[1] != ' ' ? c2.name[1] : ' '); tag = tg; }
      uint32_t fg = c2.type == ADV_TYPE_REPEATER ? C_BEACON : (c2.type == ADV_TYPE_ROOM ? C_ACCENT : C_TEXT);
      lv_obj_t* r = list_row(n_list, tag, C_SURF_HI, fg, c2.name, sub, age);
      if (c2.type == ADV_TYPE_CHAT) lv_obj_add_event_cb(r, node_cb, LV_EVENT_CLICKED, (void*)(intptr_t)i);
    }
    if (node_n == 0) { lv_obj_t* l = label(n_list, &ms_font_13, C_MUTED, "No contacts yet. Nodes appear here when their adverts are heard."); lv_obj_set_width(l, 300); lv_obj_set_style_pad_all(l, 10, 0); }
  } else {
    AdvertPath ap[16];
    int n = the_mesh.getRecentlyHeard(ap, 16);
    for (int i = 0; i < n; i++) {
      if (ap[i].name[0] == 0) continue;
      snprintf(sub, sizeof(sub), "%d hops · %02X%02X%02X", ap[i].path_len & 63, ap[i].pubkey_prefix[0], ap[i].pubkey_prefix[1], ap[i].pubkey_prefix[2]);
      fmt_age(age, sizeof(age), ap[i].recv_timestamp);
      list_row(n_list, LV_SYMBOL_WIFI, C_SURF_HI, C_ACCENT, ap[i].name, sub, age);
    }
    if (n == 0) { lv_obj_t* l = label(n_list, &ms_font_13, C_MUTED, "Nothing heard yet."); lv_obj_set_style_pad_all(l, 10, 0); }
  }
}

// ------------------------------------------------------------------ map (no tiles yet: positions plotted around you)
static void build_map() {
  lv_obj_t* p = pages[P_MAP] = make_page(false);
  lv_obj_set_style_bg_color(p, C(0x0D1B26), 0);
  m_canvas_box = box(p, 320, 186, 0xFFFFFFFF);
  m_info = label(p, &ms_font_11, C_TEXT, "");
  lv_obj_set_style_bg_color(m_info, C(C_SURF), 0);
  lv_obj_set_style_bg_opa(m_info, LV_OPA_COVER, 0);
  lv_obj_set_style_pad_hor(m_info, 8, 0);
  lv_obj_set_style_pad_ver(m_info, 3, 0);
  lv_obj_set_style_radius(m_info, 10, 0);
  lv_obj_set_pos(m_info, 6, 6);
}

static void dot(lv_obj_t* parent, int x, int y, int r, uint32_t col, const char* name) {
  lv_obj_t* d = box(parent, r * 2, r * 2, col, r);
  lv_obj_set_pos(d, x - r, y - r);
  if (name) { lv_obj_t* l = label(parent, &ms_font_11, C_TEXT, name); lv_obj_set_pos(l, x + r + 3, y - 7); }
}

static void refresh_map() {
  lv_obj_clean(m_canvas_box);
  // range rings
  for (int r = 30; r <= 90; r += 30) {
    lv_obj_t* ring = box(m_canvas_box, r * 2, r * 2, 0xFFFFFFFF, r);
    lv_obj_set_style_border_color(ring, C(C_SURF_HST), 0);
    lv_obj_set_style_border_width(ring, 1, 0);
    lv_obj_set_pos(ring, 160 - r, 100 - r);
  }
  double lat0 = 0, lon0 = 0; bool have_me = false;
  LocationProvider* lp = T->sensors() ? T->sensors()->getLocationProvider() : nullptr;
  if (lp && lp->isValid()) { lat0 = lp->getLatitude() / 1e6; lon0 = lp->getLongitude() / 1e6; have_me = true; }
  else if (T->prefs()->node_lat != 0 || T->prefs()->node_lon != 0) { lat0 = T->prefs()->node_lat; lon0 = T->prefs()->node_lon; have_me = true; }

  int plotted = 0; double maxd = 1.0;
  ContactsIterator it = the_mesh.startContactsIterator();
  ContactInfo c;
  struct P { double dx, dy; uint8_t type; char name[16]; } pts[40]; int np = 0;
  while (it.hasNext(&the_mesh, c) && np < 40) {
    if (c.gps_lat == 0 && c.gps_lon == 0) continue;
    double la = c.gps_lat / 1e6, lo = c.gps_lon / 1e6;
    if (!have_me) { lat0 = la; lon0 = lo; have_me = true; }
    double dy = (la - lat0) * 111.32, dx = (lo - lon0) * 111.32 * cos(lat0 * M_PI / 180.0);
    double d = sqrt(dx * dx + dy * dy); if (d > maxd) maxd = d;
    pts[np].dx = dx; pts[np].dy = dy; pts[np].type = c.type; strncpy(pts[np].name, c.name, 15); pts[np].name[15] = 0; np++;
  }
  double scale = 88.0 / maxd;
  for (int i = 0; i < np; i++) {
    int x = 160 + (int)(pts[i].dx * scale), y = 100 - (int)(pts[i].dy * scale);
    dot(m_canvas_box, x, y, pts[i].type == ADV_TYPE_REPEATER ? 5 : 4, pts[i].type == ADV_TYPE_REPEATER ? C_BEACON : C_TEXT, pts[i].name);
    plotted++;
  }
  dot(m_canvas_box, 160, 100, 6, C_ACCENT, nullptr);
  lv_label_set_text_fmt(m_info, "%d nodes with a position · outer ring %.1f km", plotted, maxd);
  lv_obj_move_foreground(m_info);
}

// ------------------------------------------------------------------ more and info
static void more_cb(lv_event_t* e) {
  int id = (int)(intptr_t) lv_event_get_user_data(e);
  switch (id) {
    case 0: the_mesh.advert(); break;
    case 1: T->setBle(!T->bleOn()); break;
    case 2: { uint8_t b = D->getBrightness(); b = b >= 250 ? 40 : (b < 110 ? 120 : (b < 190 ? 200 : 255)); D->setBrightness(b); break; }
    case 3: screen_off = true; D->turnOff(); return;
    case 4: showPage(P_INFO); return;
    case 5: T->prefs()->gps_enabled = !T->prefs()->gps_enabled; the_mesh.applyGpsPrefs(); the_mesh.savePrefs(); break;
  }
  refresh_page(P_MORE);
}

static void build_more() {
  lv_obj_t* p = pages[P_MORE] = make_page(false);
  lv_obj_set_style_pad_all(p, 6, 0);
  lv_obj_t* ms = box(p, 308, 34, C_ACCENT_CT, 8);
  lv_obj_t* msl = label(ms, &ms_font_13, C_ON_ACCENT_CT, "MeshSonar  ·  uplink and wardrive come with Wi-Fi");
  lv_obj_align(msl, LV_ALIGN_LEFT_MID, 10, 0);
  lv_obj_t* grid = box(p, 308, 136, 0xFFFFFFFF);
  lv_obj_set_pos(grid, 0, 40);
  flex(grid, LV_FLEX_FLOW_ROW_WRAP, 6, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  static const char* names[6] = { LV_SYMBOL_UPLOAD "\nSend advert", LV_SYMBOL_BLUETOOTH "\nBluetooth", LV_SYMBOL_EYE_OPEN "\nBrightness",
                                  LV_SYMBOL_POWER "\nScreen off", LV_SYMBOL_LIST "\nDevice info", LV_SYMBOL_GPS "\nGPS" };
  for (int i = 0; i < 6; i++) {
    lv_obj_t* b = card(grid, 98, 64);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(b, C(C_SURF_HST), LV_STATE_PRESSED);
    lv_obj_add_event_cb(b, more_cb, LV_EVENT_CLICKED, (void*)(intptr_t)i);
    lv_obj_t* l = label(b, &ms_font_13, C_TEXT, names[i]);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(l, LV_ALIGN_CENTER, 0, -4);
    lv_obj_t* st = label(b, &ms_font_11, C_MUTED, "");
    lv_obj_align(st, LV_ALIGN_BOTTOM_MID, 0, -3);
    if (i == 1) mo_ble_lbl = st;
    if (i == 2) mo_bright_lbl = st;
    if (i == 5) lv_obj_set_user_data(b, st);
  }
}

static void refresh_more() {
  lv_label_set_text(mo_ble_lbl, T->bleOn() ? (T->hasConnection() ? "On · connected" : "On") : "Off");
  lv_label_set_text_fmt(mo_bright_lbl, "%d %%", D->getBrightness() * 100 / 255);
  lv_obj_t* grid = lv_obj_get_child(pages[P_MORE], 1);
  lv_obj_t* gps_btn = lv_obj_get_child(grid, 5);
  lv_obj_t* st = (lv_obj_t*) lv_obj_get_user_data(gps_btn);
  if (st) lv_label_set_text(st, T->prefs()->gps_enabled ? "On" : "Off");
}

static void build_info() {
  lv_obj_t* p = pages[P_INFO] = make_page(true);
  header(p, "Device info", P_MORE, nullptr, nullptr);
  lv_obj_t* l = scroll_list(p, 320, 190);
  lv_obj_set_pos(l, 0, 32);
  lv_obj_set_style_pad_all(l, 8, 0);
  i_text = label(l, &ms_font_13, C_TEXT, "");
  lv_obj_set_width(i_text, 300);
  lv_label_set_long_mode(i_text, LV_LABEL_LONG_WRAP);
}

static void refresh_info() {
  NodePrefs* pr = T->prefs();
  const uint8_t* pk = the_mesh.self_id.pub_key;
  char buf[600];
  snprintf(buf, sizeof(buf),
    "MeshSonar firmware %s\nMeshCore core companion-v1.18.0 (unchanged)\n\n"
    "Name: %s\nKey: %02X%02X%02X%02X%02X%02X...\nRadio: %.3f MHz, BW %g kHz, SF%d, CR%d, %d dBm\n"
    "Bluetooth: %s, PIN %06u\nBattery: %.2f V (%d %%)\nContacts: %d of %d\n"
    "Uptime: %lu min\nFree heap: %u KB, PSRAM: %u KB\nTouch: %s (I2C 0x%02X)",
    MS_FW_VERSION, pr->node_name, pk[0], pk[1], pk[2], pk[3], pk[4], pk[5],
    pr->freq, pr->bw, pr->sf, pr->cr, pr->tx_power_dbm,
    T->bleOn() ? (T->hasConnection() ? "on, connected" : "on") : "off", (unsigned)the_mesh.getBLEPin(),
    T->board()->getBattMilliVolts() / 1000.0f, batt_pct(), the_mesh.getNumContacts(), MAX_CONTACTS,
    (unsigned long)(millis() / 60000), (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
    (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024),
    TOUCH.isOk() ? "found" : "not found", TOUCH.address());
  lv_label_set_text(i_text, buf);
}

// ------------------------------------------------------------------ refresh dispatch
static void refresh_page(Page p) {
  switch (p) {
    case P_HOME: refresh_home(); break;
    case P_CHATS: refresh_chats(); break;
    case P_THREAD: refresh_thread(); break;
    case P_NODES: refresh_nodes(); break;
    case P_MAP: refresh_map(); break;
    case P_MORE: refresh_more(); break;
    case P_INFO: refresh_info(); break;
    default: break;
  }
}

void onEvent(Event e) {
  (void)e;
  // a new message wakes the screen briefly so it can be seen
  if (e == EV_MESSAGE) last_activity = millis();
}

// ------------------------------------------------------------------ public
void begin(UITask* task, MSDisplay* display) {
  T = task; D = display;
  if (!D->isOn()) D->begin();
  TOUCH.begin();

  lv_init();
  lv_tick_set_cb(tick_cb);
  disp = lv_display_create(320, 240);
  lv_display_set_flush_cb(disp, flush_cb);
  const size_t buf_px = 320 * 24;
  void* b1 = heap_caps_malloc(buf_px * 2, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
  void* b2 = heap_caps_malloc(buf_px * 2, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
  lv_display_set_buffers(disp, b1, b2, buf_px * 2, LV_DISPLAY_RENDER_MODE_PARTIAL);
  lv_theme_t* th = lv_theme_default_init(disp, C(C_ACCENT), C(C_BEACON), true, &ms_font_13);
  lv_display_set_theme(disp, th);

  indev = lv_indev_create();
  lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
  lv_indev_set_read_cb(indev, touch_cb);

  scr = lv_screen_active();
  lv_obj_set_style_bg_color(scr, C(C_BG), 0);
  lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
  build_chrome();
  build_home(); build_chats(); build_thread(); build_nodes(); build_map(); build_more(); build_info();
  build_compose();
  showPage(P_HOME);
  update_status();
  last_activity = millis();
}

void loop() {
  uint32_t now = millis();
  if (digitalRead(PIN_USER_BTN) == LOW) wake();
  if (!screen_off && now - last_activity > SCREEN_TIMEOUT_MS && lv_obj_has_flag(k_overlay, LV_OBJ_FLAG_HIDDEN)) {
    screen_off = true; D->turnOff();
  }
  if (now - last_status > 1000) { last_status = now; update_status(); }
  if (T->changeSeq() != last_seq && now - last_refresh > 300) {
    last_seq = T->changeSeq(); last_refresh = now;
    if (lv_obj_has_flag(k_overlay, LV_OBJ_FLAG_HIDDEN)) refresh_page(cur_page);
  } else if (now - last_refresh > 5000 && cur_page != P_THREAD) {
    last_refresh = now;
    if (lv_obj_has_flag(k_overlay, LV_OBJ_FLAG_HIDDEN)) refresh_page(cur_page);
  }
  lv_timer_handler();
}

void injectTap(int x, int y, uint32_t hold_ms) { inj_x = x; inj_y = y; inj_until = millis() + hold_ms; }
MSTouch* touch() { return &TOUCH; }
void setTouchLog(bool on) { touch_log = on; }

void screenshot() {
  lv_refr_now(disp);
  lv_draw_buf_t* snap = lv_snapshot_take(scr, LV_COLOR_FORMAT_RGB565);
  if (!snap) { Serial.println("SHOT ERR"); return; }
  if (!lv_obj_has_flag(k_overlay, LV_OBJ_FLAG_HIDDEN)) {
    lv_draw_buf_destroy(snap);
    snap = lv_snapshot_take(k_overlay, LV_COLOR_FORMAT_RGB565);
    if (!snap) { Serial.println("SHOT ERR"); return; }
  }
  uint32_t w = snap->header.w, h = snap->header.h, stride = snap->header.stride;
  Serial.printf("SHOT %u %u %u\n", (unsigned)w, (unsigned)h, (unsigned)stride);
  const uint8_t* d = snap->data;
  size_t total = (size_t)stride * h;
  for (size_t off = 0; off < total; off += 1024) {
    size_t n = total - off < 1024 ? total - off : 1024;
    Serial.write(d + off, n);
  }
  Serial.flush();
  Serial.println("\nEND");
  lv_draw_buf_destroy(snap);
}

}  // namespace MSUI
