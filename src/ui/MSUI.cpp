// MeshSonar touch UI (LVGL 9). Screens follow the MeshSonar Firmware mockups. Works in all four orientations:
// LVGL rotates the frame in software and maps touches through the same rotation, so touch always follows the UI.
#include "MSUIPriv.h"
#include "MSCmd.h"
#include "MSTouch.h"
#include "MSImu.h"
#include "MSMapPack.h"
#include "MSWifi.h"
#include "MSUplink.h"
#include "MSOta.h"
#include "MSKeyboard.h"
#include "MSWebCon.h"
#include "MSRf.h"
#include <lvgl.h>
#include <src/draw/lv_draw_private.h>
#include <src/core/lv_obj_draw_private.h>
#include <src/core/lv_refr_private.h>
#include <src/display/lv_display_private.h>
#include <target.h>
#include <esp_heap_caps.h>
#include <Preferences.h>
#include <time.h>
#include <math.h>


namespace MSUI {

UITask* T = nullptr;
MSDisplay* D = nullptr;
static MSTouch TOUCH;
static MSImu IMU;
static lv_display_t* disp = nullptr;
static lv_indev_t* indev = nullptr;
static uint8_t* rot_buf = nullptr;

// current UI frame size (changes with rotation)
int SW = 320, SH = 240;

// rotation state
static int rot = 0;               // 0..3 quarter turns
static bool rot_locked = false;
static uint8_t rot_map[4] = { 1, 2, 3, 0 };   // IMU direction (+Y, -X, -Y, +X) -> quarter turns
static int imu_candidate = -1; static uint32_t imu_since = 0; static uint32_t imu_next = 0;
static bool imu_log = false;

// touch state
static volatile int inj_x = -1, inj_y = -1;
static volatile uint32_t inj_until = 0;
static int inj_x2 = -1, inj_y2 = -1; static uint32_t inj_start = 0, inj_len = 1;
static bool touch_log = false;
static bool finger_down = false;
static uint32_t last_touch_ms = 0;

// calibration
static bool calibrating = false;
static int cal_step = 0;
static float cal_raw[5][2];
static long cal_acc_x = 0, cal_acc_y = 0; static int cal_acc_n = 0;
static const int CAL_N = 5;
static const int CAL_T[CAL_N + 1][2] = { { 24, 24 }, { 296, 24 }, { 296, 216 }, { 24, 216 }, { 160, 120 }, { 230, 70 } };   // last = check tap
static int cal_retries = 0;
static lv_obj_t *cal_layer, *cal_target, *cal_text;

// screen power
uint32_t last_activity = 0;
static bool screen_off = false;

// ---- UI objects (rebuilt on rotation) ----
lv_obj_t* scr;
static lv_obj_t *status_time, *status_icons, *status_ble, *status_lock, *status_wifi;
static lv_obj_t* nav; static lv_obj_t* nav_btn[5]; static lv_obj_t* nav_badge;
lv_obj_t* pages[P_COUNT];
Page cur_page = P_HOME;
static lv_obj_t *h_name, *h_preset, *h_chip_lbl, *h_unread, *h_heard, *h_contacts, *h_last_peer, *h_last_text, *h_last_when, *h_gps, *h_batt;
static lv_obj_t *k_overlay, *k_ta, *k_kb, *k_to;
static lv_obj_t *mo_ble_lbl, *mo_bright_lbl, *mo_gps_lbl, *mo_rot_lbl, *mo_wifi_lbl;
static lv_obj_t* i_text;

static uint32_t last_seq = 0, last_list_refresh = 0, last_status = 0, last_label_refresh = 0;
bool list_dirty = true;

// ------------------------------------------------------------------ helpers
lv_color_t C(uint32_t hex) { return lv_color_hex(hex); }

lv_obj_t* box(lv_obj_t* parent, int w, int h, uint32_t bg, int radius) {
  lv_obj_t* o = lv_obj_create(parent);
  lv_obj_remove_style_all(o);
  lv_obj_set_size(o, w, h);
  if (bg != NONE) { lv_obj_set_style_bg_color(o, C(bg), 0); lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0); }
  lv_obj_set_style_radius(o, radius, 0);
  lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);   // plain containers must not swallow taps meant for their parent
  return o;
}

lv_obj_t* card(lv_obj_t* parent, int w, int h) {
  lv_obj_t* o = box(parent, w, h, C_SURF, 8);
  lv_obj_set_style_border_color(o, C(C_OUTLINE_V), 0);
  lv_obj_set_style_border_width(o, 1, 0);
  return o;
}

lv_obj_t* label(lv_obj_t* parent, const lv_font_t* f, uint32_t color, const char* txt) {
  lv_obj_t* l = lv_label_create(parent);
  lv_obj_set_style_text_font(l, f, 0);
  lv_obj_set_style_text_color(l, C(color), 0);
  lv_label_set_text(l, txt);
  return l;
}

void flex(lv_obj_t* o, lv_flex_flow_t flow, int gap, lv_flex_align_t main, lv_flex_align_t cross) {
  lv_obj_set_flex_flow(o, flow);
  lv_obj_set_flex_align(o, main, cross, cross);
  lv_obj_set_style_pad_row(o, gap, 0);
  lv_obj_set_style_pad_column(o, gap, 0);
}

void pressable(lv_obj_t* o) {
  lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_bg_color(o, C(C_SURF_HST), LV_STATE_PRESSED);
  lv_obj_set_style_bg_opa(o, LV_OPA_COVER, LV_STATE_PRESSED);
  lv_obj_set_ext_click_area(o, 4);
}

lv_obj_t* button(lv_obj_t* parent, int w, int h, uint32_t bg, uint32_t fg, const char* txt, lv_event_cb_t cb, void* ud) {
  lv_obj_t* b = box(parent, w, h, bg, 7);
  pressable(b);
  if (txt) { lv_obj_t* l = label(b, &ms_font_13, fg, txt); lv_obj_center(l); }
  if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
  return b;
}

void fmt_age(char* out, size_t n, uint32_t then) {
  uint32_t now = rtc_clock.getCurrentTime();
  if (then == 0 || now < then) { snprintf(out, n, "now"); return; }
  uint32_t d = now - then;
  if (d < 60) snprintf(out, n, "%us", (unsigned)d);
  else if (d < 3600) snprintf(out, n, "%um", (unsigned)(d / 60));
  else if (d < 86400) snprintf(out, n, "%uh", (unsigned)(d / 3600));
  else snprintf(out, n, "%ud", (unsigned)(d / 86400));
}

void fmt_clock(char* out, size_t n, uint32_t t) {
  if (t < 1700000000UL) { snprintf(out, n, "--:--"); return; }
  time_t tt = t; struct tm lt; localtime_r(&tt, &lt);
  snprintf(out, n, "%02d:%02d", lt.tm_hour, lt.tm_min);
}

static int batt_pct() { return batt_percent(T->board()->getBattMilliVolts()); }   // scale: Settings > Battery

// screen saver (Settings > When the screen times out: Dim clock): clock and unread on a dim screen instead of off
static lv_obj_t *ss_ov = nullptr, *ss_time, *ss_info;
static uint8_t ss_bright = 0;
static void saver_update() {
  if (!ss_ov) return;
  char b[8]; fmt_clock(b, sizeof(b), rtc_clock.getCurrentTime());
  lv_label_set_text(ss_time, b);
  int u = T->unread();
  if (u) lv_label_set_text_fmt(ss_info, LV_SYMBOL_ENVELOPE "  %d unread  ·  %d %%", u, batt_pct());
  else lv_label_set_text_fmt(ss_info, "No new messages  ·  %d %%", batt_pct());
}
static void saver_show() {
  if (ss_ov) lv_obj_delete(ss_ov);
  ss_ov = box(lv_layer_top(), SW, SH, 0x000000);
  ss_time = label(ss_ov, &ms_font_52c, C_MUTED, "--:--");
  lv_obj_align(ss_time, LV_ALIGN_CENTER, 0, -14);
  ss_info = label(ss_ov, &ms_font_13, C_MUTED, "");
  lv_obj_align(ss_info, LV_ALIGN_CENTER, 0, 30);
  saver_update();
  lv_obj_align(ss_info, LV_ALIGN_CENTER, 0, 30);
  ss_bright = D->getBrightness();
  D->setBrightness(12);
}
static void saver_hide() {
  if (!ss_ov) return;
  lv_obj_delete(ss_ov); ss_ov = nullptr;
  D->setBrightness(ss_bright ? ss_bright : 192);
}

static void wake() {
  last_activity = millis();
  if (screen_off) {
    screen_off = false;
    setCpuFrequencyMhz(240);
    if (ss_ov) saver_hide(); else D->turnOn();
    lock_show();
    lv_obj_invalidate(lv_screen_active());
  }
}

static void sleep_screen(bool force_off = false) {
  screen_off = true;
  lock_on_sleep();
  if (screensaver_on && !force_off && !calibrating) { saver_show(); return; }   // stays at full CPU speed while it draws
  D->turnOff();
  setCpuFrequencyMhz(80);   // MeshCore's normal V4 speed; the UI is idle
}
void ui_wake() { wake(); }
void ui_sleep() { sleep_screen(true); }

// ------------------------------------------------------------------ LVGL glue
static void flush_cb(lv_display_t* d, const lv_area_t* area, uint8_t* px) {
  lv_display_rotation_t r = lv_display_get_rotation(d);
  if (r == LV_DISPLAY_ROTATION_0) {
    D->pushPixels(area->x1, area->y1, lv_area_get_width(area), lv_area_get_height(area), (const uint16_t*)px);
  } else {
    lv_color_format_t cf = lv_display_get_color_format(d);
    int32_t w = lv_area_get_width(area), h = lv_area_get_height(area);
    lv_area_t a = *area;
    lv_display_rotate_area(d, &a);
    uint32_t src_stride = lv_draw_buf_width_to_stride(w, cf);
    uint32_t dst_stride = lv_draw_buf_width_to_stride(lv_area_get_width(&a), cf);
    lv_draw_sw_rotate(px, rot_buf, w, h, src_stride, dst_stride, r, cf);
    D->pushPixels(a.x1, a.y1, lv_area_get_width(&a), lv_area_get_height(&a), (const uint16_t*)rot_buf);
  }
  lv_display_flush_ready(d);
}

// base-frame (320x240) point for a point in the current UI frame
static void ui_to_base(int ux, int uy, int& bx, int& by) {
  switch (rot) {
    case 1: bx = uy; by = 239 - ux; break;
    case 2: bx = 319 - ux; by = 239 - uy; break;
    case 3: bx = 319 - uy; by = ux; break;
    default: bx = ux; by = uy; break;
  }
}

static void cal_feed(bool down, int nx, int ny);

static void touch_cb(lv_indev_t* i, lv_indev_data_t* data) {
  (void)i;
  if (inj_x >= 0 && millis() < inj_until) {
    int ux = inj_x, uy = inj_y;
    if (inj_x2 >= 0) {   // drag: move linearly from start to end over the hold time
      float f = (float)(millis() - inj_start) / inj_len; if (f > 1) f = 1;
      ux = inj_x + (int)((inj_x2 - inj_x) * f); uy = inj_y + (int)((inj_y2 - inj_y) * f);
    }
    int bx, by; ui_to_base(ux, uy, bx, by);
    data->point.x = bx; data->point.y = by; data->state = LV_INDEV_STATE_PRESSED;
    wake();
    return;
  }
  if (inj_x >= 0) { inj_x = -1; data->state = LV_INDEV_STATE_RELEASED; return; }

  if (calibrating) {
    int nx, ny;
    bool down = TOUCH.readRaw(nx, ny);
    cal_feed(down, nx, ny);
    data->state = LV_INDEV_STATE_RELEASED;
    return;
  }

  int x = -1, y = -1;
  bool down = TOUCH.read(x, y);
  if (touch_log) {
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
    last_touch_ms = millis();
    bool was_off = screen_off;
    wake();
    if (was_off) { finger_down = false; data->state = LV_INDEV_STATE_RELEASED; return; }   // a tap on a dark screen only wakes it
    finger_down = true;
    data->point.x = x; data->point.y = y; data->state = LV_INDEV_STATE_PRESSED;
  } else {
    finger_down = false;
    data->state = LV_INDEV_STATE_RELEASED;
  }
}

static uint32_t tick_cb() { return millis(); }

// ------------------------------------------------------------------ navigation
void nav_cb(lv_event_t* e) { showPage((Page)(intptr_t)lv_event_get_user_data(e)); }
static const Page NAV_PAGES[5] = { P_HOME, P_CHATS, P_MAP, P_NODES, P_MORE };
void refresh_page(Page p, bool lists);

void showPage(Page p) {
  for (int i = 0; i < P_COUNT; i++) if (pages[i]) lv_obj_add_flag(pages[i], LV_OBJ_FLAG_HIDDEN);
  lv_obj_remove_flag(pages[p], LV_OBJ_FLAG_HIDDEN);
  bool full = (p == P_THREAD || p == P_INFO || p == P_WIFI || p == P_SONAR || p == P_NEWCHAT || p == P_CONTACT || p == P_RFMON || p == P_RADIO || p == P_DISCOVER || p == P_SETTINGS || p == P_GPS || p == P_SENSORS || p == P_TERMINAL || p == P_SPECTRUM || p == P_PROBE || p == P_NOTIFY || p == P_APPS || p == P_APP || p == P_UPDATE || p == P_WEBCON || p == P_LINK);
  if (full) lv_obj_add_flag(nav, LV_OBJ_FLAG_HIDDEN); else lv_obj_remove_flag(nav, LV_OBJ_FLAG_HIDDEN);
  for (int i = 0; i < 5; i++)
    lv_obj_set_style_text_color(lv_obj_get_child(nav_btn[i], 0), C(NAV_PAGES[i] == p ? C_ACCENT : C_MUTED), 0);
  cur_page = p;
  refresh_page(p, true);
}

bool pageByName(const char* n) {
  static const char* names[P_COUNT] = { "home", "chats", "thread", "nodes", "map", "more", "info", "wifi", "sonar", "newchat", "contact", "tools", "rfmon", "radio", "discover", "settings", "gps", "sensors", "terminal", "spectrum", "probe", "notify", "apps", "app", "update", "webcon", "link" };
  for (int i = 0; i < P_COUNT; i++) if (strcmp(n, names[i]) == 0) { showPage((Page)i); return true; }
  return false;
}

lv_obj_t* make_page(bool full) {
  lv_obj_t* p = box(scr, SW, full ? FH() : CH(), C_BG);
  lv_obj_set_pos(p, 0, 18);
  lv_obj_add_flag(p, LV_OBJ_FLAG_HIDDEN);
  return p;
}

lv_obj_t* header(lv_obj_t* page, const char* title, lv_event_cb_t back_cb, void* back_ud, lv_obj_t** title_out, lv_obj_t** sub_out) {
  lv_obj_t* h = box(page, SW, 34, C_SURF);
  lv_obj_set_style_border_side(h, LV_BORDER_SIDE_BOTTOM, 0);
  lv_obj_set_style_border_color(h, C(C_OUTLINE_V), 0);
  lv_obj_set_style_border_width(h, 1, 0);
  lv_obj_t* b = button(h, 44, 34, C_SURF, C_TEXT, LV_SYMBOL_LEFT, back_cb, back_ud);
  lv_obj_align(b, LV_ALIGN_LEFT_MID, 0, 0);
  lv_obj_t* col = box(h, SW - 52, 32, NONE);
  lv_obj_align(col, LV_ALIGN_LEFT_MID, 46, 0);
  flex(col, LV_FLEX_FLOW_COLUMN, 0, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START);
  lv_obj_t* t = label(col, &ms_font_15b, C_TEXT, title);
  lv_obj_t* s = label(col, &ms_font_11, C_MUTED, "");
  if (title_out) *title_out = t;
  if (sub_out) *sub_out = s;
  return h;
}

lv_obj_t* scroll_list(lv_obj_t* parent, int w, int h) {
  lv_obj_t* l = box(parent, w, h, NONE);
  lv_obj_add_flag(l, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(l, LV_OBJ_FLAG_CLICKABLE);      // so a drag on empty list space scrolls
  lv_obj_set_scroll_dir(l, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(l, LV_SCROLLBAR_MODE_OFF);
  flex(l, LV_FLEX_FLOW_COLUMN, 0, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  return l;
}

lv_obj_t* list_row(lv_obj_t* list, const char* tag, uint32_t tag_bg, uint32_t tag_fg, const char* title, const char* sub, const char* right) {
  lv_obj_t* r = box(list, SW, 44, NONE);
  pressable(r);
  lv_obj_set_style_border_side(r, LV_BORDER_SIDE_BOTTOM, 0);
  lv_obj_set_style_border_color(r, C(C_SURF_HI), 0);
  lv_obj_set_style_border_width(r, 1, 0);
  lv_obj_t* tg = box(r, 32, 32, tag_bg, 7);
  lv_obj_align(tg, LV_ALIGN_LEFT_MID, 6, 0);
  lv_obj_t* tl = label(tg, &ms_font_11, tag_fg, tag); lv_obj_center(tl);
  int tw = SW - 46 - (right ? 48 : 8);
  lv_obj_t* t = label(r, &ms_font_13, C_TEXT, title);
  lv_obj_set_width(t, tw); lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
  lv_obj_align(t, LV_ALIGN_TOP_LEFT, 46, 4);
  lv_obj_t* s = label(r, &ms_font_11, C_MUTED, sub);
  lv_obj_set_width(s, tw); lv_label_set_long_mode(s, LV_LABEL_LONG_DOT);
  lv_obj_align(s, LV_ALIGN_BOTTOM_LEFT, 46, -4);
  if (right) { lv_obj_t* rl = label(r, &ms_font_11, C_MUTED, right); lv_obj_align(rl, LV_ALIGN_TOP_RIGHT, -8, 6); }
  return r;
}

const char* type_name(uint8_t t) {
  switch (t) { case ADV_TYPE_CHAT: return "Companion"; case ADV_TYPE_REPEATER: return "Repeater"; case ADV_TYPE_ROOM: return "Room"; case ADV_TYPE_SENSOR: return "Sensor"; default: return "Node"; }
}

void hex6(const uint8_t* k, char* out) { for (int i = 0; i < 6; i++) sprintf(out + 2 * i, "%02X", k[i]); }

// ------------------------------------------------------------------ banner for new messages
static lv_obj_t* toast_obj = nullptr;
static uint32_t toast_until = 0;
static int toast_kind = -1; static uint8_t toast_key[6]; static char toast_name[32];

static void toast_cb(lv_event_t* e) {
  (void)e;
  if (toast_obj) lv_obj_add_flag(toast_obj, LV_OBJ_FLAG_HIDDEN);
  toast_until = 0;
  if (toast_kind >= 0) open_thread(toast_kind, toast_key, toast_name);
}

void toast(const char* title, const char* text, int kind, const uint8_t* key, const char* name) {
  if (!toast_obj) {
    toast_obj = box(lv_layer_top(), 300, 48, C_SURF_HST, 10);
    lv_obj_set_style_border_color(toast_obj, C(C_ACCENT), 0);
    lv_obj_set_style_border_width(toast_obj, 1, 0);
    lv_obj_add_flag(toast_obj, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(toast_obj, toast_cb, LV_EVENT_CLICKED, nullptr);
    lv_obj_t* t = label(toast_obj, &ms_font_13, C_ACCENT, "");
    lv_obj_set_pos(t, 10, 4);
    lv_obj_t* b = label(toast_obj, &ms_font_11, C_TEXT, "");
    lv_obj_set_pos(b, 10, 25);
    lv_label_set_long_mode(b, LV_LABEL_LONG_DOT);
  }
  lv_obj_set_width(toast_obj, SW - 16);
  lv_obj_align(toast_obj, LV_ALIGN_TOP_MID, 0, 20);
  lv_obj_t* t = lv_obj_get_child(toast_obj, 0); lv_obj_t* b = lv_obj_get_child(toast_obj, 1);
  lv_obj_set_width(t, SW - 36); lv_label_set_long_mode(t, LV_LABEL_LONG_DOT); lv_obj_set_width(b, SW - 36);
  lv_label_set_text(t, title);
  lv_label_set_text(b, text);
  toast_kind = kind;
  if (key) memcpy(toast_key, key, 6);
  strncpy(toast_name, name ? name : "", sizeof(toast_name) - 1);
  lv_obj_remove_flag(toast_obj, LV_OBJ_FLAG_HIDDEN);
  lv_obj_move_foreground(toast_obj);
  toast_until = millis() + 5000;
}

void onIncoming(const MSMessage* m) {
  int ck0 = (m->kind == MK_CH_IN) ? 1 : 0;
  if (chat_muted(ck0, m->key)) return;                       // muted: counted as unread, no banner, no sound, screen stays as it is
  bool mention = ck0 == 1 && notify_is_mention(m->text);
  notify_event(ck0 == 1 ? (mention ? NE_MENTION : NE_CHANNEL) : NE_DM);
  if (ck0 == 1 && !channel_banners && !mention) return;
  if (screen_off && notify_quiet_now()) return;               // quiet hours: a dark screen stays dark
  wake();
  if (lock_active()) { toast("New message", "Unlock to read it", -1); return; }
  // no banner for the conversation that is open on screen
  extern bool thread_is_open(int kind, const uint8_t* key);
  int ck = (m->kind == MK_CH_IN) ? 1 : 0;
  if (thread_is_open(ck, m->key)) return;
  char title[64];
  if (ck == 1) snprintf(title, sizeof(title), "%s · %s", m->peer, m->sender[0] ? m->sender : "?");
  else snprintf(title, sizeof(title), "%s", m->peer);
  toast(title, m->text, ck, m->key, m->peer);
}

// ------------------------------------------------------------------ status bar and nav
static void build_chrome() {
  lv_obj_t* sb = box(scr, SW, 18, C_BG);
  status_time = label(sb, &ms_font_11, C_TEXT, "--:--");
  lv_obj_align(status_time, LV_ALIGN_LEFT_MID, 6, 0);
  status_lock = label(sb, &ms_font_11, C_MUTED, "");
  lv_obj_align(status_lock, LV_ALIGN_LEFT_MID, 46, 0);
  status_icons = label(sb, &ms_font_11, C_MUTED, "");
  lv_obj_align(status_icons, LV_ALIGN_RIGHT_MID, -6, 0);
  status_ble = label(sb, &ms_font_11, C_MUTED, "");
  status_wifi = label(sb, &ms_font_11, C_MUTED, "");

  nav = box(scr, SW, 36, C_SURF);
  lv_obj_set_pos(nav, 0, SH - 36);
  lv_obj_set_style_border_side(nav, LV_BORDER_SIDE_TOP, 0);
  lv_obj_set_style_border_color(nav, C(C_OUTLINE_V), 0);
  lv_obj_set_style_border_width(nav, 1, 0);
  static const char* names[5] = { LV_SYMBOL_HOME "\nHome", LV_SYMBOL_ENVELOPE "\nChats", LV_SYMBOL_GPS "\nMap", LV_SYMBOL_LIST "\nNodes", LV_SYMBOL_SETTINGS "\nMore" };
  int bw = SW / 5;
  for (int i = 0; i < 5; i++) {
    lv_obj_t* b = box(nav, bw, 36, NONE);
    lv_obj_set_pos(b, i * bw, 0);
    pressable(b);
    lv_obj_add_event_cb(b, nav_cb, LV_EVENT_CLICKED, (void*)(intptr_t)NAV_PAGES[i]);
    lv_obj_t* l = label(b, &ms_font_11, C_MUTED, names[i]);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_line_space(l, -1, 0);
    lv_obj_center(l);
    nav_btn[i] = b;
  }
  nav_badge = box(nav, 16, 14, C_ACCENT, 7);
  lv_obj_set_pos(nav_badge, bw + bw / 2 + 6, 2);
  lv_obj_t* bl = label(nav_badge, &ms_font_11, C_ON_ACCENT, "0");
  lv_obj_center(bl);
  lv_obj_add_flag(nav_badge, LV_OBJ_FLAG_HIDDEN);
}

static void update_status() {
  char buf[64];
  fmt_clock(buf, sizeof(buf), rtc_clock.getCurrentTime());
  lv_label_set_text(status_time, buf);
  lv_label_set_text(status_lock, rot_locked ? LV_SYMBOL_REFRESH " locked" : "");
  int p = batt_pct();
  const char* batt = p > 80 ? LV_SYMBOL_BATTERY_FULL : p > 55 ? LV_SYMBOL_BATTERY_3 : p > 30 ? LV_SYMBOL_BATTERY_2 : p > 10 ? LV_SYMBOL_BATTERY_1 : LV_SYMBOL_BATTERY_EMPTY;
  bool gps = T->sensors() && T->sensors()->getLocationProvider() && T->sensors()->getLocationProvider()->isValid();
  snprintf(buf, sizeof(buf), "%s  %s %d%%", gps ? LV_SYMBOL_GPS : "", batt, p);
  lv_label_set_text(status_icons, buf);
  lv_obj_align(status_icons, LV_ALIGN_RIGHT_MID, -6, 0);
  lv_label_set_text(status_ble, T->bleOn() ? LV_SYMBOL_BLUETOOTH : "");
  lv_obj_set_style_text_color(status_ble, C(T->appConnected() ? C_ACCENT : C_MUTED), 0);
  lv_obj_align_to(status_ble, status_icons, LV_ALIGN_OUT_LEFT_MID, -6, 0);
  lv_label_set_text(status_wifi, MSWifi::enabled() ? LV_SYMBOL_WIFI : "");
  lv_obj_set_style_text_color(status_wifi, C(MSWifi::connected() ? C_ACCENT : C_MUTED), 0);
  lv_obj_align_to(status_wifi, status_ble, LV_ALIGN_OUT_LEFT_MID, -6, 0);

  int u = T->unread();
  if (u > 0 && cur_page != P_CHATS && cur_page != P_THREAD) {
    lv_label_set_text_fmt(lv_obj_get_child(nav_badge, 0), "%d", u > 99 ? 99 : u);
    lv_obj_remove_flag(nav_badge, LV_OBJ_FLAG_HIDDEN);
  } else {
    lv_obj_add_flag(nav_badge, LV_OBJ_FLAG_HIDDEN);
  }
}

// ------------------------------------------------------------------ home
static lv_obj_t* stat_tile(lv_obj_t* parent, int w, const char* cap, lv_obj_t** val, Page target) {
  lv_obj_t* t = card(parent, w, 54);
  pressable(t);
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
  int iw = SW - 12;

  lv_obj_t* id = card(p, iw, portrait() ? 70 : 46);
  h_name = label(id, &ms_font_15b, C_TEXT, "");
  lv_obj_align(h_name, LV_ALIGN_TOP_LEFT, 10, 4);
  h_preset = label(id, &ms_font_11, C_MUTED, "");
  lv_obj_align(h_preset, LV_ALIGN_TOP_LEFT, 10, 24);
  lv_obj_t* chip = box(id, 118, 24, C_ACCENT_CT, 12);
  if (portrait()) lv_obj_align(chip, LV_ALIGN_BOTTOM_LEFT, 8, -5); else lv_obj_align(chip, LV_ALIGN_RIGHT_MID, -8, 0);
  h_chip_lbl = label(chip, &ms_font_11, C_ON_ACCENT_CT, "");
  lv_obj_center(h_chip_lbl);

  lv_obj_t* row = box(p, iw, 54, NONE);
  flex(row, LV_FLEX_FLOW_ROW, 6);
  int tw = (iw - 12) / 3;
  stat_tile(row, tw, "Unread", &h_unread, P_CHATS);
  stat_tile(row, tw, portrait() ? "Heard 1h" : "Heard 1 h", &h_heard, P_NODES);
  stat_tile(row, tw, "Contacts", &h_contacts, P_NODES);
  lv_obj_set_style_text_color(h_unread, C(C_ACCENT), 0);

  lv_obj_t* row2 = box(p, iw, portrait() ? 130 : 62, NONE);
  flex(row2, portrait() ? LV_FLEX_FLOW_COLUMN : LV_FLEX_FLOW_ROW, 6, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  int lw = portrait() ? iw : (iw * 60 / 100);
  lv_obj_t* last = card(row2, lw, 62);
  pressable(last);
  lv_obj_add_event_cb(last, nav_cb, LV_EVENT_CLICKED, (void*)(intptr_t)P_CHATS);
  h_last_when = label(last, &ms_font_11, C_MUTED, "Last message");
  lv_obj_align(h_last_when, LV_ALIGN_TOP_LEFT, 9, 4);
  h_last_peer = label(last, &ms_font_13, C_TEXT, "No messages yet");
  lv_obj_align(h_last_peer, LV_ALIGN_TOP_LEFT, 9, 19);
  h_last_text = label(last, &ms_font_11, C_MUTED, "");
  lv_obj_set_width(h_last_text, lw - 18);
  lv_label_set_long_mode(h_last_text, LV_LABEL_LONG_DOT);
  lv_obj_align(h_last_text, LV_ALIGN_TOP_LEFT, 9, 38);

  lv_obj_t* g = card(row2, portrait() ? iw : iw - lw - 6, 62);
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
  if (T->appConnected()) lv_label_set_text(h_chip_lbl, LV_SYMBOL_BLUETOOTH " App connected");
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

// ------------------------------------------------------------------ compose (keyboard sized for a 2.4" screen)
// Landscape: full-width QWERTY, 10 columns, no arrow/enter keys, popover preview of the key under the finger.
// Portrait: keys would be under 4 mm wide, so portrait shows big quick replies and asks to turn the radio sideways;
// turning it rebuilds this overlay with the keyboard and keeps the draft.
#define KW(n) ((lv_buttonmatrix_ctrl_t)(n))
static const lv_buttonmatrix_ctrl_t K_LET = (lv_buttonmatrix_ctrl_t)(2 | LV_BUTTONMATRIX_CTRL_POPOVER);
static const lv_buttonmatrix_ctrl_t K_FN3 = (lv_buttonmatrix_ctrl_t)(3 | LV_BUTTONMATRIX_CTRL_NO_REPEAT | LV_BUTTONMATRIX_CTRL_CLICK_TRIG | LV_BUTTONMATRIX_CTRL_CHECKED);

static const char* const KM_LOWER[] = {
  "q","w","e","r","t","y","u","i","o","p","\n",
  "a","s","d","f","g","h","j","k","l","\n",
  "ABC","z","x","c","v","b","n","m",LV_SYMBOL_BACKSPACE,"\n",
  "1#",","," ",".",LV_SYMBOL_OK,"" };
static const char* const KM_UPPER[] = {
  "Q","W","E","R","T","Y","U","I","O","P","\n",
  "A","S","D","F","G","H","J","K","L","\n",
  "abc","Z","X","C","V","B","N","M",LV_SYMBOL_BACKSPACE,"\n",
  "1#",","," ",".",LV_SYMBOL_OK,"" };
static const char* const KM_SPECIAL[] = {
  "1","2","3","4","5","6","7","8","9","0","\n",
  "-","/",":",";","(",")","@","&","\"","\n",
  "abc","?","!","'","#","+","=","%",LV_SYMBOL_BACKSPACE,"\n",
  "abc",","," ",".",LV_SYMBOL_OK,"" };
static const lv_buttonmatrix_ctrl_t KC_ROWS[] = {
  K_LET,K_LET,K_LET,K_LET,K_LET,K_LET,K_LET,K_LET,K_LET,K_LET,
  K_LET,K_LET,K_LET,K_LET,K_LET,K_LET,K_LET,K_LET,K_LET,
  K_FN3,K_LET,K_LET,K_LET,K_LET,K_LET,K_LET,K_LET,K_FN3,
  K_FN3,K_LET,KW(9),K_LET,(lv_buttonmatrix_ctrl_t)(4 | LV_BUTTONMATRIX_CTRL_NO_REPEAT | LV_BUTTONMATRIX_CTRL_CLICK_TRIG | LV_BUTTONMATRIX_CTRL_CHECKED) };

static int k_mode = 0;            // 0 = message, 1 = Wi-Fi password, 2 = text prompt
static char k_ssid[33] = "";
static char k_toname[40] = "";
static char k_title[48] = "";
static void (*k_done)(const char*) = nullptr;
static const char* QUICK[] = { "OK", "Yes", "No", "On my way", "Copy", "Where are you?", "Be right there", "Heading home", "Call me", "All good here" };
static lv_obj_t* k_hint = nullptr;

static void compose_close() { lv_obj_add_flag(k_overlay, LV_OBJ_FLAG_HIDDEN); }

static void compose_send() {
  const char* txt = lv_textarea_get_text(k_ta);
  if (k_mode == 1) {
    MSWifi::connectTo(k_ssid, txt ? txt : "");
    lv_textarea_set_text(k_ta, "");
    k_mode = 0;
    compose_close();
    showPage(P_WIFI);
    return;
  }
  if (k_mode == 2) {
    static char buf[160];
    strncpy(buf, txt ? txt : "", sizeof(buf) - 1); buf[sizeof(buf) - 1] = 0;
    lv_textarea_set_text(k_ta, "");
    k_mode = 0;
    compose_close();
    if (k_done) k_done(buf);
    return;
  }
  if (txt && *txt) thread_send_text(txt);
  lv_textarea_set_text(k_ta, "");
  compose_close();
  refresh_page(P_THREAD, true);
}

static void auto_shift() {
  if (!k_kb) return;
  if (k_mode != 0) return;   // never auto-capitalise a password or a name
  const char* t = lv_textarea_get_text(k_ta);
  size_t n = strlen(t);
  bool start = n == 0 || (n >= 2 && t[n - 1] == ' ' && (t[n - 2] == '.' || t[n - 2] == '?' || t[n - 2] == '!'));
  lv_keyboard_mode_t m = lv_keyboard_get_mode(k_kb);
  if (start && m == LV_KEYBOARD_MODE_TEXT_LOWER) lv_keyboard_set_mode(k_kb, LV_KEYBOARD_MODE_TEXT_UPPER);
  else if (!start && m == LV_KEYBOARD_MODE_TEXT_UPPER && n > 0 && t[n - 1] >= 'A' && t[n - 1] <= 'Z') {
    static size_t caps_len = 0;   // one capital per shift unless the user tapped ABC themselves
    if (n != caps_len) { caps_len = n; lv_keyboard_set_mode(k_kb, LV_KEYBOARD_MODE_TEXT_LOWER); }
  }
}

static void kb_cb(lv_event_t* e) {
  lv_event_code_t code = lv_event_get_code(e);
  if (code == LV_EVENT_READY) compose_send();
  else if (code == LV_EVENT_CANCEL) compose_close();
  else if (code == LV_EVENT_VALUE_CHANGED) { last_activity = millis(); auto_shift(); }
}

static void quick_cb(lv_event_t* e) {
  const char* q = (const char*) lv_event_get_user_data(e);
  const char* cur = lv_textarea_get_text(k_ta);
  if (cur && *cur && cur[strlen(cur) - 1] != ' ') lv_textarea_add_char(k_ta, ' ');
  lv_textarea_add_text(k_ta, q);
  auto_shift();
}

static void compose_cancel_cb(lv_event_t* e) { (void)e; compose_close(); if (k_mode != 0) { k_mode = 0; lv_textarea_set_text(k_ta, ""); } }
static void compose_send_cb(lv_event_t* e) { (void)e; compose_send(); }

static void compose_open(lv_event_t* e) {
  (void)e;
  if (k_mode == 1) lv_label_set_text_fmt(k_to, "Password for %s", k_ssid);
  else if (k_mode == 2) lv_label_set_text(k_to, k_title);
  else if (!clock_set()) lv_label_set_text_fmt(k_to, "To %s\n" LV_SYMBOL_WARNING " Clock not set: wrong send time", k_toname);
  else lv_label_set_text_fmt(k_to, "To %s", k_toname);
  bool clk_warn = k_mode == 0 && !clock_set();   // the message would carry a 1970/2024 time stamp
  lv_obj_set_style_text_color(k_to, C(clk_warn ? C_BEACON : C_MUTED), 0);
  lv_obj_set_pos(k_to, 50, clk_warn ? 3 : 10);
  lv_textarea_set_password_mode(k_ta, false);   // Wi-Fi passwords shown while typing: typos are the usual failure
  if (k_kb && k_mode != 0) lv_keyboard_set_mode(k_kb, LV_KEYBOARD_MODE_TEXT_LOWER);
  lv_textarea_set_placeholder_text(k_ta, k_mode == 1 ? "Wi-Fi password" : (k_mode == 2 ? "" : "Message"));
  lv_obj_t* qrow = lv_obj_get_child(k_overlay, 4);
  if (qrow) { if (k_mode != 0) lv_obj_add_flag(qrow, LV_OBJ_FLAG_HIDDEN); else lv_obj_remove_flag(qrow, LV_OBJ_FLAG_HIDDEN); }
  lv_obj_t* sendb = lv_obj_get_child(k_overlay, 2);
  if (sendb && lv_obj_get_child(sendb, 0)) lv_label_set_text(lv_obj_get_child(sendb, 0), k_mode == 0 ? "Send" : (k_mode == 1 ? "Join" : "OK"));
  lv_obj_remove_flag(k_overlay, LV_OBJ_FLAG_HIDDEN);
  lv_obj_move_foreground(k_overlay);
  auto_shift();
}

// ------------------------------------------------------------------ yes/no dialog
static lv_obj_t* yn_ov = nullptr; static void (*yn_cb)(bool, void*) = nullptr; static void* yn_ud = nullptr; static uint32_t yn_until = 0;
static void yn_close(bool yes) {
  if (yn_ov) { lv_obj_delete(yn_ov); yn_ov = nullptr; }
  yn_until = 0;
  void (*cb)(bool, void*) = yn_cb; void* ud = yn_ud; yn_cb = nullptr;
  if (cb) cb(yes, ud);
}
static void yn_btn(lv_event_t* e) { yn_close(lv_event_get_user_data(e) != nullptr); }
void askYesNo(const char* title, const char* text, const char* yes, const char* no, void (*cb)(bool, void*), void* ud, uint32_t timeout_ms) {
  if (yn_ov) yn_close(false);
  wake();
  yn_cb = cb; yn_ud = ud; yn_until = timeout_ms ? millis() + timeout_ms : 0;
  yn_ov = box(lv_layer_top(), SW, SH, NONE);
  lv_obj_set_style_bg_color(yn_ov, lv_color_black(), 0); lv_obj_set_style_bg_opa(yn_ov, LV_OPA_70, 0);
  lv_obj_add_flag(yn_ov, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_t* c = box(yn_ov, SW - 40, LV_SIZE_CONTENT, C_SURF_HI, 12);
  lv_obj_center(c);
  lv_obj_set_style_pad_all(c, 12, 0);
  flex(c, LV_FLEX_FLOW_COLUMN, 8, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  label(c, &ms_font_15b, C_TEXT, title);
  lv_obj_t* t = label(c, &ms_font_13, C_MUTED, text);
  lv_obj_set_width(t, SW - 64); lv_label_set_long_mode(t, LV_LABEL_LONG_WRAP);
  lv_obj_t* row = box(c, SW - 64, 38, NONE);
  int bw = (SW - 72) / 2;
  lv_obj_t* nb = button(row, bw, 36, C_SURF_HST, C_TEXT, no, yn_btn, nullptr);
  lv_obj_align(nb, LV_ALIGN_LEFT_MID, 0, 0);
  lv_obj_t* yb = button(row, bw, 36, C_ACCENT, C_ON_ACCENT, yes, yn_btn, (void*)1);
  lv_obj_align(yb, LV_ALIGN_RIGHT_MID, 0, 0);
}

void compose_open_with(const char* to_name, const char* initial) {
  k_mode = 0;
  strncpy(k_toname, to_name ? to_name : "", sizeof(k_toname) - 1);
  lv_textarea_set_text(k_ta, initial ? initial : "");
  compose_open(nullptr);
}

void compose_open_for_thread(const char* to_name) {
  k_mode = 0;
  strncpy(k_toname, to_name ? to_name : "", sizeof(k_toname) - 1);
  compose_open(nullptr);
}

void promptText(const char* title, const char* initial, void (*done)(const char* text)) {
  k_mode = 2;
  strncpy(k_title, title ? title : "", sizeof(k_title) - 1); k_title[sizeof(k_title) - 1] = 0;
  k_done = done;
  lv_textarea_set_text(k_ta, initial ? initial : "");
  compose_open(nullptr);
}

static void build_compose() {
  k_overlay = box(scr, SW, SH, C_BG);
  lv_obj_add_flag(k_overlay, LV_OBJ_FLAG_HIDDEN);
  lv_obj_add_flag(k_overlay, LV_OBJ_FLAG_CLICKABLE);
  k_kb = nullptr; k_hint = nullptr;

  // top bar: close, recipient, send
  lv_obj_t* close = button(k_overlay, 40, 30, C_SURF_HI, C_TEXT, LV_SYMBOL_CLOSE, compose_cancel_cb, nullptr);
  lv_obj_set_pos(close, 4, 3);
  k_to = label(k_overlay, &ms_font_11, C_MUTED, "To");
  lv_obj_set_pos(k_to, 50, 10);
  lv_obj_t* send = button(k_overlay, 64, 30, C_ACCENT, C_ON_ACCENT, "Send", compose_send_cb, nullptr);
  lv_obj_set_pos(send, SW - 68, 3);

  k_ta = lv_textarea_create(k_overlay);
  lv_obj_set_pos(k_ta, 4, 36);
  lv_textarea_set_max_length(k_ta, 150);
  lv_textarea_set_placeholder_text(k_ta, "Message");
  lv_obj_set_style_text_font(k_ta, &ms_font_13, 0);
  lv_obj_set_style_bg_color(k_ta, C(C_SURF_HI), 0);
  lv_obj_set_style_text_color(k_ta, C(C_TEXT), 0);
  lv_obj_set_style_border_color(k_ta, C(C_ACCENT), 0);
  lv_obj_set_style_border_width(k_ta, 1, 0);
  lv_obj_set_style_pad_all(k_ta, 5, 0);

  // quick replies: one tap adds the phrase
  int qy = portrait() ? 36 + 64 + 4 : 36 + 30 + 3;
  lv_obj_t* qrow = box(k_overlay, SW, portrait() ? LV_SIZE_CONTENT : 30, NONE);
  lv_obj_set_pos(qrow, 0, qy);
  if (portrait()) {
    lv_textarea_set_one_line(k_ta, false);
    lv_obj_set_size(k_ta, SW - 8, 64);
    lv_obj_set_size(qrow, SW, SH - qy - 26);
    lv_obj_add_flag(qrow, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(qrow, LV_DIR_VER);
    flex(qrow, LV_FLEX_FLOW_ROW_WRAP, 6, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_hor(qrow, 4, 0);
    for (unsigned i = 0; i < sizeof(QUICK) / sizeof(QUICK[0]); i++) {
      lv_obj_t* b = button(qrow, (SW - 14) / 2, 40, C_SURF_HI, C_TEXT, QUICK[i], quick_cb, (void*)QUICK[i]);
      (void)b;
    }
    k_hint = label(k_overlay, &ms_font_11, C_MUTED, LV_SYMBOL_REFRESH "  Turn the radio sideways for the keyboard");
    lv_obj_align(k_hint, LV_ALIGN_BOTTOM_MID, 0, -6);
  } else {
    lv_textarea_set_one_line(k_ta, true);
    lv_obj_set_size(k_ta, SW - 8, 30);
    lv_obj_add_flag(qrow, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(qrow, LV_DIR_HOR);
    lv_obj_set_scrollbar_mode(qrow, LV_SCROLLBAR_MODE_OFF);
    flex(qrow, LV_FLEX_FLOW_ROW, 5, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_hor(qrow, 4, 0);
    for (unsigned i = 0; i < sizeof(QUICK) / sizeof(QUICK[0]); i++) {
      lv_obj_t* b = button(qrow, LV_SIZE_CONTENT, 26, C_ACCENT_CT, C_ON_ACCENT_CT, QUICK[i], quick_cb, (void*)QUICK[i]);
      lv_obj_set_style_pad_hor(b, 10, 0);
      lv_obj_set_style_radius(b, 13, 0);
    }
    int ky = qy + 30 + 2;
    k_kb = lv_keyboard_create(k_overlay);
    lv_obj_set_size(k_kb, SW, SH - ky);
    lv_obj_align(k_kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_keyboard_set_map(k_kb, LV_KEYBOARD_MODE_TEXT_LOWER, KM_LOWER, KC_ROWS);
    lv_keyboard_set_map(k_kb, LV_KEYBOARD_MODE_TEXT_UPPER, KM_UPPER, KC_ROWS);
    lv_keyboard_set_map(k_kb, LV_KEYBOARD_MODE_SPECIAL, KM_SPECIAL, KC_ROWS);
    lv_keyboard_set_mode(k_kb, LV_KEYBOARD_MODE_TEXT_LOWER);
    lv_keyboard_set_popovers(k_kb, true);
    lv_keyboard_set_textarea(k_kb, k_ta);
    lv_obj_set_style_bg_color(k_kb, C(C_SURF), 0);
    lv_obj_set_style_pad_all(k_kb, 2, 0);
    lv_obj_set_style_pad_gap(k_kb, 3, 0);
    lv_obj_set_style_text_font(k_kb, &ms_font_15b, LV_PART_ITEMS);
    lv_obj_set_style_bg_color(k_kb, C(C_SURF_HST), LV_PART_ITEMS);
    lv_obj_set_style_bg_color(k_kb, C(C_ACCENT), LV_PART_ITEMS | LV_STATE_PRESSED);
    lv_obj_set_style_text_color(k_kb, C(C_TEXT), LV_PART_ITEMS);
    lv_obj_set_style_bg_color(k_kb, C(C_SURF_HI), LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_set_style_text_color(k_kb, C(C_MUTED), LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_set_style_border_width(k_kb, 0, LV_PART_ITEMS);
    lv_obj_set_style_radius(k_kb, 5, LV_PART_ITEMS);
    lv_obj_set_style_shadow_width(k_kb, 0, LV_PART_ITEMS);
    lv_obj_add_event_cb(k_kb, kb_cb, LV_EVENT_ALL, nullptr);
  }
}

// ------------------------------------------------------------------ map: offline tiles from the 'maps' partition
// Drag to pan, +/- or double-tap to zoom, target button centres on you. Where a zoom level has no tile the
// parent tile is shown enlarged (up to 4 levels), so the map never goes blank inside the pack's wider coverage.
static MSMapPack PACK;
static int mz = 12; static double mcx = 0, mcy = 0;   // zoom and centre in world pixels at zoom mz
static bool m_init = false;
static lv_obj_t* m_view; static lv_obj_t* m_slot[9]; static lv_obj_t* m_img[9]; static uint32_t m_slot_key[9];
static lv_obj_t* m_marks; static lv_obj_t* m_chip;
struct MapMark { double lat, lon; uint8_t type; char name[16]; lv_obj_t* dot; lv_obj_t* lbl; };
static MapMark marks[41]; static int nmarks = 0;
static uint32_t m_last_click = 0;

static void ll_to_world(double lat, double lon, int z, double& wx, double& wy) {
  double n = 256.0 * (double)(1 << z);
  wx = (lon + 180.0) / 360.0 * n;
  wy = (1.0 - asinh(tan(lat * M_PI / 180.0)) / M_PI) / 2.0 * n;
}

bool my_position(double& lat, double& lon) {
  LocationProvider* lp = T->sensors() ? T->sensors()->getLocationProvider() : nullptr;
  if (lp && lp->isValid()) { lat = lp->getLatitude() / 1e6; lon = lp->getLongitude() / 1e6; return true; }
  if (T->prefs()->node_lat != 0 || T->prefs()->node_lon != 0) { lat = T->prefs()->node_lat; lon = T->prefs()->node_lon; return true; }
  return false;
}

static int map_min_zoom() { return PACK.isOpen() ? PACK.minZoom() : 6; }
static int map_max_zoom() { return PACK.isOpen() ? PACK.maxZoom() + 2 : 16; }

static void map_center_on(double lat, double lon) { ll_to_world(lat, lon, mz, mcx, mcy); }

static void map_update_chip() {
  if (!m_chip) return;
  if (PACK.isOpen()) lv_label_set_text_fmt(m_chip, "%s · zoom %d", PACK.name(), mz);
  else lv_label_set_text(m_chip, "No map pack loaded · positions only");
}

static void map_layout() {
  if (!m_view) return;
  int W = SW, H = CH();
  double left = mcx - W / 2.0, top = mcy - H / 2.0;
  int tx0 = (int)floor(left / 256.0), ty0 = (int)floor(top / 256.0);
  int n = 1 << mz;
  for (int j = 0; j < 3; j++) {
    for (int i = 0; i < 3; i++) {
      int s = j * 3 + i;
      int tx = tx0 + i, ty = ty0 + j;
      int sx = (int)lround(tx * 256.0 - left), sy = (int)lround(ty * 256.0 - top);
      bool visible = sx < W && sy < H && sx + 256 > 0 && sy + 256 > 0 && tx >= 0 && ty >= 0 && tx < n && ty < n;
      if (!visible) { lv_obj_add_flag(m_slot[s], LV_OBJ_FLAG_HIDDEN); continue; }
      lv_obj_remove_flag(m_slot[s], LV_OBJ_FLAG_HIDDEN);
      lv_obj_set_pos(m_slot[s], sx, sy);
      uint32_t key = ((uint32_t)mz << 27) | ((uint32_t)(tx & 0x1FFF) << 14) | (uint32_t)(ty & 0x3FFF);
      if (key == m_slot_key[s]) continue;
      m_slot_key[s] = key;
      const lv_image_dsc_t* dsc = nullptr;
      int r = -1, k = 0, z = mz, x = tx, y = ty;
      for (k = 0; k <= 4 && z >= 0; k++) {
        if (z <= 14) { r = PACK.get(z, x, y, &dsc); if (r >= 0) break; }
        x >>= 1; y >>= 1; z--;
      }
      if (r != 1) { lv_obj_add_flag(m_img[s], LV_OBJ_FLAG_HIDDEN); continue; }
      lv_obj_remove_flag(m_img[s], LV_OBJ_FLAG_HIDDEN);
      lv_image_set_src(m_img[s], dsc);
      int ox = tx - (x << k), oy = ty - (y << k);
      lv_image_set_pivot(m_img[s], 0, 0);
      lv_image_set_scale(m_img[s], 256 << k);
      lv_obj_set_pos(m_img[s], -ox * 256, -oy * 256);
    }
  }
  // markers
  for (int i = 0; i < nmarks; i++) {
    double wx, wy; ll_to_world(marks[i].lat, marks[i].lon, mz, wx, wy);
    int px = (int)lround(wx - left), py = (int)lround(wy - top);
    bool on = px > -40 && py > -20 && px < W + 40 && py < H + 20;
    if (!on) { lv_obj_add_flag(marks[i].dot, LV_OBJ_FLAG_HIDDEN); if (marks[i].lbl) lv_obj_add_flag(marks[i].lbl, LV_OBJ_FLAG_HIDDEN); continue; }
    lv_obj_remove_flag(marks[i].dot, LV_OBJ_FLAG_HIDDEN);
    int r = lv_obj_get_width(marks[i].dot) / 2;
    lv_obj_set_pos(marks[i].dot, px - r, py - r);
    if (marks[i].lbl) { lv_obj_remove_flag(marks[i].lbl, LV_OBJ_FLAG_HIDDEN); lv_obj_set_pos(marks[i].lbl, px + r + 3, py - 8); }
  }
}

static void refresh_map();

static void map_zoom(int dz, int fx, int fy) {
  int nz = mz + dz;
  if (nz < map_min_zoom() || nz > map_max_zoom()) return;
  // keep the world point under (fx, fy) fixed
  double wx = mcx - SW / 2.0 + fx, wy = mcy - CH() / 2.0 + fy;
  double f = dz > 0 ? 2.0 : 0.5;
  wx *= f; wy *= f;
  mz = nz;
  mcx = wx - fx + SW / 2.0; mcy = wy - fy + CH() / 2.0;
  for (int i = 0; i < 9; i++) m_slot_key[i] = 0xFFFFFFFF;
  refresh_map();   // markers: names only from zoom 11 in
}

static void map_view_cb(lv_event_t* e) {
  lv_event_code_t code = lv_event_get_code(e);
  lv_indev_t* in = lv_indev_active();
  if (code == LV_EVENT_PRESSING && in) {
    lv_point_t v; lv_indev_get_vect(in, &v);
    if (v.x || v.y) { mcx -= v.x; mcy -= v.y; map_layout(); }
  } else if (code == LV_EVENT_SHORT_CLICKED && in) {
    uint32_t now = millis();
    if (now - m_last_click < 400) {
      lv_point_t p; lv_indev_get_point(in, &p);
      lv_area_t a; lv_obj_get_coords(m_view, &a);
      map_zoom(+1, p.x - a.x1, p.y - a.y1);
      m_last_click = 0;
    } else m_last_click = now;
  }
}

static void map_btn_cb(lv_event_t* e) {
  int id = (int)(intptr_t) lv_event_get_user_data(e);
  if (id == 0) map_zoom(+1, SW / 2, CH() / 2);
  else if (id == 1) map_zoom(-1, SW / 2, CH() / 2);
  else {
    double la, lo;
    if (my_position(la, lo)) map_center_on(la, lo);
    else if (PACK.isOpen()) map_center_on(PACK.centerLat(), PACK.centerLon());
    map_layout();
  }
}

static void build_map() {
  lv_obj_t* p = pages[P_MAP] = make_page(false);
  lv_obj_set_style_bg_color(p, C(0x0D1B26), 0);
  m_view = box(p, SW, CH(), 0x0D1B26);
  lv_obj_add_flag(m_view, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(m_view, map_view_cb, LV_EVENT_ALL, nullptr);
  for (int i = 0; i < 9; i++) {
    m_slot[i] = box(m_view, 256, 256, NONE);
    m_img[i] = lv_image_create(m_slot[i]);
    lv_obj_remove_flag(m_img[i], LV_OBJ_FLAG_CLICKABLE);
    m_slot_key[i] = 0xFFFFFFFF;
  }
  m_marks = box(m_view, SW, CH(), NONE);
  m_chip = label(p, &ms_font_11, C_TEXT, "");
  lv_obj_set_style_bg_color(m_chip, C(C_SURF), 0);
  lv_obj_set_style_bg_opa(m_chip, LV_OPA_80, 0);
  lv_obj_set_style_pad_hor(m_chip, 8, 0);
  lv_obj_set_style_pad_ver(m_chip, 3, 0);
  lv_obj_set_style_radius(m_chip, 10, 0);
  lv_obj_set_pos(m_chip, 6, 6);
  static const char* syms[3] = { LV_SYMBOL_PLUS, LV_SYMBOL_MINUS, LV_SYMBOL_GPS };
  for (int i = 0; i < 3; i++) {
    lv_obj_t* b = button(p, 40, 40, i == 2 ? C_ACCENT : C_SURF, i == 2 ? C_ON_ACCENT : C_TEXT, syms[i], map_btn_cb, (void*)(intptr_t)i);
    lv_obj_set_style_border_color(b, C(C_OUTLINE_V), 0);
    lv_obj_set_style_border_width(b, i == 2 ? 0 : 1, 0);
    lv_obj_set_style_radius(b, 10, 0);
    lv_obj_align(b, LV_ALIGN_TOP_RIGHT, -6, 6 + i * 46);
  }
  nmarks = 0;
  if (!m_init) {
    PACK.open();
    double la, lo;
    mz = PACK.isOpen() ? PACK.defaultZoom() : 12;
    if (my_position(la, lo)) map_center_on(la, lo);
    else if (PACK.isOpen()) map_center_on(PACK.centerLat(), PACK.centerLon());
    else map_center_on(40.08, -82.95);
    m_init = true;
  }
  map_update_chip();
}

static void refresh_map() {
  // rebuild markers: nodes with a position, then you on top
  lv_obj_clean(m_marks);
  nmarks = 0;
  ContactsIterator it = the_mesh.startContactsIterator();
  ContactInfo c;
  while (it.hasNext(&the_mesh, c) && nmarks < 40) {
    if (c.gps_lat == 0 && c.gps_lon == 0) continue;
    MapMark& m = marks[nmarks++];
    m.lat = c.gps_lat / 1e6; m.lon = c.gps_lon / 1e6; m.type = c.type;
    strncpy(m.name, c.name, 15); m.name[15] = 0;
    bool rpt = c.type == ADV_TYPE_REPEATER;
    m.dot = box(m_marks, rpt ? 12 : 10, rpt ? 12 : 10, rpt ? C_BEACON : C_TEXT, rpt ? 2 : 5);
    lv_obj_set_style_border_color(m.dot, C(C_BG), 0);
    lv_obj_set_style_border_width(m.dot, 2, 0);
    m.lbl = mz >= 11 ? label(m_marks, &ms_font_11, C_TEXT, m.name) : nullptr;
    if (m.lbl) { lv_obj_set_style_bg_color(m.lbl, C(C_BG), 0); lv_obj_set_style_bg_opa(m.lbl, LV_OPA_60, 0); lv_obj_set_style_pad_hor(m.lbl, 2, 0); }
  }
  double la, lo;
  if (my_position(la, lo)) {
    MapMark& m = marks[nmarks++];
    m.lat = la; m.lon = lo; m.type = 0; m.name[0] = 0; m.lbl = nullptr;
    m.dot = box(m_marks, 16, 16, C_ACCENT, 8);
    lv_obj_set_style_border_color(m.dot, C(C_BG), 0);
    lv_obj_set_style_border_width(m.dot, 3, 0);
  }
  map_layout();
  map_update_chip();
}

// ------------------------------------------------------------------ more and info
static void more_cb(lv_event_t* e) {
  int id = (int)(intptr_t) lv_event_get_user_data(e);
  switch (id) {
    case -1: showPage(P_SETTINGS); return;
    case 0: the_mesh.advert(); break;
    case 1: T->setBle(!T->bleOn()); break;
    case 2: { uint8_t b = D->getBrightness(); b = b >= 250 ? 40 : (b < 110 ? 120 : (b < 190 ? 200 : 255)); D->setBrightness(b); break; }
    case 3: sleep_screen(true); return;
    case 4: showPage(P_INFO); return;
    case 5: T->prefs()->gps_enabled = !T->prefs()->gps_enabled; the_mesh.applyGpsPrefs(); the_mesh.savePrefs(); break;
    case 6: if (rot_locked) setAutoRotate(); else setRotation(rot, true); return;
    case 7: startCalibration(); return;
    case 8: if (MSWifi::enabled()) MSWifi::startScan(); showPage(P_WIFI); return;
    case 9: showPage(P_TOOLS); return;
    case 10: showPage(P_RADIO); return;
    case 11: showPage(P_UPDATE); return;
    case 12: showPage(P_WEBCON); return;
  }
  refresh_page(P_MORE, false);
}

static void build_more() {
  lv_obj_t* p = pages[P_MORE] = make_page(false);
  lv_obj_t* list = scroll_list(p, SW, CH());
  lv_obj_set_style_pad_all(list, 6, 0);
  lv_obj_set_style_pad_row(list, 6, 0);
  lv_obj_t* ms = box(list, SW - 12, 34, C_ACCENT_CT, 8);
  pressable(ms);
  lv_obj_set_style_bg_color(ms, C(0x135F59), LV_STATE_PRESSED);
  lv_obj_add_event_cb(ms, nav_cb, LV_EVENT_CLICKED, (void*)(intptr_t)P_SONAR);
  lv_obj_t* msl = label(ms, &ms_font_13, C_ON_ACCENT_CT, LV_SYMBOL_UPLOAD "  MeshSonar: sharing, log, analyzer  " LV_SYMBOL_RIGHT);
  lv_obj_align(msl, LV_ALIGN_LEFT_MID, 10, 0);
  lv_obj_t* grid = box(list, SW - 12, LV_SIZE_CONTENT, NONE);
  flex(grid, LV_FLEX_FLOW_ROW_WRAP, 6, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  int cols = portrait() ? 2 : 4;
  int w = (SW - 12 - (cols - 1) * 6) / cols;
  static const char* names[14] = { LV_SYMBOL_SETTINGS "\nSettings", LV_SYMBOL_UPLOAD "\nAdvert", LV_SYMBOL_BLUETOOTH "\nBluetooth", LV_SYMBOL_EYE_OPEN "\nBrightness",
                                  LV_SYMBOL_POWER "\nScreen off", LV_SYMBOL_LIST "\nDevice info", LV_SYMBOL_GPS "\nGPS",
                                  LV_SYMBOL_REFRESH "\nRotation", LV_SYMBOL_EDIT "\nCalibrate", LV_SYMBOL_WIFI "\nWi-Fi",
                                  LV_SYMBOL_SHUFFLE "\nTools", LV_SYMBOL_SETTINGS "\nRadio",
                                  LV_SYMBOL_DOWNLOAD "\nUpdates", LV_SYMBOL_HOME "\nWeb console" };
  for (int i = 0; i < 14; i++) {
    lv_obj_t* b = card(grid, w, 62);
    pressable(b);
    lv_obj_add_event_cb(b, more_cb, LV_EVENT_CLICKED, (void*)(intptr_t)(i - 1));
    lv_obj_t* l = label(b, &ms_font_13, C_TEXT, names[i]);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(l, LV_ALIGN_CENTER, 0, -5);
    lv_obj_t* st = label(b, &ms_font_11, C_MUTED, "");
    lv_obj_set_width(st, w - 8); lv_label_set_long_mode(st, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(st, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(st, LV_ALIGN_BOTTOM_MID, 0, -3);
    if (i == 2) mo_ble_lbl = st;
    if (i == 3) mo_bright_lbl = st;
    if (i == 6) mo_gps_lbl = st;
    if (i == 7) mo_rot_lbl = st;
    if (i == 9) mo_wifi_lbl = st;
  }
}

static void refresh_more() {
  lv_label_set_text(mo_ble_lbl, T->bleOn() ? (T->appConnected() ? "On · connected" : "On") : "Off");
  lv_label_set_text_fmt(mo_bright_lbl, "%d %%", D->getBrightness() * 100 / 255);
  lv_label_set_text(mo_gps_lbl, T->prefs()->gps_enabled ? "On" : "Off");
  lv_label_set_text(mo_rot_lbl, rot_locked ? "Locked" : (IMU.isOk() ? "Auto" : "Auto (no sensor)"));
  lv_label_set_text(mo_wifi_lbl, MSWifi::connected() ? MSWifi::ssid() : (MSWifi::enabled() ? "On" : "Off"));
}

static void info_back(lv_event_t* e) { (void)e; showPage(P_MORE); }

static void build_info() {
  lv_obj_t* p = pages[P_INFO] = make_page(true);
  header(p, "Device info", info_back, nullptr, nullptr, nullptr);
  lv_obj_t* l = scroll_list(p, SW, FH() - 34);
  lv_obj_set_pos(l, 0, 34);
  lv_obj_set_style_pad_all(l, 8, 0);
  i_text = label(l, &ms_font_13, C_TEXT, "");
  lv_obj_set_width(i_text, SW - 16);
  lv_label_set_long_mode(i_text, LV_LABEL_LONG_WRAP);
}

static void refresh_info() {
  NodePrefs* pr = T->prefs();
  const uint8_t* pk = the_mesh.self_id.pub_key;
  const MSTouchCal& tc = TOUCH.cal();
  char buf[700];
  snprintf(buf, sizeof(buf),
    "MeshSonar firmware %s\nMeshCore core companion-v1.18.0 (unchanged)\n\n"
    "Name: %s\nKey: %02X%02X%02X%02X%02X%02X...\nRadio: %.3f MHz, BW %g kHz, SF%d, CR%d\n"
    "Bluetooth: %s, PIN %06u\nBattery: %.2f V (%d %%)\nContacts: %d of %d\n"
    "Uptime: %lu min\nFree heap: %u KB, PSRAM: %u KB\nTouch: %s (I2C 0x%02X), %s\nMotion sensor: %s\nRotation: %d°, %s",
    MS_FW_VERSION, pr->node_name, pk[0], pk[1], pk[2], pk[3], pk[4], pk[5],
    pr->freq, pr->bw, pr->sf, pr->cr,
    T->bleOn() ? (T->appConnected() ? "on, connected" : "on") : "off", (unsigned)the_mesh.getBLEPin(),
    T->board()->getBattMilliVolts() / 1000.0f, batt_pct(), the_mesh.getNumContacts(), MAX_CONTACTS,
    (unsigned long)(millis() / 60000), (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
    (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024),
    TOUCH.isOk() ? "found" : "not found", TOUCH.address(), tc.valid ? "calibrated" : "not calibrated",
    IMU.isOk() ? "DA217 found" : "not found", rot * 90, rot_locked ? "locked" : "auto");
  lv_label_set_text(i_text, buf);
}

// ------------------------------------------------------------------ Wi-Fi page
static lv_obj_t *w_switch_lbl, *w_state, *w_web, *w_list;
static uint32_t w_sig = 0;
static MSWifi::Net w_nets[16]; static int w_n = 0;
static uint32_t w_forget_armed = 0; static int w_forget_idx = -1;

static void wifi_back(lv_event_t* e) { (void)e; showPage(P_MORE); }
static void wifi_toggle(lv_event_t* e) { (void)e; MSWifi::setEnabled(!MSWifi::enabled()); if (MSWifi::enabled()) MSWifi::startScan(); w_sig = 0; refresh_page(P_WIFI, true); }
static void wifi_scan(lv_event_t* e) { (void)e; MSWifi::startScan(); w_sig = 0; refresh_page(P_WIFI, true); }

static void wifi_net_cb(lv_event_t* e) {
  int i = (int)(intptr_t) lv_event_get_user_data(e);
  if (i < 0 || i >= w_n) return;
  if (lv_event_get_code(e) == LV_EVENT_LONG_PRESSED) {
    if (w_nets[i].saved) { MSWifi::forget(w_nets[i].ssid); w_sig = 0; refresh_page(P_WIFI, true); }
    return;
  }
  if (w_nets[i].saved && strncmp(MSWifi::stateText(), "Wrong password", 14) != 0) { MSWifi::connectSaved(w_nets[i].ssid); return; }
  if (!w_nets[i].secure) { MSWifi::connectTo(w_nets[i].ssid, ""); return; }
  strncpy(k_ssid, w_nets[i].ssid, 32); k_ssid[32] = 0;
  k_mode = 1;
  lv_textarea_set_text(k_ta, "");
  compose_open(nullptr);
}

static void build_wifi() {
  lv_obj_t* p = pages[P_WIFI] = make_page(true);
  header(p, "Wi-Fi", wifi_back, nullptr, nullptr, nullptr);
  lv_obj_t* body = scroll_list(p, SW, FH() - 34);
  lv_obj_set_pos(body, 0, 34);
  lv_obj_set_style_pad_all(body, 6, 0);
  lv_obj_set_style_pad_row(body, 6, 0);

  lv_obj_t* top = card(body, SW - 12, 44);
  pressable(top);
  lv_obj_add_event_cb(top, wifi_toggle, LV_EVENT_CLICKED, nullptr);
  w_switch_lbl = label(top, &ms_font_13, C_TEXT, "");
  lv_obj_align(w_switch_lbl, LV_ALIGN_TOP_LEFT, 10, 4);
  w_state = label(top, &ms_font_11, C_MUTED, "");
  lv_obj_set_width(w_state, SW - 40); lv_label_set_long_mode(w_state, LV_LABEL_LONG_DOT);
  lv_obj_align(w_state, LV_ALIGN_BOTTOM_LEFT, 10, -4);

  w_web = label(body, &ms_font_11, C_ON_ACCENT_CT, "");
  lv_obj_set_width(w_web, SW - 12);
  lv_label_set_long_mode(w_web, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_bg_color(w_web, C(C_ACCENT_CT), 0);
  lv_obj_set_style_bg_opa(w_web, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(w_web, 8, 0);
  lv_obj_set_style_pad_all(w_web, 8, 0);

  lv_obj_t* hdr = box(body, SW - 12, 28, NONE);
  lv_obj_t* hl = label(hdr, &ms_font_13, C_MUTED, "Networks · hold a saved one to forget it");
  lv_obj_align(hl, LV_ALIGN_LEFT_MID, 2, 0);
  lv_obj_t* sb = button(hdr, 56, 26, C_SURF_HI, C_ACCENT, "Scan", wifi_scan, nullptr);
  lv_obj_align(sb, LV_ALIGN_RIGHT_MID, 0, 0);
  if (SW < 300) lv_label_set_text(hl, "Networks");

  w_list = box(body, SW - 12, LV_SIZE_CONTENT, NONE);
  flex(w_list, LV_FLEX_FLOW_COLUMN, 4, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  w_sig = 0;
}

static void refresh_wifi() {
  bool on = MSWifi::enabled();
  lv_label_set_text(w_switch_lbl, on ? LV_SYMBOL_WIFI "  Wi-Fi is on  (tap to turn off)" : LV_SYMBOL_WIFI "  Wi-Fi is off  (tap to turn on)");
  char st[96];
  if (MSWifi::connected()) snprintf(st, sizeof(st), "%s · %s · %d dBm%s", MSWifi::stateText(), MSWifi::ip().c_str(), MSWifi::rssi(), MSWifi::timeSynced() ? " · time set" : "");
  else snprintf(st, sizeof(st), "%s", MSWifi::stateText());
  lv_label_set_text(w_state, st);
  if (MSWifi::connected() && !MSWebCon::enabled()) {
    lv_label_set_text(w_web, "The web console is off (More, Web console).");
    lv_obj_remove_flag(w_web, LV_OBJ_FLAG_HIDDEN);
  } else if (MSWifi::connected()) {
    if (MSWeb::busy()) lv_label_set_text_fmt(w_web, "Receiving map pack... %d %%", MSWeb::progress());
    else lv_label_set_text_fmt(w_web, "Load maps from a computer on this network:\nopen  http://%s  and enter code  %s%s%s",
                               MSWifi::ip().c_str(), MSWeb::code(), MSWeb::lastResult()[0] ? "\n" : "", MSWeb::lastResult());
    lv_obj_remove_flag(w_web, LV_OBJ_FLAG_HIDDEN);
  } else lv_obj_add_flag(w_web, LV_OBJ_FLAG_HIDDEN);

  // rebuild the list only when it changed (rebuilding under a finger cancels the tap)
  MSWifi::Net nets[16];
  int n = on ? MSWifi::scanResults(nets, 16) : 0;
  uint32_t sig = (uint32_t)n * 2654435761u ^ (MSWifi::scanning() ? 7 : 0) ^ (on ? 13 : 0) ^ (uint32_t)MSWifi::savedCount() * 31;
  for (int i = 0; i < n; i++) for (const char* c = nets[i].ssid; *c; c++) sig = sig * 33 + *c + (nets[i].saved ? 5 : 0);
  if (strncmp(MSWifi::stateText(), "Connected", 9) == 0) for (const char* c = MSWifi::ssid(); *c; c++) sig = sig * 31 + *c;
  if (sig == w_sig) return;
  w_sig = sig;
  memcpy(w_nets, nets, sizeof(nets)); w_n = n;
  lv_obj_clean(w_list);
  if (!on) return;
  if (n == 0) { label(w_list, &ms_font_13, C_MUTED, MSWifi::scanning() ? "Scanning..." : "No networks found. Tap Scan."); return; }
  for (int i = 0; i < n; i++) {
    bool cur = MSWifi::connected() && strcmp(MSWifi::ssid(), w_nets[i].ssid) == 0;
    lv_obj_t* r = card(w_list, SW - 12, 40);
    pressable(r);
    lv_obj_add_event_cb(r, wifi_net_cb, LV_EVENT_CLICKED, (void*)(intptr_t)i);
    lv_obj_add_event_cb(r, wifi_net_cb, LV_EVENT_LONG_PRESSED, (void*)(intptr_t)i);
    lv_obj_t* t = label(r, &ms_font_13, cur ? C_ACCENT : C_TEXT, w_nets[i].ssid);
    lv_obj_set_width(t, SW - 110); lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    lv_obj_align(t, LV_ALIGN_LEFT_MID, 10, 0);
    char right[32];
    int bars = w_nets[i].rssi > -55 ? 4 : w_nets[i].rssi > -65 ? 3 : w_nets[i].rssi > -75 ? 2 : 1;
    snprintf(right, sizeof(right), "%s%s %d/4", cur ? "Connected · " : (w_nets[i].saved ? "Saved · " : ""), w_nets[i].secure ? LV_SYMBOL_EYE_CLOSE : "", bars);
    lv_obj_t* rl = label(r, &ms_font_11, C_MUTED, right);
    lv_obj_align(rl, LV_ALIGN_RIGHT_MID, -8, 0);
  }
}

// ------------------------------------------------------------------ MeshSonar page: sharing switches and the on-device analyzer
static lv_obj_t *s_sw_lbl[3], *s_sw_sub[3], *s_state, *s_stat[8], *s_bars[24], *s_chart_cap, *s_note;

static void sonar_back(lv_event_t* e) { (void)e; showPage(P_MORE); }
static void sonar_toggle(lv_event_t* e) {
  int i = (int)(intptr_t) lv_event_get_user_data(e);
  if (i == 0) MSUplink::setCapture(!MSUplink::captureOn());
  if (i == 1) MSUplink::setShare(!MSUplink::shareOn());
  if (i == 2) MSUplink::setWardrive(!MSUplink::wardriveOn());
  refresh_page(P_SONAR, false);
}

static void build_sonar() {
  lv_obj_t* p = pages[P_SONAR] = make_page(true);
  header(p, "MeshSonar", sonar_back, nullptr, nullptr, nullptr);
  lv_obj_t* body = scroll_list(p, SW, FH() - 34);
  lv_obj_set_pos(body, 0, 34);
  lv_obj_set_style_pad_all(body, 6, 0);
  lv_obj_set_style_pad_row(body, 6, 0);
  static const char* titles[3] = { "Log what this radio hears", "Share live to MeshSonar", "Wardrive: GPS track" };
  for (int i = 0; i < 3; i++) {
    lv_obj_t* c = card(body, SW - 12, 42);
    pressable(c);
    lv_obj_add_event_cb(c, sonar_toggle, LV_EVENT_CLICKED, (void*)(intptr_t)i);
    s_sw_lbl[i] = label(c, &ms_font_13, C_TEXT, titles[i]);
    lv_obj_align(s_sw_lbl[i], LV_ALIGN_TOP_LEFT, 10, 4);
    s_sw_sub[i] = label(c, &ms_font_11, C_MUTED, "");
    lv_obj_set_width(s_sw_sub[i], SW - 90); lv_label_set_long_mode(s_sw_sub[i], LV_LABEL_LONG_DOT);
    lv_obj_align(s_sw_sub[i], LV_ALIGN_BOTTOM_LEFT, 10, -4);
    lv_obj_t* pill = box(c, 48, 22, C_SURF_HI, 11);
    lv_obj_align(pill, LV_ALIGN_RIGHT_MID, -8, 0);
    label(pill, &ms_font_11, C_TEXT, "");
    lv_obj_center(lv_obj_get_child(pill, 0));
  }
  s_state = label(body, &ms_font_11, C_ON_ACCENT_CT, "");
  lv_obj_set_width(s_state, SW - 12);
  lv_label_set_long_mode(s_state, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_bg_color(s_state, C(C_ACCENT_CT), 0);
  lv_obj_set_style_bg_opa(s_state, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(s_state, 8, 0);
  lv_obj_set_style_pad_all(s_state, 6, 0);

  lv_obj_t* grid = box(body, SW - 12, LV_SIZE_CONTENT, NONE);
  flex(grid, LV_FLEX_FLOW_ROW_WRAP, 5, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  int cols = portrait() ? 2 : 4, w = (SW - 12 - (cols - 1) * 5) / cols;
  static const char* caps[8] = { "Heard 1 h", "Heard total", "Sent 1 h", "To upload", "Repeaters 1 h", "Best SNR", "Log", "GPS points" };
  for (int i = 0; i < 8; i++) {
    lv_obj_t* t = card(grid, w, 40);
    lv_obj_t* cl = label(t, &ms_font_11, C_MUTED, caps[i]); lv_obj_align(cl, LV_ALIGN_TOP_LEFT, 7, 2);
    s_stat[i] = label(t, &ms_font_15b, C_TEXT, "0"); lv_obj_align(s_stat[i], LV_ALIGN_BOTTOM_LEFT, 7, -2);
  }
  s_chart_cap = label(body, &ms_font_11, C_MUTED, "Packets heard per hour, last 24 h");
  lv_obj_t* chart = card(body, SW - 12, 64);
  int bw = (SW - 12 - 12) / 24;
  for (int i = 0; i < 24; i++) {
    s_bars[i] = box(chart, bw - 2, 2, i == 23 ? C_ACCENT : 0x2E5A66, 1);
    lv_obj_set_pos(s_bars[i], 6 + i * bw, 58);
  }
  s_note = label(body, &ms_font_11, C_MUTED, "");
  lv_obj_set_width(s_note, SW - 12);
  lv_label_set_long_mode(s_note, LV_LABEL_LONG_WRAP);
}

static void refresh_sonar() {
  bool on[3] = { MSUplink::captureOn(), MSUplink::shareOn(), MSUplink::wardriveOn() };
  const char* subs[3] = { "Kept on the radio, works with no network", MSUplink::stateText(), "Adds a position point every 15 s while GPS has a fix" };
  for (int i = 0; i < 3; i++) {
    lv_label_set_text(s_sw_sub[i], subs[i]);
    lv_obj_t* pill = lv_obj_get_child(lv_obj_get_parent(s_sw_lbl[i]), 2);
    lv_obj_set_style_bg_color(pill, C(on[i] ? C_ACCENT : C_SURF_HI), 0);
    lv_obj_t* pl = lv_obj_get_child(pill, 0);
    lv_label_set_text(pl, on[i] ? "On" : "Off");
    lv_obj_set_style_text_color(pl, C(on[i] ? C_ON_ACCENT : C_MUTED), 0);
  }
  MSUplink::Stats st; MSUplink::getStats(st);
  if (MSUplink::shareOn() && !MSWifi::connected())
    lv_label_set_text(s_state, "Sharing is on. The radio uploads when it is on Wi-Fi; until then everything is kept in its log.");
  else if (MSUplink::shareOn())
    lv_label_set_text_fmt(s_state, "%s · region %s · as observer %02X%02X%02X%02X", MSUplink::stateText(), MSUplink::iata(),
                          the_mesh.self_id.pub_key[0], the_mesh.self_id.pub_key[1], the_mesh.self_id.pub_key[2], the_mesh.self_id.pub_key[3]);
  else lv_label_set_text(s_state, "Sharing is off. Turn it on to send what this radio hears to MeshSonar (raw packets, signal, time).");
  char v[24];
  lv_label_set_text_fmt(s_stat[0], "%lu", (unsigned long)st.heard_hour);
  lv_label_set_text_fmt(s_stat[1], "%lu", (unsigned long)st.heard_total);
  lv_label_set_text_fmt(s_stat[2], "%lu", (unsigned long)st.sent_hour);
  lv_label_set_text_fmt(s_stat[3], "%lu", (unsigned long)st.pending_old);
  lv_label_set_text_fmt(s_stat[4], "%d", MSUplink::uniqueLastHops(3600));
  if (st.best_snr4 == -128) snprintf(v, sizeof(v), "-"); else snprintf(v, sizeof(v), "%.1f dB", st.best_snr4 / 4.0f);
  lv_label_set_text(s_stat[5], v);
  lv_label_set_text_fmt(s_stat[6], "%lu KB", (unsigned long)(st.log_bytes / 1024));
  lv_label_set_text_fmt(s_stat[7], "%lu", (unsigned long)st.gps_points);
  uint16_t h[24]; MSUplink::hourly(h);
  uint16_t mx = 1; for (int i = 0; i < 24; i++) if (h[i] > mx) mx = h[i];
  for (int i = 0; i < 24; i++) {
    int bh = 2 + (int)(h[i] * 50L / mx);
    lv_obj_set_height(s_bars[i], bh);
    lv_obj_set_y(s_bars[i], 58 - bh + 2);
  }
  lv_label_set_text_fmt(s_chart_cap, "Packets heard per hour, last 24 h (peak %u)", mx);
  if (MSUplink::backlogMax() < 7200)
    lv_label_set_text(s_note, "To upload = packets heard while sharing was on that have not reached MeshSonar yet. They are kept on the radio, even through power-off. Up to 1 hour old they go up now; older ones wait for the MeshSonar server update (kept up to 7 days).");
  else
    lv_label_set_text(s_note, "To upload = packets heard while sharing was on that have not reached MeshSonar yet. They are kept on the radio, even through power-off, and sent when it is online, up to 7 days old.");
}

// ------------------------------------------------------------------ refresh
static bool is_list_page(Page p) { return p == P_CHATS || p == P_THREAD || p == P_NODES || p == P_MAP || p == P_NEWCHAT || p == P_RFMON || p == P_DISCOVER; }

void refresh_page(Page p, bool lists) {
  switch (p) {
    case P_HOME: refresh_home(); break;
    case P_CHATS: if (lists) refresh_chats(); break;
    case P_THREAD: if (lists) refresh_thread(); break;
    case P_NODES: if (lists) refresh_nodes(); break;
    case P_MAP: if (lists) refresh_map(); break;
    case P_MORE: refresh_more(); break;
    case P_INFO: refresh_info(); break;
    case P_WIFI: refresh_wifi(); break;
    case P_SONAR: refresh_sonar(); break;
    case P_NEWCHAT: if (lists) refresh_newchat(); break;
    case P_CONTACT: refresh_contact(); break;
    case P_TOOLS: refresh_tools(); break;
    case P_RFMON: if (lists) refresh_rfmon(); break;
    case P_RADIO: refresh_radio(); break;
    case P_DISCOVER: if (lists) refresh_discover(); break;
    case P_SETTINGS: refresh_settings(); break;
    case P_GPS: refresh_gps(); break;
    case P_SENSORS: refresh_sensors(); break;
    case P_TERMINAL: refresh_terminal(); break;
    case P_SPECTRUM: refresh_spectrum(lists); break;
    case P_PROBE: refresh_probe(lists); break;
    case P_NOTIFY: refresh_notify(lists); break;
    case P_APPS: refresh_apps(lists); break;
    case P_APP: refresh_app(lists); break;
    case P_UPDATE: refresh_update(lists); break;
    case P_WEBCON: refresh_webcon(lists); break;
    case P_LINK: refresh_link(lists); break;
    default: break;
  }
}

void onEvent(Event e) { if (e == EV_MESSAGE) last_activity = millis(); list_dirty = true; }
void onDelivery(bool delivered) { notify_event(delivered ? NE_DELIVERED : NE_FAILED); }

// ------------------------------------------------------------------ build / rebuild (rotation)
static void build_ui() {
  scr = lv_screen_active();
  lv_obj_clean(scr);
  SW = lv_display_get_horizontal_resolution(disp);
  SH = lv_display_get_vertical_resolution(disp);
  lv_obj_set_style_bg_color(scr, C(C_BG), 0);
  lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
  for (int i = 0; i < P_COUNT; i++) pages[i] = nullptr;
  build_chrome();
  build_home(); build_chats(); build_thread(); build_nodes(); build_map(); build_more(); build_info(); build_wifi(); build_sonar();
  build_newchat(); build_contact(); build_tools(); build_rfmon(); build_radio(); build_discover();
  build_settings(); build_gps(); build_sensors(); build_terminal();
  build_spectrum(); build_probe(); build_notify(); build_apps(); build_app(); build_update(); build_webcon(); build_link();
  build_compose();
  showPage(cur_page);
  update_status();
  if (lock_active()) lock_show();   // rotation rebuilt the screens: redraw the lock pad at the new size
}

static void apply_rotation(int r) {
  r &= 3;
  if (r == rot && SW == lv_display_get_horizontal_resolution(disp)) return;
  rot = r;
  static const lv_display_rotation_t R[4] = { LV_DISPLAY_ROTATION_0, LV_DISPLAY_ROTATION_90, LV_DISPLAY_ROTATION_180, LV_DISPLAY_ROTATION_270 };
  bool kb_open = k_overlay && !lv_obj_has_flag(k_overlay, LV_OBJ_FLAG_HIDDEN);
  char draft[160] = "";
  if (kb_open) strncpy(draft, lv_textarea_get_text(k_ta), sizeof(draft) - 1);
  lv_display_set_rotation(disp, R[r]);
  build_ui();
  if (kb_open) { lv_textarea_set_text(k_ta, draft); compose_open(nullptr); }
}

static void save_rot_prefs() {
  Preferences p;
  if (!p.begin("msui", false)) return;
  p.putUChar("rot", rot); p.putBool("rlock", rot_locked); p.putBytes("rmap", rot_map, 4);
  p.end();
}

void setRotation(int q, bool lock) { rot_locked = lock; apply_rotation(q); save_rot_prefs(); refresh_page(cur_page, false); }
void setAutoRotate() { rot_locked = false; imu_candidate = -1; save_rot_prefs(); refresh_page(cur_page, false); }
void setRotationMap(const uint8_t m[4]) { memcpy(rot_map, m, 4); save_rot_prefs(); imu_candidate = -1; }
int rotation() { return rot; }
bool rotationLocked() { return rot_locked; }

// pick an orientation from gravity; flat on a table keeps the current one
static void imu_poll() {
  if (!IMU.isOk() || rot_locked || calibrating || screen_off) return;
  uint32_t now = millis();
  if (now < imu_next) return;
  imu_next = now + 100;
  int x, y, z;
  if (!IMU.read(x, y, z)) return;
  if (imu_log) Serial.printf("IMU x=%d y=%d z=%d\n", x, y, z);
  int dir = -1;
  const int TH = 600;   // ~0.6 g along the screen plane
  if (abs(y) > abs(x)) { if (y > TH) dir = 0; else if (y < -TH) dir = 2; }
  else { if (x < -TH) dir = 1; else if (x > TH) dir = 3; }
  if (dir < 0) { imu_candidate = -1; return; }
  if (dir != imu_candidate) { imu_candidate = dir; imu_since = now; return; }
  if (now - imu_since > 700 && rot_map[dir] != rot) apply_rotation(rot_map[dir]);
}

// ------------------------------------------------------------------ touch calibration (always in the base landscape frame)
static int rot_before_cal = 0;

static void cal_show_step() {
  lv_obj_set_pos(cal_target, CAL_T[cal_step][0] - 20, CAL_T[cal_step][1] - 20);
  if (cal_step < CAL_N)
    lv_label_set_text_fmt(cal_text, "Touch calibration%s\nTap the centre of each target  (%d of %d)",
                          cal_retries ? " (again, not accurate enough)" : "", cal_step + 1, CAL_N);
  else
    lv_label_set_text(cal_text, "Check\nTap the centre of this target");
}

void startCalibration() {
  wake();
  rot_before_cal = rot;
  if (rot != 0) apply_rotation(0);
  calibrating = true; cal_step = 0; cal_acc_n = 0;
  cal_layer = box(lv_screen_active(), 320, 240, C_BG);
  cal_text = label(cal_layer, &ms_font_13, C_TEXT, "");
  lv_obj_set_style_text_align(cal_text, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_align(cal_text, LV_ALIGN_CENTER, 0, 40);
  cal_target = box(cal_layer, 40, 40, NONE, 20);
  lv_obj_set_style_border_color(cal_target, C(C_ACCENT), 0);
  lv_obj_set_style_border_width(cal_target, 2, 0);
  lv_obj_t* hz = box(cal_target, 40, 2, C_ACCENT); lv_obj_center(hz);
  lv_obj_t* vt = box(cal_target, 2, 40, C_ACCENT); lv_obj_center(vt);
  lv_obj_t* dotc = box(cal_target, 6, 6, C_BEACON, 3); lv_obj_center(dotc);
  cal_show_step();
}

static void cal_finish(bool ok) {
  calibrating = false;
  if (cal_layer) { lv_obj_delete(cal_layer); cal_layer = nullptr; }
  if (ok) { TOUCH.saveCal(); cal_retries = 0; }
  apply_rotation(rot_before_cal);
  if (!ok) { cal_retries++; startCalibration(); }
}

static void cal_feed(bool down, int nx, int ny) {
  static bool was_down = false;
  static uint32_t down_since = 0;
  if (down) {
    if (!was_down) { down_since = millis(); cal_acc_x = cal_acc_y = 0; cal_acc_n = 0; }
    if (millis() - down_since > 80) { cal_acc_x += nx; cal_acc_y += ny; cal_acc_n++; }   // skip the first, noisy reports
    was_down = true;
    return;
  }
  if (was_down && cal_acc_n > 0) {
    float rx = (float)cal_acc_x / cal_acc_n, ry = (float)cal_acc_y / cal_acc_n;
    if (cal_step < CAL_N) {
      cal_raw[cal_step][0] = rx; cal_raw[cal_step][1] = ry;
      Serial.printf("CAL step %d raw=%.1f,%.1f\n", cal_step, rx, ry);
      cal_step++;
      if (cal_step == CAL_N) {
        if (!TOUCH.solveCal(CAL_T, cal_raw, CAL_N)) { Serial.println("CAL FAILED solve"); cal_finish(false); was_down = false; return; }
        // residual of the fit, for the log
        float worst = 0;
        for (int i = 0; i < CAL_N; i++) { int x, y; TOUCH.map(cal_raw[i][0], cal_raw[i][1], x, y); float e = hypotf(x - CAL_T[i][0], y - CAL_T[i][1]); if (e > worst) worst = e; }
        const MSTouchCal& c = TOUCH.cal();
        Serial.printf("CAL fit a=%.4f b=%.4f c=%.1f d=%.4f e=%.4f f=%.1f worst=%.1fpx\n", c.a, c.b, c.c, c.d, c.e, c.f, worst);
      }
      cal_show_step();
    } else {
      int x, y; TOUCH.map(rx, ry, x, y);
      float err = hypotf(x - CAL_T[CAL_N][0], y - CAL_T[CAL_N][1]);
      Serial.printf("CAL check error=%.1fpx %s\n", err, err <= 14 ? "OK" : "REDO");
      Serial.printf("CAL %s\n", err <= 14 ? "OK" : "FAILED check");
      cal_finish(err <= 14);   // fingertip spread on this glass is about +-8 px
    }
  }
  was_down = false;
}

// ------------------------------------------------------------------ public
void begin(UITask* task, MSDisplay* display) {
  T = task; D = display;
  setCpuFrequencyMhz(240);
  if (!D->isOn()) D->begin();
  TOUCH.begin();
  IMU.begin();
  {
    Preferences p;
    if (p.begin("msui", true)) {
      rot = p.getUChar("rot", 0) & 3; rot_locked = p.getBool("rlock", false);
      if (p.getBytesLength("rmap") == 4) p.getBytes("rmap", rot_map, 4);
      p.end();
    }
  }

  settings_load();
  lv_init();
  lv_tick_set_cb(tick_cb);
  disp = lv_display_create(320, 240);
  lv_display_set_flush_cb(disp, flush_cb);
  // LovyanGFX feeds the SPI bus from the CPU (no DMA), so the draw buffers can live in PSRAM; internal RAM is
  // kept for Bluetooth and Wi-Fi
  const size_t buf_bytes = 320 * 24 * 2;
  void* b1 = heap_caps_malloc(buf_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  void* b2 = heap_caps_malloc(buf_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  rot_buf = (uint8_t*) heap_caps_malloc(buf_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  lv_display_set_buffers(disp, b1, b2, buf_bytes, LV_DISPLAY_RENDER_MODE_PARTIAL);
  lv_theme_t* th = lv_theme_default_init(disp, C(C_ACCENT), C(C_BEACON), true, &ms_font_13);
  lv_display_set_theme(disp, th);

  indev = lv_indev_create();
  lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
  lv_indev_set_read_cb(indev, touch_cb);
  lv_indev_set_scroll_limit(indev, 8);

  int start_rot = rot; rot = -1;
  static const lv_display_rotation_t R[4] = { LV_DISPLAY_ROTATION_0, LV_DISPLAY_ROTATION_90, LV_DISPLAY_ROTATION_180, LV_DISPLAY_ROTATION_270 };
  rot = start_rot;
  lv_display_set_rotation(disp, R[rot]);
  build_ui();
  last_activity = millis();
  MSWifi::begin();
  if (!TOUCH.cal().valid && TOUCH.isOk()) startCalibration();
}

// IO button (GPIO 0): tap = back, hold 1 s = Home. A press on a dark screen only wakes it.
static Page parent_of(Page p) {
  switch (p) {
    case P_THREAD: case P_NEWCHAT: return P_CHATS;
    case P_CONTACT: return P_NODES;
    case P_RFMON: case P_DISCOVER: case P_GPS: case P_SENSORS: case P_TERMINAL: return P_TOOLS;
    case P_SPECTRUM: case P_PROBE: return P_TOOLS;
    case P_INFO: case P_WIFI: case P_SONAR: case P_TOOLS: case P_RADIO: case P_SETTINGS: return P_MORE;
    case P_NOTIFY: return P_SETTINGS;
    default: return P_HOME;
  }
}
static void button_back() {
  if (!lv_obj_has_flag(k_overlay, LV_OBJ_FLAG_HIDDEN)) compose_close();
  else showPage(parent_of(cur_page));
}
// double tap (Settings > IO button double tap): when an action is set, a single tap waits 350 ms for a second one
static uint32_t btn_tap_pending = 0;
static void button_double() {
  if (btn_double_action == 1) sleep_screen(true);
  else if (btn_double_action == 2) { the_mesh.advert(); toast("Advert", "Sent", -1); }
}
static void button_poll(uint32_t now) {
  static bool down = false, held = false, woke = false; static uint32_t t0 = 0;
  bool pressed = digitalRead(PIN_USER_BTN) == LOW;
  if (pressed && !down) { down = true; held = false; t0 = now; woke = screen_off; wake(); }
  else if (pressed && down && !held && !woke && now - t0 > 1000) {
    held = true; btn_tap_pending = 0;
    if (!lock_active()) { compose_close(); showPage(P_HOME); }
  } else if (!pressed && down) {
    down = false;
    if (!held && !woke && now - t0 > 30 && !lock_active()) {
      if (btn_double_action == 0) button_back();
      else if (btn_tap_pending) { btn_tap_pending = 0; button_double(); }
      else btn_tap_pending = now ? now : 1;
    }
  }
  if (btn_tap_pending && !down && now - btn_tap_pending > 350) { btn_tap_pending = 0; if (!lock_active() && !screen_off) button_back(); }
}

// hardware keyboard (CardKB codes: Enter 0x0D, Esc 0x1B, Backspace 0x08, Delete 0x7F, arrows 0xB4 left 0xB5 up
// 0xB6 down 0xB7 right). Typing into the compose / prompt field; Enter = send or OK, Esc = cancel (or back).
bool keyInput(uint8_t c) {
  last_activity = millis();
  if (screen_off) { wake(); return true; }
  if (calibrating) return false;
  if (yn_ov) { if (c == 0x0D) yn_close(true); else if (c == 0x1B) yn_close(false); return true; }
  if (lock_active()) return lock_key(c);
  bool open = !lv_obj_has_flag(k_overlay, LV_OBJ_FLAG_HIDDEN);
  if (!open) {
    if (c == 0x1B) { showPage(parent_of(cur_page)); return true; }
    if (cur_page == P_THREAD && c >= 0x20 && c < 0x7F) { thread_compose_open(); open = !lv_obj_has_flag(k_overlay, LV_OBJ_FLAG_HIDDEN); }
    if (!open) return false;
  }
  switch (c) {
    case 0x0D: compose_send(); break;
    case 0x1B: compose_cancel_cb(nullptr); break;
    case 0x08: lv_textarea_delete_char(k_ta); break;
    case 0x7F: lv_textarea_delete_char_forward(k_ta); break;
    case 0xB4: lv_textarea_cursor_left(k_ta); break;
    case 0xB7: lv_textarea_cursor_right(k_ta); break;
    case 0xB5: lv_textarea_cursor_up(k_ta); break;
    case 0xB6: lv_textarea_cursor_down(k_ta); break;
    default:
      if (c >= 0x20 && c < 0x7F) lv_textarea_add_char(k_ta, c);
      else return false;
  }
  return true;
}

static bool rebuild_pending = false;
void request_rebuild() { rebuild_pending = true; }

void loop() {
  uint32_t now = millis();
  button_poll(now);
  MSKbd::poll(now);
  notify_loop(now);
  clock_watch(now);
  if (rebuild_pending) {   // font size changed: rebuild every screen (never from inside an LVGL event)
    rebuild_pending = false;
    bool kb_open = !lv_obj_has_flag(k_overlay, LV_OBJ_FLAG_HIDDEN);
    char draft[160] = "";
    if (kb_open) strncpy(draft, lv_textarea_get_text(k_ta), sizeof(draft) - 1);
    build_ui();
    if (kb_open) { lv_textarea_set_text(k_ta, draft); compose_open(nullptr); }
  }
  if (yn_until && now > yn_until) yn_close(false);
  bool kb_open = !lv_obj_has_flag(k_overlay, LV_OBJ_FLAG_HIDDEN);
  if (!screen_off && !calibrating && screen_timeout_ms && now - last_activity > screen_timeout_ms && !kb_open) sleep_screen();
  imu_poll();
  if (toast_until && millis() > toast_until) { toast_until = 0; if (toast_obj) lv_obj_add_flag(toast_obj, LV_OBJ_FLAG_HIDDEN); }
  MSWifi::loop();
  MSOta::loop();
  MSWeb::serviceUI();                              // web console requests that need UI/mesh data run here
  if (MSWeb::busy()) PACK.close();                 // never read tiles while the partition is being rewritten
  if (MSWeb::takePackChanged()) { PACK.open(); for (int i = 0; i < 9; i++) m_slot_key[i] = 0xFFFFFFFF; list_dirty = true; }
  if (!calibrating && now - last_status > 1000) { last_status = now; update_status(); if (ss_ov) saver_update(); }
  MSRf::loop();                                   // spectrum scan bursts and signal probes (MSUIRf.cpp)

  // never rebuild lists under a finger, or right after a touch (that is what cancels taps and scrolls)
  bool quiet = !finger_down && now - last_touch_ms > 1500 && !kb_open && !calibrating;
  if (T->changeSeq() != last_seq) { last_seq = T->changeSeq(); list_dirty = true; }
  if (quiet && list_dirty && is_list_page(cur_page) && now - last_list_refresh > 500) {
    list_dirty = false; last_list_refresh = now;
    refresh_page(cur_page, true);
  }
  if (quiet && now - last_label_refresh > 2000) {
    last_label_refresh = now;
    if (!is_list_page(cur_page)) refresh_page(cur_page, false);
  }
  lv_timer_handler();
}

void injectTap(int x, int y, uint32_t hold_ms) { inj_x2 = -1; inj_x = x; inj_y = y; inj_until = millis() + hold_ms; }
void injectDrag(int x1, int y1, int x2, int y2, uint32_t ms) {
  inj_x = x1; inj_y = y1; inj_x2 = x2; inj_y2 = y2; inj_start = millis(); inj_len = ms ? ms : 1; inj_until = millis() + ms + 60;
}
MSTouch* touch() { return &TOUCH; }
MSImu* imu() { return &IMU; }
void setTouchLog(bool on) { touch_log = on; }
void setImuLog(bool on) { imu_log = on; }

// Renders the active screen in 24-line strips into a small buffer (same method as lv_snapshot, without a full-frame
// allocation, so it works while TLS and the map cache hold most of the PSRAM).
void screenshot() {
  lv_refr_now(disp);
  lv_obj_t* target = lv_screen_active();
  lv_area_t full; lv_obj_get_coords(target, &full);
  int32_t w = lv_area_get_width(&full), h = lv_area_get_height(&full);
  const int32_t SH_ = 24;
  lv_draw_buf_t* buf = lv_draw_buf_create(w, SH_, LV_COLOR_FORMAT_RGB565, LV_STRIDE_AUTO);
  if (!buf) { Serial.println("SHOT ERR"); return; }
  uint32_t stride = buf->header.stride;
  Serial.printf("SHOT %u %u %u\n", (unsigned)w, (unsigned)h, (unsigned)stride);
  lv_display_t* disp_old = lv_refr_get_disp_refreshing();
  lv_display_t* d = lv_obj_get_display(target);
  for (int32_t y = full.y1; y <= full.y2; y += SH_) {
    int32_t rows = (full.y2 - y + 1) < SH_ ? (full.y2 - y + 1) : SH_;
    lv_draw_buf_clear(buf, NULL);
    lv_area_t a = { full.x1, y, full.x2, y + rows - 1 };
    lv_layer_t layer; lv_memzero(&layer, sizeof(layer));
    layer.draw_buf = buf;
    layer.buf_area = { full.x1, y, full.x1 + w - 1, y + SH_ - 1 };
    layer.color_format = LV_COLOR_FORMAT_RGB565;
    layer._clip_area = a; layer.phy_clip_area = a;
#if LV_DRAW_TRANSFORM_USE_MATRIX
    lv_matrix_identity(&layer.matrix);
#endif
    lv_layer_t* layer_old = d->layer_head;
    d->layer_head = &layer;
    lv_refr_set_disp_refreshing(d);
    lv_obj_redraw(&layer, target);
    lv_obj_redraw(&layer, lv_layer_top());   // lock pad, banners and the keyboard draw on the top layer
    while (layer.draw_task_head) { lv_draw_dispatch_wait_for_request(); lv_draw_dispatch(); }
    d->layer_head = layer_old;
    Serial.write(buf->data, (size_t)stride * rows);
  }
  lv_refr_set_disp_refreshing(disp_old);
  Serial.flush();
  Serial.println("\nEND");
  lv_draw_buf_destroy(buf);
}

}  // namespace MSUI
