// MeshSonar touch UI (LVGL 9). Screens follow the MeshSonar Firmware mockups. Works in all four orientations:
// LVGL rotates the frame in software and maps touches through the same rotation, so touch always follows the UI.
#include "MSUIPriv.h"
#ifdef MS_TDECK_UI
#include "MSKit.h"
#include "MSKeysTDeck.h"
#endif
#include "MSUIFocus.h"
#include "MSReact.h"
#include "MSPresence.h"
#include "MSUnits.h"
#include "MSIcons.h"
#include "MSCmd.h"
#include "MSBrokers.h"
#include "MSTcp.h"
#include "MSBoard.h"
#include "MSFsWriter.h"
#include "MSTouch.h"
#include "MSImu.h"
#include "MSWifi.h"
#include "MSUplink.h"
#include "MSNetStats.h"
#include "MSOta.h"
#include "MSHandoff.h"
#include "MSKeyboard.h"
#include "MSHomeData.h"
#include "MSDrive.h"
#include "MSSd.h"
#include <SPIFFS.h>
#include <lvgl.h>
#include <src/draw/lv_draw_private.h>
#include <src/core/lv_obj_draw_private.h>
#include <src/core/lv_refr_private.h>
#include <src/display/lv_display_private.h>
#include <src/widgets/buttonmatrix/lv_buttonmatrix_private.h>   // the key rectangles, for nearest-key picking
#include <src/widgets/textarea/lv_textarea_private.h>           // where the cursor stands
#include "MSKeySnap.h"
#ifdef MS_TOUCH_SHARES_LCD_RESET
#include "MSTapReach.h"
#endif
#include "MSPredict.h"
#include "MSCliCore.h"
#include <target.h>
#include <esp_heap_caps.h>
#include <Preferences.h>
#include <time.h>
#include <math.h>


#ifdef MS_NO_TOUCH
LV_FONT_DECLARE(ms_plex_sans_11);
#endif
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
int DW = 320, RAIL = 0;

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
static uint32_t sent_ms = 0;           // a message went out by a touch on Send at that time (0: a while ago)
static int touch_x = 0, touch_y = 0;   // where the last touch that counted landed
static uint32_t last_touch_ms = 0;
static uint32_t last_person_ms = 0;   // last touch, key or button press that did something (MSPresence.h)

// touch calibration was removed in 0.3 (the mapping is fixed, MSTouch::map); kept false so the guards below stay simple
static const bool calibrating = false;

// screen power
uint32_t last_activity = 0;
static bool screen_off = false;
bool person_here() { return MSPresence::here(!screen_off, millis(), last_person_ms); }

// ---- UI objects (rebuilt on rotation) ----
lv_obj_t* scr;
static lv_obj_t *status_time, *status_icons, *status_ble, *status_net, *status_unread, *status_newrpt, *status_drive;
static lv_obj_t* nav; static lv_obj_t* nav_btn[7]; static lv_obj_t* nav_badge;
lv_obj_t* pages[P_COUNT];
Page cur_page = P_CHATS;   // v2: boot to Chats, as the phone app
static lv_obj_t *k_overlay, *k_ta, *k_kb, *k_to;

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
  lv_obj_t* o = box(parent, w, h, C_SURF, 12);
  lv_obj_set_style_border_color(o, C(C_OUTLINE_V), 0);
  lv_obj_set_style_border_width(o, BORDER_W, 0);   // 2 px in High contrast
  return o;
}

int dash_top() { return 4 + lv_font_get_line_height(&ms_font_11) + 2; }
lv_obj_t* dash_card(lv_obj_t* parent, int w, int h, const char* icon, const char* title, uint32_t color, lv_obj_t** title_out) {
  lv_obj_t* k = card(parent, w, h);
  lv_obj_set_style_radius(k, 10, 0);
  lv_obj_t* ic = label(k, &ms_icons_14, color, icon);
  lv_obj_set_pos(ic, 7, 4);
  lv_obj_t* t = label(k, &ms_font_11, color, title);
  lv_obj_set_pos(t, 7 + 17, 4 + (14 - lv_font_get_line_height(&ms_font_11)) / 2);
  lv_obj_set_style_text_letter_space(t, w >= 110 ? 1 : 0, 0);   // narrow cards (landscape, beside the rail): no tracking
  if (lv_text_get_width(title, strlen(title), lv_obj_get_style_text_font(t, 0), 1) > w - 30) lv_obj_set_style_text_letter_space(t, 0, 0);
  lv_obj_set_width(t, w - 7 - 17 - 6); lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);   // never past the card edge (uiaudit)
  if (title_out) *title_out = t;
  return k;
}
lv_obj_t* icon_badge(lv_obj_t* parent, const char* icon, uint32_t color, int size) {
  lv_obj_t* b = box(parent, size, size, color, size / 2);
  lv_obj_set_style_bg_opa(b, LV_OPA_20, 0);
  lv_obj_t* l = label(b, &ms_icons_14, color, icon);
  lv_obj_center(l);
  return b;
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
  // every tappable thing gets a touch area of at least 44 px on its short side, whatever size it is drawn: the extra
  // reaches past its edges (uiaudit found 80 targets under 40 px on 21 screens, 2026-12-06). Sizes are often set after
  // this call, so it is worked out again whenever the object's size changes.
  static auto fit = [](lv_obj_t* t) {
    int32_t w = lv_obj_get_width(t), h = lv_obj_get_height(t), m = w < h ? w : h;
    int32_t ext = m >= 44 ? 4 : (44 - m + 1) / 2;
    if (ext > 12) ext = 12;
    lv_obj_set_ext_click_area(t, ext);
  };
  lv_obj_add_event_cb(o, [](lv_event_t* e) { fit((lv_obj_t*) lv_event_get_target(e)); }, LV_EVENT_SIZE_CHANGED, nullptr);
  fit(o);
}

// Close and back buttons in the top left corner. The widget below them (a list, the text field) covered their margin, so
// held upright only 30 to 34 px could be hit, and a finger near the edge of the glass often lands lower than it looks
// (bug report, 2026-12-25). A clear area over the corner passes its taps on to the button. It has to stay above what is
// built after it: build_ui lifts all of them at the end.
static lv_obj_t* reach_all[32]; static int reach_n = 0;
lv_obj_t* corner_reach(lv_obj_t* parent, lv_obj_t* b, int h) {
  lv_obj_t* a = box(parent, 58, h, NONE);
  lv_obj_add_flag(a, (lv_obj_flag_t)(LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_IGNORE_LAYOUT));
  lv_obj_set_pos(a, 0, 0);
#ifdef MS_KEY_NAV
  lv_obj_add_flag(a, KEY_SKIP);   // the arrows stand on the button itself
#endif
  lv_obj_add_event_cb(a, [](lv_event_t* e) {
    lv_obj_t* t = (lv_obj_t*) lv_event_get_user_data(e);
    switch (lv_event_get_code(e)) {
      case LV_EVENT_PRESSED: lv_obj_add_state(t, LV_STATE_PRESSED); break;
      case LV_EVENT_RELEASED: case LV_EVENT_PRESS_LOST: lv_obj_remove_state(t, LV_STATE_PRESSED); break;
      case LV_EVENT_CLICKED: lv_obj_send_event(t, LV_EVENT_CLICKED, nullptr); break;   // last: the button may delete both
      default: break;
    }
  }, LV_EVENT_ALL, b);
  return a;
}
void reach_later(lv_obj_t* parent, lv_obj_t* b) { if (reach_n < 32) reach_all[reach_n++] = corner_reach(parent, b); }

lv_obj_t* button(lv_obj_t* parent, int w, int h, uint32_t bg, uint32_t fg, const char* txt, lv_event_cb_t cb, void* ud) {
  lv_obj_t* b = box(parent, w, h, bg, 7);
  pressable(b);
  // High contrast: surface-coloured buttons are near black on black, so they get the white outline cards have
  if (BORDER_W > 1 && (bg == C_SURF || bg == C_SURF_HI || bg == C_SURF_HST)) {
    lv_obj_set_style_border_color(b, C(C_OUTLINE_V), 0);
    lv_obj_set_style_border_width(b, BORDER_W, 0);
  }
  if (txt) { lv_obj_t* l = label(b, &ms_font_13, fg, txt); lv_obj_center(l); }
  if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
  return b;
}

// ------------------------------------------------------------------ fact grids (GPS, Device info, Radio stats)
static const int FACT_GAP = 4;
lv_obj_t* fact_grid(lv_obj_t* parent, int w) {
  lv_obj_t* g = box(parent, w, LV_SIZE_CONTENT, NONE);
  flex(g, LV_FLEX_FLOW_ROW_WRAP, FACT_GAP, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  lv_obj_set_user_data(g, (void*)(intptr_t)w);   // coords are not laid out yet when cells are added
  return g;
}
lv_obj_t* fact(lv_obj_t* grid, int span, const char* key) {
  int gw = (int)(intptr_t) lv_obj_get_user_data(grid);
  bool full = font_large || span == F_FULL || (span == F_WIDE && portrait());
  int w = full ? gw : (gw - FACT_GAP) / 2;
  int lk = lv_font_get_line_height(&ms_font_11), lv = lv_font_get_line_height(&ms_font_13);
  bool wide = full && portrait();   // a long value on an upright screen takes a second line instead of dots
  lv_obj_t* c = box(grid, w, wide ? LV_SIZE_CONTENT : 3 + lk + lv + 3, C_SURF, 6);
  if (wide) lv_obj_set_style_pad_bottom(c, 4, 0);
  lv_obj_t* k = label(c, &ms_font_11, C_MUTED, key);
  lv_obj_set_size(k, w - 12, lk); lv_label_set_long_mode(k, LV_LABEL_LONG_DOT);
  lv_obj_set_pos(k, 7, 2);
  lv_obj_t* v = label(c, &ms_font_13, C_TEXT, "-");
  lv_obj_set_size(v, w - 12, wide ? LV_SIZE_CONTENT : lv); lv_label_set_long_mode(v, wide ? LV_LABEL_LONG_WRAP : LV_LABEL_LONG_DOT);
  lv_obj_set_pos(v, 7, 2 + lk);
  return v;
}
lv_obj_t* fact_caption(lv_obj_t* parent, const char* t) {
  lv_obj_t* l = label(parent, &ms_font_11, C_ACCENT, t);
  lv_obj_set_style_pad_top(l, 4, 0);
  lv_obj_set_style_pad_left(l, 2, 0);
  return l;
}
bool lbl_set(lv_obj_t* l, const char* t) {
  if (!l || !strcmp(lv_label_get_text(l), t)) return false;
  lv_label_set_text(l, t);
  return true;
}
bool lbl_fits(lv_obj_t* l, const lv_font_t* f, const char* t) {
  return (int)lv_text_get_width(t, strlen(t), f, 0) <= (int)lv_obj_get_style_width(l, 0);
}
void lbl_set_fit(lv_obj_t* l, const lv_font_t* f, const lv_font_t* small, const char* t) {
  if (!l) return;
  const lv_font_t* want = lbl_fits(l, f, t) ? f : small;
  if (lv_obj_get_style_text_font(l, 0) != want) lv_obj_set_style_text_font(l, want, 0);
  lbl_set(l, t);
}
void lbl_set_first_fit(lv_obj_t* l, const char* const* texts, int nt, const lv_font_t* const* fonts, int nf) {
  if (!l || nt <= 0 || nf <= 0) return;
  const char* t = texts[nt - 1]; const lv_font_t* f = fonts[nf - 1];
  bool found = false;
  for (int i = 0; i < nf && !found; i++)
    for (int j = 0; j < nt && !found; j++)
      if (lbl_fits(l, fonts[i], texts[j])) { f = fonts[i]; t = texts[j]; found = true; }
  if (lv_obj_get_style_text_font(l, 0) != f) lv_obj_set_style_text_font(l, f, 0);
  lbl_set(l, t);
}
void lbl_color(lv_obj_t* l, uint32_t c) {
  if (!l) return;
  lv_color_t want = C(c);
  if (!lv_color_eq(lv_obj_get_style_text_color(l, LV_PART_MAIN), want)) lv_obj_set_style_text_color(l, want, 0);
}

// ------------------------------------------------------------------ launcher tiles (Home, Tools, More)
int tile_cols() { return portrait() ? 2 : 3; }   // v2: 3 across beside the rail; 2 in portrait, as Settings (at 72 px wide "Searching" broke mid-word)
int tile_w(int grid_w) { int c = tile_cols(); return (grid_w - (c - 1) * TILE_GAP) / c; }
int tile_h() {   // icon, name and status line, from the font heights (v2 fonts are taller)
  // the status gets two lines ("Nearby o...", "Heard 5..." were cut on one at 3 across)
  return 12 + lv_font_get_line_height(&ms_icons_22) + lv_font_get_line_height(&ms_font_13) + 2 * lv_font_get_line_height(&ms_font_11);
}

lv_obj_t* tile_grid(lv_obj_t* parent, int w) {
  lv_obj_t* g = box(parent, w, LV_SIZE_CONTENT, NONE);
  flex(g, LV_FLEX_FLOW_ROW_WRAP, TILE_GAP, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  return g;
}

static int text_w(const char* t, const lv_font_t* f) { return lv_text_get_width(t, strlen(t), f, 0); }

bool tiles_as_rows = false;
lv_obj_t* tile(lv_obj_t* grid, int w, const char* icon, const char* name, lv_event_cb_t cb, void* ud,
               lv_obj_t** status_out, const lv_font_t* icon_font, uint32_t icon_color) {
  if (tiles_as_rows) {   // list view: icon, name and status in a 44 px row
    lv_obj_t* t = card(grid, w, KEYSZ(44, 30));
    pressable(t);
    lv_obj_add_flag(t, LV_OBJ_FLAG_USER_1);
    if (cb) lv_obj_add_event_cb(t, cb, LV_EVENT_CLICKED, ud);
    lv_obj_t* ic = label(t, icon_font ? icon_font : &ms_font_22c, icon_color, icon);
    lv_obj_align(ic, LV_ALIGN_LEFT_MID, 8, 0);
    lv_obj_t* nm = label(t, &ms_font_13, C_TEXT, name);
    lv_obj_align(nm, LV_ALIGN_LEFT_MID, 42, 0);
    int nw = text_w(name, &ms_font_13);
    lv_obj_t* st = label(t, &ms_font_11, C_MUTED, "");
    int sw = w - 42 - nw - 20; if (sw < 20) sw = 20;
    lv_obj_set_size(st, sw, lv_font_get_line_height(&ms_font_11));
    lv_obj_set_style_text_align(st, LV_TEXT_ALIGN_RIGHT, 0);
    lv_label_set_long_mode(st, LV_LABEL_LONG_DOT);
    lv_obj_align(st, LV_ALIGN_RIGHT_MID, -8, 0);
    if (status_out) *status_out = st;
    return t;
  }
  int h = tile_h(), room = w - 6;
  lv_obj_t* t = card(grid, w, h);
  pressable(t);
  lv_obj_add_flag(t, LV_OBJ_FLAG_USER_1);   // marks a tile for the console ("tiles", "tile")
  if (cb) lv_obj_add_event_cb(t, cb, LV_EVENT_CLICKED, ud);
  // the name: 13 px when it fits, else 11 px, else 11 px on two lines
  const lv_font_t* f = &ms_font_13;
  if (text_w(name, f) > room) f = &ms_font_11;
  bool two = text_w(name, f) > room;
  lv_obj_t* ic = label(t, icon_font ? icon_font : &ms_font_22c, icon_color, icon);
  int ih = lv_font_get_line_height(&ms_icons_22);
  lv_obj_align(ic, LV_ALIGN_TOP_MID, 0, two ? 0 : 3);
  lv_obj_t* nm = label(t, f, C_TEXT, name);
  if (two) lv_obj_set_width(nm, room); else lv_obj_set_size(nm, room, lv_font_get_line_height(f));   // one line: dots, never wrap
  lv_obj_set_style_text_align(nm, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_style_text_line_space(nm, -2, 0);
  lv_label_set_long_mode(nm, two ? LV_LABEL_LONG_WRAP : LV_LABEL_LONG_DOT);
  lv_obj_align(nm, LV_ALIGN_TOP_MID, 0, two ? ih - 2 : ih + 3);
  lv_obj_t* st = label(t, &ms_font_11, C_MUTED, "");
  lv_obj_set_size(st, room, 2 * lv_font_get_line_height(&ms_font_11));
  lv_obj_set_style_text_align(st, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_style_text_line_space(st, -2, 0);
  lv_label_set_long_mode(st, LV_LABEL_LONG_DOT);   // wraps to a second line, dots only past it
  lv_obj_align(st, LV_ALIGN_TOP_MID, 0, (two ? ih - 2 + 2 * lv_font_get_line_height(f) - 2 : ih + 3 + lv_font_get_line_height(f)));
  if (status_out) *status_out = st;
  return t;
}

void tile_set_status(lv_obj_t* st, const char* txt, bool hot) {
  if (!st) return;
  if (strcmp(lv_label_get_text(st), txt) != 0) lv_label_set_text(st, txt);
  bool was = lv_obj_get_user_data(st) != nullptr;
  if (was != hot) {
    lv_obj_set_user_data(st, hot ? (void*)1 : nullptr);
    lv_obj_set_style_text_color(st, C(hot ? C_ACCENT : C_MUTED), 0);
  }
}

// serial console: list the tiles on the current page, or scroll one into view and tap it. Walks the page tree (no table).
static lv_obj_t* tile_walk(lv_obj_t* o, int& idx, int want, const char* name, bool print) {
  uint32_t c = lv_obj_get_child_count(o);
  for (uint32_t i = 0; i < c; i++) {
    lv_obj_t* ch = lv_obj_get_child(o, i);
    if (lv_obj_has_flag(ch, LV_OBJ_FLAG_HIDDEN)) continue;
    if (!lv_obj_has_flag(ch, LV_OBJ_FLAG_USER_1)) { lv_obj_t* r = tile_walk(ch, idx, want, name, print); if (r) return r; continue; }
    const char* nm = lv_label_get_text(lv_obj_get_child(ch, 1));
    const char* stt = lv_label_get_text(lv_obj_get_child(ch, 2));
    if (print) {
      lv_area_t a; lv_obj_get_coords(ch, &a);
      int cx = (a.x1 + a.x2) / 2, cy = (a.y1 + a.y2) / 2;
      bool vis = cy > 18 && cy < SH - 36;
      Serial.printf("TILE %d \"%s\" status=\"%s\" x=%d y=%d %s\n", idx, nm, stt, cx, cy, vis ? "visible" : "scrolled off");
    } else if ((want >= 0 && idx == want) || (name && strncasecmp(nm, name, strlen(name)) == 0)) return ch;
    idx++;
  }
  return nullptr;
}

bool tile_console(const char* cmd, const char* arg) {
  if (strcmp(cmd, "tiles") == 0) {
    int idx = 0;
    lv_obj_update_layout(pages[cur_page]);
    Serial.printf("TILES page=%s %dx%d\n", page_name(cur_page), SW, SH);
    tile_walk(pages[cur_page], idx, -1, nullptr, true);
    Serial.printf("TILES %d\n", idx);
    return true;
  }
  if (strcmp(cmd, "tile") != 0) return false;
  if (!arg || !*arg) { Serial.println("ERR tile <n|name> [show]"); return true; }
  char q[32]; strlcpy(q, arg, sizeof(q));
  bool show = false;
  size_t L = strlen(q);
  if (L > 5 && strcasecmp(q + L - 5, " show") == 0) { show = true; q[L - 5] = 0; }
  char* end = nullptr; long n = strtol(q, &end, 10);
  bool num = end && *end == 0 && end != q;
  int idx = 0;
  lv_obj_t* t = tile_walk(pages[cur_page], idx, num ? (int)n : -1, num ? nullptr : q, false);
  if (!t) { Serial.printf("ERR no tile \"%s\" on page %s (try: tiles)\n", q, page_name(cur_page)); return true; }
  lv_obj_scroll_to_view_recursive(t, LV_ANIM_OFF);
  lv_obj_update_layout(pages[cur_page]);
  lv_area_t a; lv_obj_get_coords(t, &a);
  char nm[32]; strlcpy(nm, lv_label_get_text(lv_obj_get_child(t, 1)), sizeof(nm));   // copied: a tap can rebuild the screen
  Serial.printf("TILE \"%s\" x=%d y=%d\n", nm, (int)(a.x1 + a.x2) / 2, (int)(a.y1 + a.y2) / 2);
  if (show) { Serial.println("OK shown (tap x y to press it)"); return true; }
  char was[12]; strlcpy(was, page_name(cur_page), sizeof(was));
  last_activity = millis();
  lv_obj_send_event(t, LV_EVENT_CLICKED, nullptr);
  Serial.printf("OK tile \"%s\" %s -> %s\n", nm, was, page_name(cur_page));
  return true;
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
  if (clock_24) snprintf(out, n, "%02d:%02d", lt.tm_hour, lt.tm_min);
  else snprintf(out, n, "%d:%02d", lt.tm_hour % 12 ? lt.tm_hour % 12 : 12, lt.tm_min);   // 12-hour (Settings > Clock)
}
// the status bar adds AM / PM in 12-hour mode
void fmt_clock_ampm(char* out, size_t n, uint32_t t) {
  fmt_clock(out, n, t);
  if (!clock_24 && t >= 1700000000UL) { time_t tt = t; struct tm lt; localtime_r(&tt, &lt); size_t l = strlen(out); snprintf(out + l, n - l, lt.tm_hour < 12 ? " AM" : " PM"); }
}

#ifdef MS_USB_ABOVE_MV
bool on_usb() { return T->battMv() > MS_USB_ABOVE_MV; }   // the board measures the USB voltage then: the battery is not known
#endif
int batt_pct() { return batt_percent(T->battMv()); }   // scale: Settings > Battery

// screen saver (Settings > Display > Idle screen): Home (clock, new messages, how to wake it) on a dim screen
// instead of turning the screen off. The page you were on is pushed on the back stack; waking goes back to it.
static bool ss_on = false;
static uint8_t ss_bright = 0;
uint32_t tab_color(int i) {
  (void)i; return C_ACCENT;   // every tab in the one main colour, orange (Andy: "i dont like all the tabs different")
}
static void show_page(Page p, bool push);
void nav_back();
// The chosen brightness (0-255). While the dim clock shows, the screen itself is darker: that is not the setting.
static uint8_t bright_saved = 0; static uint32_t bright_save_at = 0;
uint8_t brightness() { return ss_on && ss_bright ? ss_bright : D ? D->getBrightness() : 0; }
int brightness_pct() { return (brightness() * 100 + 127) / 255; }
void set_brightness(uint8_t b) {
  if (ss_on) ss_bright = b; else if (D) D->setBrightness(b);
  bright_save_at = (millis() + 1500) | 1;   // saved once the slider rests
}
void brightness_load(uint8_t b) { if (b >= 10 && D) D->setBrightness(b); bright_saved = brightness(); }
static void brightness_loop() {
  if (!bright_save_at || (int32_t)(millis() - bright_save_at) < 0) return;
  bright_save_at = 0;
  uint8_t b = brightness();
  if (b == bright_saved) return;
  Preferences p; if (p.begin("msui", false)) { p.putUChar("bri", b); p.end(); bright_saved = b; }
}
static void saver_show() {
  if (ss_on) return;
  ss_on = true;
  if (cur_page != P_HOME) show_page(P_HOME, true);
  lv_obj_move_foreground(pages[P_HOME]);
  ss_bright = D->getBrightness();
  D->setBrightness(ss_bright && ss_bright < 24 ? ss_bright : 24);
}
bool saver_dim() { return ss_on; }
// a touch on the dimmed lock screen lights it and counts as a touch there (a tile opens, beside the tiles: back)
static bool first_touch = false;
// A pocket lights the screen by touch and goes on touching. Until something shows that a person is there (the button, a
// key, four letters typed at a person's pace, a message sent or a drive confirmed), Start drive asks for a second touch
// within 4 s. Asleep again, it starts over. The lock screen's own Start and Stop always ask. Send never asks: one touch
// sends (Andy, 2026-12-27).
static bool person = true; static uint32_t drive_ask = 0;
static void person_typing() {
  static uint32_t last = 0; static int n = 0; uint32_t now = millis();
  n = now - last < 1000 ? n + 1 : 0; last = now;
  if (n >= 3) person = true;
}
bool drive_asking() { if (drive_ask && (int32_t)(drive_ask - millis()) <= 0) drive_ask = 0; return drive_ask; }
bool drive_confirm(bool always) {
  if ((person && !always) || drive_asking()) { drive_ask = 0; person = true; return true; }
  drive_ask = (millis() + 4000) | 1;
  return false;
}
void person_sure() { person = true; }
bool touch_waits() { return wake_button_only && !person; }   // for the button
bool saver_first_touch() { return first_touch; }
static void saver_light(bool by_touch) { first_touch = by_touch; ss_on = false; screen_off = false; last_activity = millis(); D->setBrightness(ss_bright ? ss_bright : 192); refresh_home(); }
static void saver_hide() {
  if (!ss_on) return;
  ss_on = false;
  D->setBrightness(ss_bright ? ss_bright : 192);
  if (cur_page == P_HOME) nav_back();
}

#ifdef MS_TOUCH_SHARES_LCD_RESET
// V4-R8: after the screen slept, touches can land further from the finger than before (seen by others on this kit). The
// controller starts anew with each wake, and only with no
// finger on the glass: a finger there would become part of the new zero. A touch that wakes the screen therefore lights
// it when it lifts; held longer than HELD_MS the screen lights at once and the new start follows the lift.
static const uint32_t HELD_MS = 600;
static uint32_t wake_held = 0; static bool fresh_due = false;
static uint8_t wake_fresh = 1;   // console "twake 0": wake as before 2.4.21, to compare on a radio
static void touch_fresh() {
  uint32_t t0 = millis();
  fresh_due = false; wake_held = 0;
  D->waitIdle();
  D->turnOnFresh();
  TOUCH.reset(false);
  lv_obj_invalidate(lv_screen_active());
  lv_obj_invalidate(lv_layer_top());
  Serial.printf("TOUCH new start after the screen was off (%lu ms)\n", (unsigned long)(millis() - t0));
}
static void screen_on() {
  if (!wake_fresh) { D->turnOn(); return; }
  if (TOUCH.fingerDown()) { D->turnOn(); fresh_due = true; } else touch_fresh();
}
static void sense_watch() {   // the touch test read the controller's memory and it did not go back to touch reports
  if (!TOUCH.sense().lost()) return;
  Serial.println("TOUCH no touch reports after the test read the sensors: resetting the touch controller");
  touch_fresh();
}
void touchWake(int on) { if (on >= 0) wake_fresh = on ? 1 : 0; Serial.printf("OK twake %u\n", wake_fresh); }
#else
static void screen_on() { D->turnOn(); }
#endif

#ifdef MS_TDECK_UI
// Pocket lock (Andy, 1 Jan 2027: "It gets turned on when in your pocket"): the screen is dark and neither touch nor the ball does
// anything. A key lights a small clock for 5 s, a second key opens. Several keys at once, or one held down, are a pocket.
extern uint8_t pl_wake, pl_auto; extern bool pl_light; void pl_load();
enum { PL_OFF, PL_DARK, PL_PEEK };
static uint8_t pl = PL_OFF; static uint32_t pl_at = 0, pl_dark_at = 0, pl_keys[3]; static lv_obj_t* pl_ov = nullptr;
bool pocket_locked() { return pl != PL_OFF; }
static void pl_screen(bool on) {
  if (pl_ov) { lv_obj_delete(pl_ov); pl_ov = nullptr; }
  if (!on) { if (D->isOn()) D->turnOff(); setCpuFrequencyMhz(80); return; }
  setCpuFrequencyMhz(240);
  pl_ov = box(lv_layer_top(), DW, SH, C_BG); lv_obj_add_flag(pl_ov, LV_OBJ_FLAG_CLICKABLE);
  char t[24]; fmt_clock_ampm(t, sizeof(t), rtc_clock.getCurrentTime());
  lv_obj_t* c = label(pl_ov, &ms_font_52c, C_TEXT, ""); { char d[8]; strlcpy(d, t, 6); if (d[4] == ' ') d[4] = 0; lv_label_set_text(c, d); } lv_obj_align(c, LV_ALIGN_CENTER, 0, -34);
  char b[64]; int un = T->unread();
  if (un) snprintf(b, sizeof(b), "%d new message%s", un, un == 1 ? "" : "s"); else strcpy(b, "No new messages");
  lv_obj_t* u = label(pl_ov, &ms_font_15b, un ? C_ACCENT : C_MUTED, b); lv_obj_align(u, LV_ALIGN_CENTER, 0, 14);
  if (on_usb()) strcpy(b, "On USB power"); else snprintf(b, sizeof(b), "Battery %d%%", batt_pct());
  if (MSDrive::state() == MSDrive::RUNNING) strlcat(b, "  ·  Drive running", sizeof(b));
  lv_obj_t* s = label(pl_ov, &ms_font_11, C_MUTED, b); lv_obj_align(s, LV_ALIGN_CENTER, 0, 36);
  lv_obj_t* h = label(pl_ov, &ms_font_13, C_TEXT, pl_wake == 1 ? "Alt + L opens" : pl_wake == 2 ? "Hold Space to open" : "Press a key again to open"); lv_obj_align(h, LV_ALIGN_BOTTOM_MID, 0, -16);
  lv_obj_invalidate(lv_screen_active());
  D->turnOn();
}
static void questions_close();
void pocket_lock() {
  if (pl) return;
  kit_sheet_close(); quick_close(); questions_close();
  pl = PL_DARK; pl_at = millis(); screen_off = true; ss_on = false; person = false;
  lock_on_sleep();
  pl_screen(false);
}
static void wake();
static void pl_open() { pl = PL_OFF; if (pl_ov) { lv_obj_delete(pl_ov); pl_ov = nullptr; } screen_off = true; wake(); }
static void pl_key(uint8_t c) {
  uint32_t now = millis();
  if ((c >= 0xB4 && c <= 0xB9)) return;                                  // the ball
  pl_keys[0] = pl_keys[1]; pl_keys[1] = pl_keys[2]; pl_keys[2] = now;
  if (MSKeysTDeck::keysDown() > 2 || (pl_keys[0] && now - pl_keys[0] < 350)) { if (pl == PL_PEEK) { pl = PL_DARK; pl_screen(false); } return; }   // pressed by a pocket
  if (c == K_ALTL || c == 0x0C) { pl_open(); return; }
  if (c >= K_ALT0) return;
  if (pl == PL_DARK) { if (now - pl_at < 400) return; pl = PL_PEEK; pl_at = now; pl_screen(true); return; }
  if (now - pl_at < 250) return;
  if (pl_wake == 0) pl_open(); else pl_at = now;
}
void pl_loop(uint32_t now) {
  if (pl == PL_PEEK && pl_wake == 2 && MSKeysTDeck::spaceHeldMs() > 900) { pl_open(); return; }
  if (pl == PL_PEEK && (int32_t)(now - pl_at) > 5000) { pl = PL_DARK; pl_at = now; pl_screen(false); }
  static const uint16_t AUTO[5] = { 0, 1, 60, 300, 900 };
  if (!screen_off) pl_dark_at = now;
  else if (!pl && pl_auto && pl_auto < 5 && (int32_t)(now - pl_dark_at) > AUTO[pl_auto] * 1000) pocket_lock();
}
#endif
static void wake() {
#ifdef MS_TDECK_UI
  if (pl) return;
#endif
  last_activity = millis();
  if (screen_off) {
    screen_off = false;
    setCpuFrequencyMhz(240);
    if (ss_on) saver_hide(); else screen_on();
    lock_show();
    lv_obj_invalidate(lv_screen_active());
  }
}

static void questions_close();
static void sleep_screen(bool force_off = false) {
  questions_close();
  screen_off = true; person = false;
  lock_on_sleep();
  if (screensaver_on && !force_off && !calibrating) { saver_show(); return; }   // stays at full CPU speed while it draws
  D->turnOff();
  setCpuFrequencyMhz(80);   // MeshCore's normal V4 speed; the UI is idle
}
void ui_wake() { wake(); }
// a message or the button: the dimmed lock screen lights up and stays, to read it and to touch what is on it. With a PIN: the PIN.
void ui_light() {
#ifdef MS_TDECK_UI
  if (pl) { if (pl_light && pl == PL_DARK) { pl = PL_PEEK; pl_at = millis(); pl_screen(true); } return; }
#endif
  if (ss_on && !lock_active()) saver_light(false); else wake(); }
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

#ifdef MS_TOUCH_SHARES_LCD_RESET
static void base_to_ui(int bx, int by, int& ux, int& uy) {
  switch (rot) {
    case 1: ux = 239 - by; uy = bx; break;
    case 2: ux = 319 - bx; uy = 239 - by; break;
    case 3: ux = by; uy = 319 - bx; break;
    default: ux = bx; uy = by; break;
  }
}
#endif

// "tstream on": every controller frame that differs from the last one, with the time, how many identical frames came
// in between, and the interrupt count (to see whether the controller signals new data on PIN_TOUCH_INT)
// (the frames are printed by the sampling task, MSTouch::streamFrame)
void setTouchStream(bool on) { TOUCH.setStream(on); }
#ifdef MS_TOUCH_SHARES_LCD_RESET
// V4-R8: a press just beside a button counts for the nearest one (MSTapReach.h). The whole contact moves by the same few
// pixels, so a drag keeps its shape. The lock screen's items keep their own edges (a pocket must not start a drive), and
// the keyboard has its own nearest key (MSKeySnap).
static uint32_t reach_n_taps = 0;   // console "reach": presses that were moved to a button
static int reach_dx = 0, reach_dy = 0;   // how far this contact was moved, in the base frame
static uint8_t reach_mode = 1;      // console "reach 0": off, to compare on a radio
static lv_obj_t* reach_hit(int x, int y) {
  lv_point_t p = { x, y };
  lv_obj_t* layers[3] = { lv_layer_sys(), lv_layer_top(), lv_screen_active() };   // the order LVGL looks in
  for (lv_obj_t* l : layers) if (lv_obj_t* o = lv_indev_search_obj(l, &p)) return o;
  return nullptr;
}
static bool reach_button(lv_obj_t* o) {   // something to tap: it acts, does not scroll, and is no page or map
  return o && lv_obj_has_flag(o, LV_OBJ_FLAG_CLICKABLE) && !lv_obj_has_flag(o, LV_OBJ_FLAG_SCROLLABLE) && !lv_obj_has_state(o, LV_STATE_DISABLED) &&
         lv_obj_get_event_count(o) > 0 && lv_obj_get_width(o) * lv_obj_get_height(o) < DW * SH / 3;
}
static bool reach_inside(lv_obj_t* o, int x, int y) {   // on what is seen of it, not on the clear area around it
  lv_area_t a; lv_obj_get_coords(o, &a);
  return x >= a.x1 && x <= a.x2 && y >= a.y1 && y <= a.y2;
}
static void reach_press(int bx, int by, int& dx, int& dy) {
  dx = dy = 0;
  if (!reach_mode || cur_page == P_HOME) return;
  int ux, uy; base_to_ui(bx, by, ux, uy);
  lv_obj_t* o = reach_hit(ux, uy);
  bool btn = reach_button(o);
  if (btn && reach_inside(o, ux, uy)) return;
  if (o && !btn && lv_obj_get_class(o) != &lv_obj_class) return;   // the keyboard, a text field, a slider
  int x = ux, y = uy;
  int reach = btn || (o && !lv_obj_has_flag(o, LV_OBJ_FLAG_SCROLLABLE) && lv_obj_get_event_count(o) > 0) ? MSTapReach::ACTS : MSTapReach::EMPTY;
  int r = MSTapReach::tap_reach(x, y, DW, SH, reach, [](int px, int py) { lv_obj_t* t = reach_hit(px, py); return reach_button(t) && reach_inside(t, px, py); });
  if (r < 0) return;
  int nx, ny; ui_to_base(x, y, nx, ny);
  dx = nx - bx; dy = ny - by; reach_n_taps++;
}
void reach_console(const char* arg) {
  if (arg && (*arg == '0' || *arg == '1')) reach_mode = *arg - '0';
  Serial.printf("OK reach %d moved=%lu\n", reach_mode, (unsigned long)reach_n_taps);
}
#endif
static bool wake_swallow = false;   // the contact that woke a dark screen: ignored until it lifts

static void touch_cb(lv_indev_t* i, lv_indev_data_t* data) {
  (void)i;
#ifdef MS_TDECK_UI
  if (pl) { MSTouch::Ev e; bool more; while (TOUCH.next(e, more)) {} data->state = LV_INDEV_STATE_RELEASED; finger_down = false; return; }
#endif
  if (inj_x >= 0 && millis() < inj_until) {
    int ux = inj_x, uy = inj_y;
    if (inj_x2 >= 0) {   // drag: move linearly from start to end over the hold time
      float f = (float)(millis() - inj_start) / inj_len; if (f > 1) f = 1;
      ux = inj_x + (int)((inj_x2 - inj_x) * f); uy = inj_y + (int)((inj_y2 - inj_y) * f);
    }
    int bx, by; ui_to_base(ux, uy, bx, by);
    data->point.x = bx; data->point.y = by;
    if (screen_off && wake_button_only) { data->state = LV_INDEV_STATE_RELEASED; return; }
    data->state = LV_INDEV_STATE_PRESSED;
    wake(); last_person_ms = millis() | 1;
    return;
  }
  if (inj_x >= 0) { inj_x = -1; data->state = LV_INDEV_STATE_RELEASED; return; }
#ifdef MS_KEY_NAV
  { int kx, ky; bool kd;
    if (focus_pointer(kx, ky, kd)) {   // OK or the menu key: a finger on the outlined thing
      int bx, by; ui_to_base(kx, ky, bx, by);
      data->point.x = bx; data->point.y = by; data->state = kd ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
      return;
    } }
#endif

  // the sampling task queued every change since the last read (MSTouch::startTask); hand them to LVGL in order, all
  // in this one read, so a tap made while the loop was busy still arrives as a press and a release
  static MSTouch::Ev cur = { 0, 0, 0 };
  MSTouch::Ev e; bool more = false;
  if (TOUCH.next(e, more)) cur = e;
  data->continue_reading = more;
  int x = cur.x, y = cur.y;
  bool down = cur.down;
  if (touch_log) {
    static uint8_t prev[13]; static int prev_int = -1;
    const uint8_t* r = TOUCH.lastRaw();
    int irq = digitalRead(PIN_TOUCH_INT);
    if (memcmp(prev, r, 13) != 0 || irq != prev_int) {
      memcpy(prev, r, 13); prev_int = irq;
      Serial.printf("TOUCH %s x=%d y=%d int=%d stuck=%d raw=%02X %02X %02X %02X %02X %02X %02X %02X | %02X %02X %02X %02X\n",
                    down ? "down" : "up", x, y, irq, TOUCH.stuck(), r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7], r[9], r[10], r[11], r[12]);
    }
  }
  if (down && wake_button_only && !person && !screen_off) {   // Button only, lit by a message: touches still wait for the button
    if (!wake_swallow) { if (cur_page == P_HOME) home_wake_hint(); else toast("Locked", "Press the button first", -1); }
    wake_swallow = true; data->point.x = x; data->point.y = y; data->state = LV_INDEV_STATE_RELEASED; return;
  }
  if (down) {
#ifdef MS_KEY_NAV
    focus_touch();
#endif
    last_touch_ms = millis();
    bool was_off = screen_off;
    if (!finger_down && !was_off) first_touch = false;   // a new contact
    if (was_off && ss_on && !wake_button_only && !lock_active()) { saver_light(true); was_off = false; }
#ifdef MS_TOUCH_SHARES_LCD_RESET
    if (was_off && !ss_on && !wake_button_only && wake_fresh) {   // dark: it lights when the finger lifts
      if (!wake_held) wake_held = max(millis(), 1UL);
      if (millis() - wake_held < HELD_MS) { wake_swallow = true; finger_down = false; data->point.x = x; data->point.y = y; data->state = LV_INDEV_STATE_RELEASED; return; }
    }
#endif
    if (!was_off || !wake_button_only) { wake(); last_person_ms = millis() | 1; }   // Button only: a brush over a dark screen or the dim clock does nothing
    // a quick second touch on Send would land on what stands there now that the keyboard is gone: it is ignored
    if (!finger_down && sent_ms && millis() - sent_ms < 600 && abs(x - touch_x) < 60 && abs(y - touch_y) < 60) wake_swallow = true;
    // a tap on a dark screen only wakes it: the whole contact is ignored, not only its first read (before, a finger
    // held past one read pressed whatever was under it once the screen lit)
    if (was_off) wake_swallow = true;
    if (was_off && wake_button_only && ss_on) home_wake_hint();
    if (wake_swallow) { finger_down = false; data->point.x = x; data->point.y = y; data->state = LV_INDEV_STATE_RELEASED; return; }
    if (!finger_down) { touch_x = x; touch_y = y; }
#ifdef MS_TOUCH_SHARES_LCD_RESET
    if (!finger_down) reach_press(x, y, reach_dx, reach_dy);
    x = constrain(x + reach_dx, 0, 319); y = constrain(y + reach_dy, 0, 239);
#endif
    finger_down = true;
    data->point.x = x; data->point.y = y; data->state = LV_INDEV_STATE_PRESSED;
  } else {
#ifdef MS_TOUCH_SHARES_LCD_RESET
    if (!TOUCH.fingerDown()) {
      if (wake_held && screen_off) { wake(); last_person_ms = millis() | 1; }
      else if (fresh_due && !screen_off) touch_fresh();
      wake_held = 0;
    }
#endif
    wake_swallow = false;
#ifdef MS_TOUCH_SHARES_LCD_RESET
    if (finger_down) { x = constrain(x + reach_dx, 0, 319); y = constrain(y + reach_dy, 0, 239); }   // it lifts where it was
#endif
    finger_down = false;
    data->point.x = x; data->point.y = y;
    data->state = LV_INDEV_STATE_RELEASED;
  }
}

static uint32_t tick_cb() { return millis(); }

// ------------------------------------------------------------------ navigation
// v2 (Andy, 5 Dec 2026): five tabs as the phone app, Chats | Contacts | Map | Tools | Settings. Portrait: a 40 px bottom
// bar; landscape: a 48 px rail on the left (5 x 48 px). The radio boots to Chats. Home is no longer a tab: it is the
// idle clock face (screen saver) and the console "page home".
// Every other page is pushed on a back stack: a back arrow, the IO button and Esc return to the page you came from.
// Showing a page that is already on the stack goes back to it (so the old fixed-parent back callbacks still land
// right); showing a tab clears the stack. The page lit on the bar is the tab the stack started from.
static void compose_close();
void nav_cb(lv_event_t* e) { showPage((Page)(intptr_t)lv_event_get_user_data(e)); }
#ifdef MS_TDECK_UI
static Page NAV_PAGES[7] = { P_CHATS, P_NODES, P_MAP, P_DRIVE, P_ANALYZE, P_TOOLS, P_SETTINGS };   // in the order of Settings > Look
static const int NAV_N = 7;
bool map_page(Page p) { return p == P_MAP || p == P_DRIVE || p == P_ANALYZE; }
static uint32_t rail_at = 0; static int rail_for = 0; static bool rail_stay = false, sb_gone = false; static lv_obj_t *status_bar = nullptr, *rail_edge = nullptr, *status_lock = nullptr;
bool rail_shown() { return nav && !lv_obj_has_flag(nav, LV_OBJ_FLAG_HIDDEN); }
static void rail_hide() { if (!nav) return; lv_obj_add_flag(nav, LV_OBJ_FLAG_HIDDEN); if (rail_edge) { lv_obj_remove_flag(rail_edge, LV_OBJ_FLAG_HIDDEN); lv_obj_move_foreground(rail_edge); } }
void rail_show(bool stay) { if (!nav) return; rail_at = millis() | 1; rail_for = look_.map_rail_s * 1000; rail_stay = stay; lv_obj_remove_flag(nav, LV_OBJ_FLAG_HIDDEN); lv_obj_move_foreground(nav); if (rail_edge) lv_obj_add_flag(rail_edge, LV_OBJ_FLAG_HIDDEN); }
static void rail_loop(uint32_t now) { if (map_page(cur_page) && look_.map_rail_s && !rail_stay && rail_shown() && (int32_t)(now - rail_at) > rail_for) rail_hide(); }
bool status_hidden() { return sb_gone; }
void status_hide(bool on) {   // full screen: the page takes the status bar's 18 px too
  if (sb_gone == on || !status_bar) return;
  sb_gone = on;
  if (on) lv_obj_add_flag(status_bar, LV_OBJ_FLAG_HIDDEN); else lv_obj_remove_flag(status_bar, LV_OBJ_FLAG_HIDDEN);
  for (Page p : { P_MAP, P_DRIVE, P_ANALYZE }) if (pages[p]) { lv_obj_set_y(pages[p], on ? 0 : 18); lv_obj_set_height(pages[p], on ? SH : SH - 18); }
  if (map_page(cur_page)) { rail_hide(); refresh_page(cur_page, true); }
}
static void page_width(Page p) { SW = map_page(p) ? DW : DW - RAIL; }   // SW is the width of the page shown
#else
static const Page NAV_PAGES[5] = { P_CHATS, P_NODES, P_MAP, P_TOOLS, P_SETTINGS };
static const int NAV_N = 5;
#endif
static Page origin_tab = P_CHATS;
static Page hist[16]; static int hist_n = 0;
static bool is_tab(Page p) { for (int i = 0; i < NAV_N; i++) if (NAV_PAGES[i] == p) return true; return false; }
void refresh_page(Page p, bool lists);
static void show_page(Page p, bool push);
const char* page_name(Page p);
static void tab_cb(lv_event_t* e) {
  Page p = (Page)(intptr_t)lv_event_get_user_data(e);
  if (p == P_SETTINGS && cur_page == P_SETTINGS) settings_root();   // the lit tab again: back to its top
  hist_n = 0; show_page(p, false);
}

void nav_back() {
  if (quick_is_open()) { quick_close(); return; }
  if (k_overlay && !lv_obj_has_flag(k_overlay, LV_OBJ_FLAG_HIDDEN)) { compose_close(); return; }
  if (setup_open()) { setup_back(); return; }
  if (cur_page == P_SETTINGS && settings_in_category()) { settings_root(); return; }
  if (cur_page == P_MAP && paths_on()) { paths_close(); return; }
  if (hist_n > 0) { Page p = hist[--hist_n]; show_page(p, false); return; }
  if (!is_tab(cur_page)) show_page(origin_tab, false);
}

// a page opened from the lock screen: the lit tab is the one it belongs to, and Back goes there
void nav_root(Page tab) { hist_n = 0; origin_tab = tab; }

void showPage(Page p) {
  if (p == P_MORE) { nav_back(); return; }   // More is gone (v2): old "back to More" callbacks go back instead
  for (int i = hist_n - 1; i >= 0; i--) if (hist[i] == p) { hist_n = i; show_page(p, false); return; }   // back to it
  if (is_tab(p)) { hist_n = 0; show_page(p, false); return; }
  show_page(p, true);
}

static void toast_drop_shown();
static void show_page(Page p, bool push) {
  if (p >= 0 && p < P_COUNT) { static char bc[24]; snprintf(bc, sizeof(bc), "page %s", page_name(p)); MSBoard::breadcrumb(bc); }
  if (p < 0 || p >= P_COUNT || !pages[p]) return;
  if (push && p != cur_page && pages[cur_page] && cur_page != P_HOME) {
    if (hist_n == (int)(sizeof(hist) / sizeof(hist[0]))) { memmove(hist, hist + 1, sizeof(hist) - sizeof(hist[0])); hist_n--; }
    hist[hist_n++] = cur_page;
  }
  if (is_tab(p)) origin_tab = p;
#ifdef MS_TDECK_UI
  page_width(p); kit_sheet_close();
  if (!map_page(p) && sb_gone) status_hide(false);
#endif
  for (int i = 0; i < P_COUNT; i++) if (pages[i]) lv_obj_add_flag(pages[i], LV_OBJ_FLAG_HIDDEN);
  lv_obj_remove_flag(pages[p], LV_OBJ_FLAG_HIDDEN);
  bool full = (p == P_THREAD || p == P_INFO || p == P_WIFI || p == P_SONAR || p == P_NEWCHAT || p == P_CONTACT || p == P_RFMON || p == P_RADIO || p == P_DISCOVER || p == P_GPS || p == P_SENSORS || p == P_NOTIFY || p == P_UPDATE || p == P_LINK || p == P_RFTOOLS || p == P_CMD);
  #ifdef MS_TDECK_UI
  if (!map_page(p) || p != cur_page) { rail_show(); if (map_page(p)) rail_for = LV_MIN(rail_for, 1200); }   // on a map: seen to slide away, then the map is whole
#endif
#ifdef MS_TDECK_UI
  if (p == P_HOME) { lv_obj_add_flag(nav, LV_OBJ_FLAG_HIDDEN); if (rail_edge) lv_obj_add_flag(rail_edge, LV_OBJ_FLAG_HIDDEN); } else   // the clock has the whole screen
#endif
  if (full && !RAIL) lv_obj_add_flag(nav, LV_OBJ_FLAG_HIDDEN); else lv_obj_remove_flag(nav, LV_OBJ_FLAG_HIDDEN);
  // each tab has its own colour (Chats blue, Contacts purple, Map green, Tools amber, Settings teal), shown on the
  // open tab as a tinted pill with coloured icon and name; the others stay grey (v2 look, 2026-12-06)
  for (int i = 0; i < NAV_N; i++) {
    bool on = NAV_PAGES[i] == origin_tab;
#ifdef MS_TDECK_UI
    uint32_t col = C_ACCENT;
#else
    uint32_t col = tab_color(i);
#endif
    lv_obj_set_style_text_color(lv_obj_get_child(nav_btn[i], 0), C(on ? col : C_MUTED), 0);
    if (lv_obj_get_child_count(nav_btn[i]) > 1) lv_obj_set_style_text_color(lv_obj_get_child(nav_btn[i], 1), C(on ? col : C_MUTED), 0);
    lv_obj_set_style_bg_color(nav_btn[i], C(col), 0);
    lv_obj_set_style_bg_opa(nav_btn[i], on ? LV_OPA_20 : LV_OPA_TRANSP, 0);
  }
  cur_page = p;
  if (p == P_HOME) toast_drop_shown();
  release_pages();
  refresh_page(p, true);
  // the first pass over fresh Settings rows left a long value on top of its name until the next refresh: do that one now
  if (p == P_SETTINGS) lv_async_call([](void*) { if (cur_page == P_SETTINGS) refresh_settings(); }, nullptr);
}

bool ui_mem_low() { return heap_caps_get_free_size(MALLOC_CAP_SPIRAM) < 90 * 1024; }

// Leaving a page often happens in a tap on one of its own rows: free the rows once that event is over.
void release_pages() {
  static bool queued = false;
  if (queued) return;
  queued = lv_async_call([](void*) { queued = false; chats_release(); nodes_release(); discover_release(); map_release(); drive_release(); cmdline_release();
#ifdef MS_TDECK_UI
    analyze_release();
#endif
    }, nullptr) == LV_RESULT_OK;
}

static const char* PAGE_NAMES[P_COUNT] = { "home", "chats", "thread", "nodes", "map", "more", "info", "wifi", "sonar", "newchat", "contact", "tools", "rfmon", "radio", "discover", "settings", "gps", "sensors", "notify", "update", "link", "rftools", "cmd",
#ifdef MS_TDECK_UI
  "drive", "analyze", "packs", "tool2", "look", "keys", "people",
#endif
};
const char* page_name(Page p) { return (p >= 0 && p < P_COUNT) ? PAGE_NAMES[p] : "?"; }

bool pageByName(const char* n) {
  wake();   // the console page command also wakes a dark or dimmed screen
  if (strcmp(n, "quick") == 0) { quick_open(); return true; }
  quick_close();
  if (strcmp(n, "contacts") == 0 || strcmp(n, "people") == 0) { nodes_segment(0); hist_n = 0; show_page(P_NODES, false); return true; }
  if (strcmp(n, "nodes") == 0) { nodes_segment(1); hist_n = 0; show_page(P_NODES, false); return true; }
#ifndef MS_TDECK_UI
  if (strcmp(n, "drive") == 0) n = "map";
#endif
  if (strcmp(n, "more") == 0) n = "tools";
  if (strcmp(n, "back") == 0) { nav_back(); return true; }
  for (int i = 0; i < P_COUNT; i++) if (strcmp(n, PAGE_NAMES[i]) == 0) { showPage((Page)i); return true; }
  return false;
}

static bool building = false;   // inside build_ui
lv_obj_t* make_page(bool full) {
  lv_obj_t* p = box(scr, SW, full ? FH() : CH(), C_BG);
#ifdef MS_TDECK_UI
  lv_obj_set_pos(p, SW == DW || look_.rail_right ? 0 : RAIL, 18);   // the map pages are built 320 px wide
#else
  lv_obj_set_pos(p, RAIL, 18);
#endif
  lv_obj_add_flag(p, LV_OBJ_FLAG_HIDDEN);
  return p;
}

lv_obj_t* header(lv_obj_t* page, const char* title, lv_event_cb_t back_cb, void* back_ud, lv_obj_t** title_out, lv_obj_t** sub_out) {
  lv_obj_t* h = box(page, SW, 34, C_SURF);
  lv_obj_set_style_border_side(h, LV_BORDER_SIDE_BOTTOM, 0);
  lv_obj_set_style_border_color(h, C(C_OUTLINE_V), 0);
  lv_obj_set_style_border_width(h, 1, 0);
#ifdef MS_TDECK_UI
  lv_obj_t* b = kit_icon_btn(h, LV_SYMBOL_LEFT, K_PLAIN, back_cb, back_ud); lv_obj_align(b, LV_ALIGN_LEFT_MID, 2, 0);
#else
  lv_obj_t* b = button(h, KEYSZ(44, 32), KEYSZ(34, 28), C_SURF, C_TEXT, LV_SYMBOL_LEFT, back_cb, back_ud);
  lv_obj_align(b, LV_ALIGN_LEFT_MID, 0, 0);
#endif
  if (building) reach_later(page, b);
  // title and subtitle from the top edge (17 + 15 px at the v2 fonts fill the 33 px above the border; centred, the
  // subtitle's lower edge was cut by the bar, uiaudit 2026-12-06). A header with no subtitle centres the title.
#ifdef MS_TDECK_UI
  const int tx = 36;
#else
  const int tx = KEYSZ(46, 38);
#endif
  lv_obj_t* col = box(h, SW - tx - 6, 33, NONE);
  lv_obj_align(col, LV_ALIGN_TOP_LEFT, tx, 0);
  flex(col, LV_FLEX_FLOW_COLUMN, 0, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START);
  lv_obj_t* t = label(col, &ms_font_15b, C_TEXT, title);
  lv_obj_t* s = label(col, &ms_font_11, C_MUTED, "");
  // one line each, cut with dots: a wrapped subtitle (portrait, Large text) pushed the title out of the bar
  lv_obj_set_size(t, lv_pct(100), lv_font_get_line_height(&ms_font_15b)); lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
  lv_obj_set_size(s, lv_pct(100), lv_font_get_line_height(&ms_font_11)); lv_label_set_long_mode(s, LV_LABEL_LONG_DOT);
  // Large text: the bigger title and subtitle need more than the 33 px bar; the title steps down one size so both fit
  if (lv_font_get_line_height(&ms_font_15b) + lv_font_get_line_height(&ms_font_11) > 33) {
    lv_obj_set_style_text_font(t, &ms_font_13, 0); lv_obj_set_height(t, lv_font_get_line_height(&ms_font_13));
  }
  if ((int)lv_text_get_width(title, strlen(title), &ms_font_15b, 0) > SW - 52) lv_obj_set_style_text_font(t, &ms_font_13, 0);   // a long title in portrait
#ifdef MS_TDECK_UI
  if (sub_out) { lv_obj_set_style_text_font(t, &ms_font_13, 0); lv_obj_set_height(t, lv_font_get_line_height(&ms_font_13)); }   // two lines need air above them
#endif
  if (title_out) *title_out = t;
  if (sub_out) *sub_out = s; else lv_obj_add_flag(s, LV_OBJ_FLAG_HIDDEN);   // hidden: the title sits in the middle of the bar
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
  const int rh = KEYSZ(44, lv_font_get_line_height(&ms_font_13) + lv_font_get_line_height(&ms_font_11) + 7);
  lv_obj_t* r = box(list, SW, rh, NONE);
  pressable(r);
  lv_obj_set_style_border_side(r, LV_BORDER_SIDE_BOTTOM, 0);
  lv_obj_set_style_border_color(r, C(C_SURF_HI), 0);
  lv_obj_set_style_border_width(r, 1, 0);
  lv_obj_t* tg = box(r, KEYSZ(32, 28), KEYSZ(32, 28), tag_bg, 7);
  lv_obj_align(tg, LV_ALIGN_LEFT_MID, 6, 0);
  lv_obj_t* tl = label(tg, &ms_font_11, tag_fg, tag); lv_obj_center(tl);
  // the value on the right takes the room it needs beside the title; the line under them has the whole width
  int rw = right ? lv_text_get_width(right, strlen(right), &ms_font_11, 0) + 14 : 8;
  int tw = SW - 46 - rw;
  lv_obj_t* t = label(r, &ms_font_13, C_TEXT, title);
  lv_obj_set_size(t, tw, lv_font_get_line_height(&ms_font_13)); lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);   // one line: dots, never wrap
  lv_obj_align(t, LV_ALIGN_TOP_LEFT, 46, KEYSZ(4, 3));
  lv_obj_t* s = label(r, &ms_font_11, C_MUTED, sub);
  // a line too long for the row wraps and the row grows with it: nothing is cut
  int lh11 = lv_font_get_line_height(&ms_font_11);
  lv_point_t sz; lv_text_get_size(&sz, sub ? sub : "", &ms_font_11, 0, 0, SW - 46 - 8, LV_TEXT_FLAG_NONE);
  if (sz.y > lh11) { lv_obj_set_height(r, rh + sz.y - lh11); lv_label_set_long_mode(s, LV_LABEL_LONG_WRAP); }
  else lv_label_set_long_mode(s, LV_LABEL_LONG_DOT);
  lv_obj_set_size(s, SW - 46 - 8, sz.y > lh11 ? sz.y : lh11);
  lv_obj_align(s, LV_ALIGN_BOTTOM_LEFT, 46, KEYSZ(-4, -3));
  if (right) { lv_obj_t* rl = label(r, &ms_font_11, C_MUTED, right); lv_obj_align(rl, LV_ALIGN_TOP_RIGHT, -8, KEYSZ(6, 4)); }
  return r;
}

// the two characters on a contact's tile: its first letters or digits, so a name that starts with an emoji still shows some
void name_tag(char out[4], const char* name) {
  int n = 0;
  for (const char* p = name; *p && n < 2; p++) {
    if (isalnum((unsigned char)*p) && (unsigned char)*p < 0x80) out[n++] = *p;
    else if (n) break;
  }
  if (!n) out[n++] = '?';
  out[n] = 0;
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

#ifdef MS_KEY_NAV
lv_obj_t* toast_object() { return toast_obj; }
void toast_away(int x, int y) {   // OK presses what the outline is on, not a banner that lies over it
  if (!toast_obj || lv_obj_has_flag(toast_obj, LV_OBJ_FLAG_HIDDEN)) return;
  lv_area_t a; lv_obj_get_coords(toast_obj, &a);
  if (x >= a.x1 && x <= a.x2 && y >= a.y1 && y <= a.y2) { lv_obj_add_flag(toast_obj, LV_OBJ_FLAG_HIDDEN); toast_until = 0; }
}
#endif
// the lock screen opens while a banner is up for a chat it shows itself: the banner would only cover the clock
static void toast_drop_shown() {
  if (!toast_obj || !toast_until || toast_kind < 0 || !home_shows(toast_kind, toast_key)) return;
  lv_obj_add_flag(toast_obj, LV_OBJ_FLAG_HIDDEN); toast_until = 0;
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
    lv_label_set_long_mode(b, LV_LABEL_LONG_WRAP);   // the whole message (Andy, 2026-11-29), the box grows to fit
    lv_obj_set_style_pad_bottom(toast_obj, 8, 0);
  }
  lv_obj_set_width(toast_obj, SW - 16);
  lv_obj_align(toast_obj, LV_ALIGN_TOP_MID, 0, 20);
  lv_obj_t* t = lv_obj_get_child(toast_obj, 0); lv_obj_t* b = lv_obj_get_child(toast_obj, 1);
  lv_obj_set_width(t, SW - 36); lv_label_set_long_mode(t, LV_LABEL_LONG_DOT); lv_obj_set_width(b, SW - 36);
  lv_label_set_text(t, title);
  lv_label_set_text(b, text);
  lv_obj_set_height(toast_obj, LV_SIZE_CONTENT);
  toast_kind = kind;
  if (key) memcpy(toast_key, key, 6);
  strncpy(toast_name, name ? name : "", sizeof(toast_name) - 1);
  lv_obj_remove_flag(toast_obj, LV_OBJ_FLAG_HIDDEN);
  lv_obj_move_foreground(toast_obj);
  size_t tl = text ? strlen(text) : 0;
  toast_until = millis() + 5000 + (uint32_t)(tl > 150 ? 150 : tl) * 50;   // longer messages stay up longer (up to 12.5 s)
}

void onIncoming(const MSMessage* m) {
#ifdef MS_TDECK_UI
  if (msg_blocked(m)) return;
#endif
  int ck0 = (m->kind == MK_CH_IN) ? 1 : 0;
  if (chat_muted(ck0, m->key)) return;                       // muted: counted as unread, no banner, no sound, screen stays as it is
  bool mention = ck0 == 1 && notify_is_mention(m->text);
  notify_event(ck0 == 1 ? (mention ? NE_MENTION : NE_CHANNEL) : NE_DM);
  if (ck0 == 1 && !channel_banners && !mention) return;
  if (screen_off && notify_quiet_now()) return;               // quiet hours: a dark screen stays dark
  ui_light();
  if (lock_active()) { toast("New message", "Unlock to read it", -1); return; }
  if (cur_page == P_HOME) {
    if (home_shows(ck0, m->key)) { refresh_home(); return; }      // a banner would only cover the clock and say it again
    if (!lock_text) { toast("New message", "", -1); return; }
  }
  // no banner for the conversation that is open on screen
  extern bool thread_is_open(int kind, const uint8_t* key);
  int ck = (m->kind == MK_CH_IN) ? 1 : 0;
  if (thread_is_open(ck, m->key)) return;
  char title[64];
#ifdef MS_TDECK_UI
  if (ck == 1) snprintf(title, sizeof(title), "%s · %s", m->peer, m->sender[0] ? sender_shown(m->sender) : "?");
  else if (const char* nk = person_name(m->key, nullptr)) snprintf(title, sizeof(title), "%s", nk);
#else
  if (ck == 1) snprintf(title, sizeof(title), "%s · %s", m->peer, m->sender[0] ? m->sender : "?");
#endif
  else snprintf(title, sizeof(title), "%s", m->peer);
  char rb[48];
  toast(title, MSReact::shown(m->text, rb, sizeof(rb)), ck, m->key, m->peer);
}

// ------------------------------------------------------------------ status bar and nav
// a tab label in its 48 px item: tighter letters when the name is wide ("Contacts", "Settings" at the larger fonts)
static void nav_label_fit(lv_obj_t* l, int w) {
  const char* t = lv_label_get_text(l);
#ifdef MS_NO_TOUCH   // "Contacts" whole, no letters pushed together: the narrower face, at its own spacing
  lv_obj_set_style_text_font(l, &ms_plex_sans_11, 0);
  lv_obj_set_style_text_letter_space(l, 0, 0);
  lv_obj_set_width(l, w);
  lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
  lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
  return;
#endif
  for (int ls = 0; ls >= -2; ls--) {
    lv_obj_set_style_text_letter_space(l, ls, 0);
    if (lv_text_get_width(t, strlen(t), font11_normal(), ls) <= w - 2) break;
  }
  // still wider than the item ("Contacts" is 50 px at -2): let it spill a pixel or two over the item's edges rather
  // than cut a letter (uiaudit, 2026-12-06)
  int tw = lv_text_get_width(t, strlen(t), font11_normal(), lv_obj_get_style_text_letter_space(l, 0));
  lv_obj_set_width(l, tw + 1 > w ? tw + 1 : w);
  lv_obj_add_flag(lv_obj_get_parent(l), LV_OBJ_FLAG_OVERFLOW_VISIBLE);
  lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
  lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
}
#ifdef MS_TDECK_UI
static void build_rail();
#endif
static void build_chrome() {
#ifdef MS_TDECK_UI
  lv_obj_t* sb = status_bar = box(scr, DW, 18, C_SURF); sb_gone = false;   // over the tabs too
  const int SW = DW;
#else
  lv_obj_t* sb = box(scr, SW, 18, C_SURF);   // its own band with a line under it (it ran into the page before)
  lv_obj_set_pos(sb, RAIL, 0);
#endif
  lv_obj_set_style_border_side(sb, LV_BORDER_SIDE_BOTTOM, 0);
  lv_obj_set_style_border_color(sb, C(C_OUTLINE_V), 0);
  lv_obj_set_style_border_width(sb, 1, 0);
  status_time = label(sb, &ms_font_11, C_TEXT, "--:--");
  lv_obj_align(status_time, LV_ALIGN_LEFT_MID, 6, 0);
  lv_obj_add_flag(status_time, LV_OBJ_FLAG_CLICKABLE); lv_obj_set_ext_click_area(status_time, 6);   // the clock opens Home
  lv_obj_add_event_cb(status_time, [](lv_event_t*) { showPage(P_HOME); }, LV_EVENT_CLICKED, nullptr);
  // what changed while you were not looking: unread messages, newly heard repeaters, a drive in progress
  lv_obj_t* mid = box(sb, SW - 150, 18, NONE);
  lv_obj_set_pos(mid, 44, 0);
  flex(mid, LV_FLEX_FLOW_ROW, 8, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER);
  status_unread = label(mid, &ms_font_11, C_ACCENT, "");
  status_newrpt = label(mid, &ms_font_11, C_BEACON, "");
  status_drive = label(mid, &ms_font_11, C_DANGER, "");
  status_icons = label(sb, &ms_font_11, C_MUTED, "");
  lv_obj_align(status_icons, LV_ALIGN_RIGHT_MID, -6, 0);
  status_ble = label(sb, &ms_font_11, C_MUTED, "");
  status_net = label(sb, &ms_font_11, C_MUTED, "");   // GPS fix and Wi-Fi link (2.1.0)

  // tap the status strip: the Quick panel (adverts, brightness, screen off, Wi-Fi, Bluetooth, rotation lock)
  lv_obj_add_flag(sb, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(sb, [](lv_event_t*) { quick_open(); }, LV_EVENT_CLICKED, nullptr);

#ifdef MS_TDECK_UI
  status_lock = label(sb, &ms_icons_14, C_MUTED, MSI_LOCK);   // pocket lock
  lv_obj_align(status_lock, LV_ALIGN_RIGHT_MID, -3, 0);
  lv_obj_add_flag(status_lock, LV_OBJ_FLAG_CLICKABLE); lv_obj_set_ext_click_area(status_lock, 8);
  lv_obj_add_event_cb(status_lock, [](lv_event_t*) { pocket_lock(); }, LV_EVENT_CLICKED, nullptr);
  build_rail();
}
static void build_rail() {
  static const Page TAB[7] = { P_CHATS, P_NODES, P_MAP, P_DRIVE, P_ANALYZE, P_TOOLS, P_SETTINGS };
  static const char* const TI[7] = { MSI_CHATS, MSI_NODES, MSI_MAP, MSI_CAR, MSI_CHART, MSI_TOOLS, MSI_SETTINGS };
  static const char* const TN[7] = { "Chats", "Contacts", "Map", "Drive", "Analyze", "Tools", "Settings" };
  const int H = SH - 18, x = look_.rail_right ? DW - RAIL : 0;
  rail_edge = box(scr, 12, 90, NONE); lv_obj_set_pos(rail_edge, look_.rail_right ? DW - 12 : 0, SH / 2 - 45);   // the tabs are away: a small handle at the edge brings them back
  lv_obj_t* hd = box(rail_edge, 4, 36, C_ACCENT, 2); lv_obj_align(hd, look_.rail_right ? LV_ALIGN_RIGHT_MID : LV_ALIGN_LEFT_MID, 0, 0); lv_obj_set_style_bg_opa(hd, LV_OPA_70, 0);
  lv_obj_add_flag(rail_edge, (lv_obj_flag_t)(LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_HIDDEN | KEY_SKIP)); lv_obj_set_ext_click_area(rail_edge, 8);
  lv_obj_add_event_cb(rail_edge, [](lv_event_t*) { rail_show(); }, LV_EVENT_PRESSED, nullptr);
  nav = box(scr, RAIL, H, C_SURF); lv_obj_set_pos(nav, x, 18);
  lv_obj_set_style_border_side(nav, look_.rail_right ? LV_BORDER_SIDE_LEFT : LV_BORDER_SIDE_RIGHT, 0); lv_obj_set_style_border_color(nav, C(C_OUTLINE_V), 0); lv_obj_set_style_border_width(nav, 1, 0);
  nav_badge = nullptr; int chats_y = 0;
  for (int i = 0; i < 7; i++) {
    int t = look_.order[i], y = H * i / 7, h = H * (i + 1) / 7 - y;
    NAV_PAGES[i] = TAB[t]; if (!t) chats_y = y;
    lv_obj_t* b = box(nav, RAIL - 1, h, C_ACCENT, 6); lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, 0); lv_obj_set_pos(b, 0, y);
    pressable(b); lv_obj_set_ext_click_area(b, 0);
    lv_obj_add_event_cb(b, tab_cb, LV_EVENT_CLICKED, (void*)(intptr_t)TAB[t]);
    lv_obj_t* ic = label(b, look_.rail_names ? &ms_icons_14 : &ms_icons_22, C_MUTED, TI[t]);
    if (look_.rail_names) {
      lv_obj_align(ic, LV_ALIGN_TOP_MID, 0, 2);
      lv_obj_t* l = label(b, font11_normal(), C_MUTED, TN[t]); nav_label_fit(l, RAIL - 1); lv_obj_align(l, LV_ALIGN_BOTTOM_MID, 0, 0);
    } else lv_obj_center(ic);
    nav_btn[i] = b;
  }
  nav_badge = box(nav, 18, 13, C_ACCENT, 6); lv_obj_set_pos(nav_badge, RAIL - 20, chats_y + 1);
  lv_obj_t* bl = label(nav_badge, &ms_font_11, C_ON_ACCENT, "0"); lv_obj_center(bl);
  lv_obj_add_flag(nav_badge, LV_OBJ_FLAG_HIDDEN);
}
#else
  static const char* const ICONS[5] = { MSI_CHATS, MSI_NODES, MSI_MAP, MSI_TOOLS, MSI_SETTINGS };
  static const char* const NAMES[5] = { "Chats", "Contacts", "Map", "Tools", "Settings" };
  if (RAIL) {   // 5 x 48 px down the left side
    nav = box(scr, RAIL, SH, C_SURF);
    lv_obj_set_pos(nav, 0, 0);
    lv_obj_set_style_border_side(nav, LV_BORDER_SIDE_RIGHT, 0);
    lv_obj_set_style_border_color(nav, C(C_OUTLINE_V), 0);
    lv_obj_set_style_border_width(nav, 1, 0);
    int bh = SH / NAV_N;
    for (int i = 0; i < NAV_N; i++) {
      lv_obj_t* b = box(nav, RAIL - 1, bh, C_ACCENT, 8);
      lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, 0);
      lv_obj_set_pos(b, 0, i * bh);
      pressable(b);
      lv_obj_add_event_cb(b, tab_cb, LV_EVENT_CLICKED, (void*)(intptr_t)NAV_PAGES[i]);
      lv_obj_t* ic = label(b, &ms_icons_22, C_MUTED, ICONS[i]);
      lv_obj_align(ic, LV_ALIGN_TOP_MID, 0, 4);
      lv_obj_t* l = label(b, font11_normal(), C_MUTED, NAMES[i]);   // Large text: five bigger names ran into each other
      nav_label_fit(l, RAIL - 1);
      lv_obj_align(l, LV_ALIGN_BOTTOM_MID, 0, -3);
      nav_btn[i] = b;
    }
    nav_badge = box(nav, 20, 14, C_ACCENT, 7);
    lv_obj_set_pos(nav_badge, RAIL - 22, 2);   // on the Chats item
  } else {      // 5 x 48 px along the bottom
    nav = box(scr, SW, NAV_H, C_SURF);
    lv_obj_set_pos(nav, 0, SH - NAV_H);
    lv_obj_set_style_border_side(nav, LV_BORDER_SIDE_TOP, 0);
    lv_obj_set_style_border_color(nav, C(C_OUTLINE_V), 0);
    lv_obj_set_style_border_width(nav, 1, 0);
    // each item as wide as its name needs, never under 40 px to tap; what is left is shared out ("Contacts" and "Settings" are
    // the long ones: five equal items squeezed their letters together)
    int iw[NAV_N], left = SW;
    for (int i = 0; i < NAV_N; i++) { iw[i] = LV_MAX(40, (int)lv_text_get_width(NAMES[i], strlen(NAMES[i]), font11_normal(), 0) + 4); left -= iw[i]; }
    if (left < 0) for (int i = 0; i < NAV_N; i++) iw[i] = SW / NAV_N;
    else for (int i = 0; i < NAV_N; i++) iw[i] += left / NAV_N;
    for (int i = 0, x = 0; i < NAV_N; i++) {
      int bw = iw[i];
      lv_obj_t* b = box(nav, bw, NAV_H, NONE);
      lv_obj_set_pos(b, x, 0);
      x += bw;
      pressable(b);
      lv_obj_add_event_cb(b, tab_cb, LV_EVENT_CLICKED, (void*)(intptr_t)NAV_PAGES[i]);
      lv_obj_t* ic = label(b, &ms_icons_22, C_MUTED, ICONS[i]);
      lv_obj_align(ic, LV_ALIGN_TOP_MID, 0, 2);
      lv_obj_t* l = label(b, font11_normal(), C_MUTED, NAMES[i]);   // Large text: five bigger names ran into each other
      nav_label_fit(l, bw);
      lv_obj_align(l, LV_ALIGN_BOTTOM_MID, 0, -1);
      nav_btn[i] = b;
    }
    nav_badge = box(nav, 20, 14, C_ACCENT, 7);
    lv_obj_set_pos(nav_badge, iw[0] / 2 + 6, 1);   // on the Chats item
  }
  lv_obj_t* bl = label(nav_badge, &ms_font_11, C_ON_ACCENT, "0");
  lv_obj_center(bl);
  lv_obj_add_flag(nav_badge, LV_OBJ_FLAG_HIDDEN);
}

#endif
// weak defaults: the Discover code supplies the real "new repeaters" count
__attribute__((weak)) int discover_new_count() { return 0; }

static void status_set(lv_obj_t* l, const char* t) {
  lv_label_set_text(l, t);
  if (*t) lv_obj_remove_flag(l, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(l, LV_OBJ_FLAG_HIDDEN);
}

static void update_status() {
  char buf[64];
  fmt_clock_ampm(buf, sizeof(buf), rtc_clock.getCurrentTime());
  lv_label_set_text(status_time, buf);
  // the unread / new / drive marks start after the clock: "12:45 PM" is wider than "12:45" (2.1.0, 12-hour default)
  const int marks_x = 6 + (int)lv_text_get_width(buf, strlen(buf), &ms_font_11, 0) + 10;
  int un = T->unread();
  if (un > 0) snprintf(buf, sizeof(buf), LV_SYMBOL_ENVELOPE " %d", un > 99 ? 99 : un); else buf[0] = 0;
  status_set(status_unread, buf);
  int nr = discover_new_count();
  if (nr > 0) snprintf(buf, sizeof(buf), LV_SYMBOL_WIFI " +%d new", nr); else buf[0] = 0;
  status_set(status_newrpt, buf);
  int p = batt_pct();
  const char* batt = p > 80 ? LV_SYMBOL_BATTERY_FULL : p > 55 ? LV_SYMBOL_BATTERY_3 : p > 30 ? LV_SYMBOL_BATTERY_2 : p > 10 ? LV_SYMBOL_BATTERY_1 : LV_SYMBOL_BATTERY_EMPTY;
  snprintf(buf, sizeof(buf), "%s %d%%", batt, p);
#ifdef MS_USB_ABOVE_MV
  if (on_usb()) strcpy(buf, LV_SYMBOL_USB " USB");
#endif
  lv_label_set_text(status_icons, buf);
  lv_obj_set_style_text_color(status_icons, C(p <= 15 ? C_DANGER : C_MUTED), 0);
#ifdef MS_TDECK_UI
  if (look_.sb_hide & 1) lv_label_set_text(status_icons, on_usb() ? LV_SYMBOL_USB : batt);
  lv_obj_align(status_icons, LV_ALIGN_RIGHT_MID, -24, 0);
#else
  lv_obj_align(status_icons, LV_ALIGN_RIGHT_MID, -6, 0);
#endif
  lv_label_set_text(status_ble, T->bleOn() ? LV_SYMBOL_BLUETOOTH : "");
  lv_obj_set_style_text_color(status_ble, C(T->appConnected() ? C_ACCENT : C_MUTED), 0);
  lv_obj_align_to(status_ble, status_icons, LV_ALIGN_OUT_LEFT_MID, -6, 0);
  {   // GPS (green with a fix) and Wi-Fi (shown while connected)
    LocationProvider* lp = T->sensors() ? T->sensors()->getLocationProvider() : nullptr;
    bool fix = lp && lp->isValid(); bool wifi = MSWifi::connected();
    char nb[24]; snprintf(nb, sizeof(nb), "%s%s%s", fix ? LV_SYMBOL_GPS : "", fix && wifi ? " " : "", wifi ? LV_SYMBOL_WIFI : "");
    lv_label_set_text(status_net, nb);
    lv_obj_set_style_text_color(status_net, C(fix ? C_GOOD : C_MUTED), 0);
    lv_obj_align_to(status_net, status_ble, LV_ALIGN_OUT_LEFT_MID, -6, 0);
  }
  {   // the marks get the room between the clock and the icons; a drive shows as much as fits there: "DRIVE 12/40", "12/40", the mark
    lv_obj_update_layout(status_net);
    lv_obj_t* mid = lv_obj_get_parent(status_unread);
    const int room = LV_MAX(20, (int)lv_obj_get_x(status_net) - 8 - marks_x);
    if (lv_obj_get_x(mid) != marks_x || lv_obj_get_width(mid) != room) { lv_obj_set_x(mid, marks_x); lv_obj_set_width(mid, room); }
    buf[0] = 0;
    if (MSDrive::state() == MSDrive::RUNNING) {
      auto width = [](const char* t) { return (int)lv_text_get_width(t, strlen(t), &ms_font_11, 0); };
      int left = room;
      for (lv_obj_t* l : { status_unread, status_newrpt }) { const char* t = lv_label_get_text(l); if (*t) left -= width(t) + 8; }
      // the engine's running totals (before: every point of the drive was copied out of PSRAM once a second)
      uint32_t pings = 0, heard = 0; MSDrive::totals(pings, heard);
      snprintf(buf, sizeof(buf), LV_SYMBOL_GPS " DRIVE %lu/%lu", (unsigned long)heard, (unsigned long)pings);
      if (width(buf) > left) snprintf(buf, sizeof(buf), LV_SYMBOL_GPS " %lu/%lu", (unsigned long)heard, (unsigned long)pings);
      if (width(buf) > left) strcpy(buf, LV_SYMBOL_GPS);
    }
    status_set(status_drive, buf);
  }

  int u = T->unread();
  if (u > 0 && cur_page != P_CHATS && cur_page != P_THREAD) {
    lv_label_set_text_fmt(lv_obj_get_child(nav_badge, 0), "%d", u > 99 ? 99 : u);
    lv_obj_remove_flag(nav_badge, LV_OBJ_FLAG_HIDDEN);
  } else {
    lv_obj_add_flag(nav_badge, LV_OBJ_FLAG_HIDDEN);
  }
}

// ------------------------------------------------------------------ home: MSUIHome.cpp

// ------------------------------------------------------------------ compose (keyboard sized for a 2.4" screen)
// Landscape: full-width QWERTY, 10 columns, no arrow/enter keys, popover preview of the key under the finger.
// Portrait: keys would be under 4 mm wide, so portrait shows big quick replies and asks to turn the radio sideways;
// turning it rebuilds this overlay with the keyboard and keeps the draft.
#define KW(n) ((lv_buttonmatrix_ctrl_t)(n))
// Every key types on LIFT (0.4 Phase 7): the popover follows the finger while it is down, and the key under the finger
// when it comes up is the one typed, so a finger that lands a little off and rolls onto the right key still types it
// (before, LVGL typed on touch-down and dropped the key when the finger slid). A touch in the gap between keys or in the
// edge padding snaps to the nearest key (MSKeySnap). Keys never auto-repeat: a held or slow tap typed "oooo" before
// (Greg's V4-R8, 2026-11-28).
static const lv_buttonmatrix_ctrl_t K_LET = (lv_buttonmatrix_ctrl_t)(2 | LV_BUTTONMATRIX_CTRL_POPOVER | LV_BUTTONMATRIX_CTRL_NO_REPEAT | LV_BUTTONMATRIX_CTRL_CLICK_TRIG);
static const lv_buttonmatrix_ctrl_t K_FN3 = (lv_buttonmatrix_ctrl_t)(3 | LV_BUTTONMATRIX_CTRL_NO_REPEAT | LV_BUTTONMATRIX_CTRL_CLICK_TRIG | LV_BUTTONMATRIX_CTRL_CHECKED);

static const char* const KM_LOWER[] = {
  "q","w","e","r","t","y","u","i","o","p","\n",
  "a","s","d","f","g","h","j","k","l","\n",
  "ABC","z","x","c","v","b","n","m",LV_SYMBOL_BACKSPACE,"\n",
  "1#",","," ",".",LV_SYMBOL_NEW_LINE,"" };
static const char* const KM_UPPER[] = {
  "Q","W","E","R","T","Y","U","I","O","P","\n",
  "A","S","D","F","G","H","J","K","L","\n",
  "abc","Z","X","C","V","B","N","M",LV_SYMBOL_BACKSPACE,"\n",
  "1#",","," ",".",LV_SYMBOL_NEW_LINE,"" };
static const char* const KM_SPECIAL[] = {
  "1","2","3","4","5","6","7","8","9","0","\n",
  "-","/",":",";","(",")","@","&","\"","\n",
  "abc","?","!","'","#","+","=","%",LV_SYMBOL_BACKSPACE,"\n",
  "abc",","," ",".",LV_SYMBOL_NEW_LINE,"" };
static const lv_buttonmatrix_ctrl_t KC_ROWS[] = {
  K_LET,K_LET,K_LET,K_LET,K_LET,K_LET,K_LET,K_LET,K_LET,K_LET,
  K_LET,K_LET,K_LET,K_LET,K_LET,K_LET,K_LET,K_LET,K_LET,
  K_FN3,K_LET,K_LET,K_LET,K_LET,K_LET,K_LET,K_LET,K_FN3,
  K_FN3,K_LET,(lv_buttonmatrix_ctrl_t)(9 | LV_BUTTONMATRIX_CTRL_NO_REPEAT | LV_BUTTONMATRIX_CTRL_CLICK_TRIG),K_LET,(lv_buttonmatrix_ctrl_t)(4 | LV_BUTTONMATRIX_CTRL_NO_REPEAT | LV_BUTTONMATRIX_CTRL_CLICK_TRIG) };

// The same letters for a message, with a key for the T9 keypad (passwords, names and commands keep the rows above)
static const char* const KM_LOWER_M[] = {
  "q","w","e","r","t","y","u","i","o","p","\n",
  "a","s","d","f","g","h","j","k","l","\n",
  "ABC","z","x","c","v","b","n","m",LV_SYMBOL_BACKSPACE,"\n",
  "1#","T9",","," ",".",LV_SYMBOL_NEW_LINE,"" };
static const char* const KM_UPPER_M[] = {
  "Q","W","E","R","T","Y","U","I","O","P","\n",
  "A","S","D","F","G","H","J","K","L","\n",
  "abc","Z","X","C","V","B","N","M",LV_SYMBOL_BACKSPACE,"\n",
  "1#","T9",","," ",".",LV_SYMBOL_NEW_LINE,"" };
#define K_WIDE(n) ((lv_buttonmatrix_ctrl_t)((n) | LV_BUTTONMATRIX_CTRL_NO_REPEAT | LV_BUTTONMATRIX_CTRL_CLICK_TRIG))
static const lv_buttonmatrix_ctrl_t KC_ROWS_M[] = {
  K_LET,K_LET,K_LET,K_LET,K_LET,K_LET,K_LET,K_LET,K_LET,K_LET,
  K_LET,K_LET,K_LET,K_LET,K_LET,K_LET,K_LET,K_LET,K_LET,
  K_FN3,K_LET,K_LET,K_LET,K_LET,K_LET,K_LET,K_LET,K_FN3,
  K_FN3,K_FN3,K_LET,K_WIDE(6),K_LET,K_WIDE(4) };
// T9: twelve wide keys as on a phone. The key at the right of 4 5 6 shows and changes the capitals, so there is one map for each.
#define KM_PAD(cap) { "1\n. , ?","2\nabc","3\ndef",LV_SYMBOL_BACKSPACE,"\n", "4\nghi","5\njkl","6\nmno",cap,"\n", \
  "7\npqrs","8\ntuv","9\nwxyz","1#","\n", "qwerty","0\nspace","next\nword",LV_SYMBOL_NEW_LINE,"" }
static const char* const KM_PAD_LOW[] = KM_PAD("abc");
static const char* const KM_PAD_FIRST[] = KM_PAD("Abc");
static const char* const KM_PAD_ALL[] = KM_PAD("ABC");
static const lv_buttonmatrix_ctrl_t KC_PAD[] = {
  K_WIDE(4),K_WIDE(4),K_WIDE(4),K_FN3, K_WIDE(4),K_WIDE(4),K_WIDE(4),K_FN3, K_WIDE(4),K_WIDE(4),K_WIDE(4),K_FN3,
  K_WIDE(4 | LV_BUTTONMATRIX_CTRL_CHECKED),K_WIDE(4),K_WIDE(4 | LV_BUTTONMATRIX_CTRL_CHECKED),K_FN3 };

static int k_mode = 0;            // 0 = message, 1 = password (masked, eye, Join), 2 = text prompt, 3 = a node's command line
static char k_note[64] = "";      // password prompt: a line under the title (red when k_note_err)
static bool k_note_err = false, k_reveal = false;
static lv_obj_t* k_eye = nullptr; // password prompt: show / hide
static char k_toname[40] = "";
static char k_title[96] = "";
static bool k_digits = false;     // text prompt: open on the number keys
static int k_ky = 0;              // where the keyboard starts for messages and passwords
static void prompt_layout();
static void (*k_done)(const char*) = nullptr;
// Quick messages, ranked by what MeshCore users really send on public channels (MeshSonar data, 354k channel messages,
// 30 days to 2026-11-28; bot commands left out). {hops} and {snr} fill in from the last message heard in this chat,
// {near} from the nearest town to your position; a phrase whose value is not known is not offered.
struct QuickMsg { const char* text; uint8_t group; bool chip; };
enum { QG_EMOJI, QG_ACK, QG_YES, QG_HELLO, QG_SIGNAL, QG_ASK, QG_STATUS, QG_COUNT };
static const char* QG_NAMES[QG_COUNT] = { "Emoji", "Test and copy", "Yes, no, thanks", "Hello", "Signal report", "Questions", "Status" };
static const QuickMsg QUICK[] = {
  { "Test", QG_ACK, true }, { "Copy", QG_ACK, true }, { "Ack", QG_ACK, true }, { "Received", QG_ACK, false },
  { "Testing, anyone copy?", QG_ACK, false }, { "Loud and clear", QG_ACK, false }, { "Roger", QG_ACK, false }, { "Ping", QG_ACK, false },
  { "👍", QG_EMOJI, true }, { "👋", QG_EMOJI, true }, { "😂", QG_EMOJI, true }, { "❤️", QG_EMOJI, false }, { "😀", QG_EMOJI,
  false }, { "😊", QG_EMOJI, false }, { "😉", QG_EMOJI, false }, { "😎", QG_EMOJI, false }, { "🤔", QG_EMOJI, false }, {
  "😢", QG_EMOJI, false }, { "😡", QG_EMOJI, false }, { "😮", QG_EMOJI, false }, { "🙏", QG_EMOJI, false }, { "👏", QG_EMOJI,
  false }, { "👌", QG_EMOJI, false }, { "💪", QG_EMOJI, false }, { "🎉", QG_EMOJI, false }, { "🔥", QG_EMOJI, false }, {
  "⭐", QG_EMOJI, false }, { "✅", QG_EMOJI, false }, { "❌", QG_EMOJI, false }, { "⚠️", QG_EMOJI, false }, { "📡",
  QG_EMOJI, false }, { "📻", QG_EMOJI, false }, { "🔋", QG_EMOJI, false }, { "🚗", QG_EMOJI, false }, { "🏠", QG_EMOJI,
  false }, { "📍", QG_EMOJI, false }, { "☀️", QG_EMOJI, false }, { "🌧️", QG_EMOJI, false }, { "❄️", QG_EMOJI, false }, {
  "⚡", QG_EMOJI, false }, { "🇺🇸", QG_EMOJI, false }, { "🇨🇦", QG_EMOJI, false },
  { "Yes", QG_YES, true }, { "No", QG_YES, true }, { "OK", QG_YES, true }, { "Thanks!", QG_YES, true }, { "Yep", QG_YES, false },
  { "Thank you", QG_YES, false }, { "Nice", QG_YES, false }, { "lol", QG_YES, false },
  { "Hello", QG_HELLO, true }, { "Good morning", QG_HELLO, true }, { "Hi", QG_HELLO, false }, { "Morning all", QG_HELLO, false },
  { "Good evening", QG_HELLO, false }, { "Hello mesh", QG_HELLO, false }, { "Howdy", QG_HELLO, false }, { "Good night", QG_HELLO, false },
  { "Welcome!", QG_HELLO, false }, { "73", QG_HELLO, false },
  { "{hops} hops", QG_SIGNAL, true }, { "Heard you {hops} hops", QG_SIGNAL, false }, { "SNR {snr} dB", QG_SIGNAL, true },
  { "SNR {snr}, {hops} hops", QG_SIGNAL, false }, { "Weak signal here", QG_SIGNAL, false },
  { "Anyone around?", QG_ASK, true }, { "Anyone hear me?", QG_ASK, false }, { "Copy?", QG_ASK, false }, { "Where are you?", QG_ASK, false },
  { "How are you?", QG_ASK, false }, { "What's up?", QG_ASK, false }, { "New here, hi all", QG_ASK, false },
  { "All good here", QG_STATUS, false }, { "On my way", QG_STATUS, true }, { "Near {near}", QG_STATUS, false }, { "Heading home", QG_STATUS, false },
  { "Be right back", QG_STATUS, false },
};
static const int QUICK_N = sizeof(QUICK) / sizeof(QUICK[0]);
static lv_obj_t *k_qrow = nullptr, *k_qpanel = nullptr;
static lv_obj_t *k_send = nullptr, *k_qbtn = nullptr;   // Send / OK / Join, and (landscape) the quick-message button
static bool k_for_chat = false;     // the field holds a chat message (its draft is saved on close), not a prompt
static lv_obj_t* k_left = nullptr;   // bytes left in this message, shown from 30 left (the phone shows its count at 20)

// Fill the placeholders. false = a value is not known here (the phrase is then not offered).
static bool quick_expand(const char* in, char* out, size_t n) {
  int8_t snr4 = 0; uint8_t hops = 0;
  bool rx = k_mode == 0 && thread_last_rx(snr4, hops);
  size_t o = 0;
  for (const char* p = in; *p && o < n - 1; ) {
    if (*p != '{') { out[o++] = *p++; continue; }
    char v[48] = "";
    if (strncmp(p, "{hops}", 6) == 0) { if (!rx) return false; snprintf(v, sizeof(v), "%u", hops); p += 6; }
    else if (strncmp(p, "{snr}", 5) == 0) { if (!rx) return false; snprintf(v, sizeof(v), "%.1f", snr4 / 4.0f); p += 5; }
    else if (strncmp(p, "{near}", 6) == 0) {
      double la, lo; const char *nm, *st; float km;
      if (!my_position(la, lo) || !MSPlaces::nearest(la, lo, &nm, &st, &km)) return false;
      snprintf(v, sizeof(v), "%s, %s", nm, st); p += 6;
    } else { out[o++] = *p++; continue; }
    for (const char* q = v; *q && o < n - 1; q++) out[o++] = *q;
  }
  out[o] = 0;
  return true;
}

// Closing a message keeps what was typed as that chat's draft (it comes back when the chat's compose opens again).
// The cursor. LVGL shows one only in a field that has the focus, and gives the focus to its keyboard instead of the field, so there was none
// until the text was touched. It blinks while the keyboard is open and rests when it is closed.
static void cursor_blink(bool on) {
  for (lv_state_t st : { LV_STATE_DEFAULT, LV_STATE_FOCUSED }) lv_obj_set_style_anim_duration(k_ta, on ? 500 : 0, (lv_style_selector_t)LV_PART_CURSOR | st);
  lv_obj_send_event(((lv_textarea_t*)k_ta)->label, LV_EVENT_STYLE_CHANGED, nullptr);   // starts or stops it
}
static void compose_close() {
  if (k_mode == 0 && k_for_chat && k_ta) thread_draft_save(lv_textarea_get_text(k_ta));
  cursor_blink(false);
  lv_obj_add_flag(k_overlay, LV_OBJ_FLAG_HIDDEN);
}

// The byte limit, kept as you type (MeshCore counts bytes: an accented letter takes 2, most emoji 4; before 2.3 the field
// counted 150 characters, so a message with emoji passed and was then cut mid-letter). Past the limit the last
// characters typed or pasted are taken off again, with a short note.
static bool k_trimming = false;
static void compose_bytes_update() {
  if (!k_left || !k_ta) return;
  if (k_mode != 0) { lv_obj_add_flag(k_left, LV_OBJ_FLAG_HIDDEN); return; }
  int max = thread_max_bytes();
  const char* t = lv_textarea_get_text(k_ta);
  int used = (int)strlen(t);
  if (used > max && !k_trimming) {
    k_trimming = true;
    size_t keep = MSUtf8::fitLen(t, (size_t)max);
    char buf[168]; utf8_copy(buf, t, keep + 1 < sizeof(buf) ? keep + 1 : sizeof(buf));
    lv_textarea_set_text(k_ta, buf);
    k_trimming = false;
    used = (int)strlen(lv_textarea_get_text(k_ta));
    toast("Message full", "A radio message holds 160 bytes. Accents take 2, emoji 4.", -1);
  }
  int left = max - used;
  if (left > 30) { lv_obj_add_flag(k_left, LV_OBJ_FLAG_HIDDEN); return; }
  lv_obj_remove_flag(k_left, LV_OBJ_FLAG_HIDDEN);
  lv_label_set_text_fmt(k_left, "%d", left);
  lv_obj_set_style_text_color(k_left, C(left <= 10 ? C_DANGER : C_MUTED), 0);
}
// A node's command (k_mode 3): the chips show what fits the text so far, the title says what the command does and takes
static uint8_t k_node = 0;               // MSCliCore::For bit of the node
static MSCliCore::Offer k_offer[8]; static int k_offer_n = 0;
static void offer_take(int i) {
  if (i < 0 || i >= k_offer_n) return;
  char t[64]; strcpy(t, k_offer[i].text);
  lv_textarea_set_text(k_ta, t);         // the change event fills the chips again
}
static void command_help() {
  const char* t = lv_textarea_get_text(k_ta);
  const MSCliCore::Cmd* c = MSCliCore::find(t);
  k_offer_n = cmdline_offers(t, k_node, k_offer, 8);
  const char* say = !c ? (*t && !k_offer_n && !MSCliCore::asksForList(t) ? "Unknown command" : k_toname)
                 : (c->args && strncasecmp(t, "get ", 4) != 0 ? c->args : c->what);   // measured from here: the label keeps its dots
  // up to two lines beside the buttons, in the middle of the bar
  int w = DW - 50 - 72, lh = lv_font_get_line_height(&ms_font_11);
  lv_point_t sz; int sp = lv_obj_get_style_text_line_space(k_to, 0); lv_text_get_size(&sz, say, &ms_font_11, 0, sp, w, LV_TEXT_FLAG_NONE);
  int h = sz.y > lh ? 2 * lh + sp : lh;
  lv_obj_set_size(k_to, w, h);
  lv_label_set_text(k_to, say);
  lv_obj_set_y(k_to, 17 - h / 2 < 0 ? 0 : 17 - h / 2);
  lv_obj_set_style_text_color(k_to, C(c ? C_TEXT : C_MUTED), 0);
  if (!k_qrow) return;
  lv_obj_clean(k_qrow);
  for (int i = 0; i < k_offer_n; i++) {
    lv_obj_t* b = button(k_qrow, LV_SIZE_CONTENT, 26, C_ACCENT_CT, C_ON_ACCENT_CT, k_offer[i].text,
                         [](lv_event_t* e) { static int at; at = (int)(intptr_t) lv_event_get_user_data(e); lv_async_call([](void*) { offer_take(at); }, nullptr); }, (void*)(intptr_t)i);
    lv_obj_set_style_pad_hor(b, 10, 0); lv_obj_set_style_radius(b, 13, 0);
  }
  lv_obj_scroll_to_x(k_qrow, 0, LV_ANIM_OFF);
}

// ---- word suggestions and the T9 keypad (messages only; the search is in MSPredict)
// While a word is typed its row stands over the keys: upright in the place of the quick phrases, sideways in the place of
// the recipient. A tap puts the word in and a space after it; nothing changes a typed word by itself.
// word_row_on: Settings > Messages, sounds > Word suggestions; kb_t9: the keypad is the keyboard for messages (MSUISettings.cpp)
static lv_obj_t *k_wrow = nullptr, *k_wbtn[6], *k_wspell = nullptr, *k_wlist = nullptr;
static MSPredict::Word k_words[6]; static int k_word_n = 0;
static MSPredict::Keypad pad;            // the word being typed on the keypad
static int pad_end = -1;                 // the cursor stands here after that word; anywhere else, the word is finished
static bool pad_spell = false;           // "Spell": letter by letter, several taps on a key, until the word ends
static char pad_key_last = 0; static int pad_taps = 0; static uint32_t pad_key_ms = 0;
static MSPredict::Keypad::Case pad_case = MSPredict::Keypad::LOWER; static bool pad_case_own = false;   // own: chosen with the key
static const uint32_t PAD_NEXT_MS = 900, PAD_HOLD_MS = 800;
static int k_space_at = -1;              // the cursor after a space that came with a suggestion: "." takes it back
static bool k_busy = false;              // we are changing the field ourselves
static uint32_t kb_down_ms = 0;

static int cursor_byte(const char* t) {
  int i = 0;
  for (uint32_t c = lv_textarea_get_cursor_pos(k_ta); c && t[i]; c--) { i++; while ((t[i] & 0xC0) == 0x80) i++; }
  return i;
}
static bool word_char(char c) { return MSPredict::digitOf(c) || c == '\''; }
// The letters before the cursor when it stands at the end of a word, else 0
static int word_here(MSPredict::Word out) {
  const char* t = lv_textarea_get_text(k_ta);
  int at = cursor_byte(t), from = at;
  out[0] = 0;
  if (word_char(t[at])) return 0;
  while (from > 0 && word_char(t[from - 1])) from--;
  if (from > 0 && ((t[from - 1] & 0x80) || (t[from - 1] >= '0' && t[from - 1] <= '9'))) return 0;   // "caf\xC3\xA9", "73de": not ours
  while (from < at && t[from] == '\'') from++;
  if (at - from >= MSPredict::WORD_MAX) return 0;
  memcpy(out, t + from, at - from); out[at - from] = 0;
  return at - from;
}
// Put `w` in the place of the `old` letters before the cursor. false: it does not fit in a message, nothing changed.
static bool word_swap(int old, const char* w, bool space) {
  const char* t = lv_textarea_get_text(k_ta);
  int at = cursor_byte(t);
  if (old > at) old = at;
  bool step_over = space && t[at] == ' ';
  int len = (int)strlen(w), more = len + (space && !step_over ? 1 : 0) - old;
  if (more > 0 && (int)strlen(t) + more > thread_max_bytes()) {
    toast("Message full", "A radio message holds 160 bytes. Accents take 2, emoji 4.", -1);
    return false;
  }
  int same = 0;
  while (same < old && w[same] && w[same] == t[at - old + same]) same++;
  k_busy = true;
  for (int i = same; i < old; i++) lv_textarea_delete_char(k_ta);
  if (w[same]) lv_textarea_add_text(k_ta, w + same);
  if (step_over) lv_textarea_cursor_right(k_ta); else if (space) lv_textarea_add_char(k_ta, ' ');
  k_busy = false;
  compose_bytes_update();
  return true;
}
static void kb_use_t9(bool on);
static void space_back() {   // "word ." becomes "word."
  if (k_space_at > 0 && k_space_at == (int)lv_textarea_get_cursor_pos(k_ta)) {
    const char* t = lv_textarea_get_text(k_ta); int at = cursor_byte(t);
    if (at > 0 && t[at - 1] == ' ') { k_busy = true; lv_textarea_delete_char(k_ta); k_busy = false; }
  }
  k_space_at = -1;
}

static void words_update() {
  if (!k_wrow || k_mode != 0) return;
  int pick = 0; k_word_n = 0;
  bool on = false;
  if (pad.active()) {
    on = true; pick = pad.picked(); k_word_n = pad.count();
    for (int i = 0; i < k_word_n; i++) strcpy(k_words[i], pad.found(i));
  } else if (word_row_on) {
    MSPredict::Word w;
    if (word_here(w)) { k_word_n = MSPredict::complete(w, k_words, 6); on = portrait() || k_word_n > 0; }
  }
  if (pad_spell) on = true;
  for (int i = 0; i < 6; i++) {
    if (i >= k_word_n) { lv_obj_add_flag(k_wbtn[i], LV_OBJ_FLAG_HIDDEN); continue; }
    lv_obj_remove_flag(k_wbtn[i], LV_OBJ_FLAG_HIDDEN);
    lv_obj_t* l = lv_obj_get_child(k_wbtn[i], 0);
    lv_label_set_text(l, k_words[i]);
    bool chosen = pad.active() && i == pick;   // the word that stands in the message; over the letters none does yet
    lv_obj_set_style_bg_color(k_wbtn[i], C(chosen ? C_ACCENT_CT : C_SURF_HST), 0);
    lv_obj_set_style_text_color(l, C(chosen ? C_ON_ACCENT_CT : C_TEXT), 0);
  }
#ifndef MS_KEY_NAV              // the letters button belongs to the number pad on the screen
  lv_obj_set_style_bg_color(k_wspell, C(pad_spell ? C_ACCENT_CT : C_SURF_HI), 0);
  lv_obj_set_style_text_color(lv_obj_get_child(k_wspell, 0), C(pad_spell ? C_ON_ACCENT_CT : C_MUTED), 0);
#endif
  auto show = [](lv_obj_t* o, bool yes) { if (o) { if (yes) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN); } };
  show(k_wrow, on);
  show(k_wspell, pad.active() || pad_spell); show(k_wlist, !pad.active() && !pad_spell);   // one place, always in sight
#ifndef MS_KEY_NAV              // with keys the words have a line of their own
  if (portrait()) show(k_qrow, !on);
  else {
    show(k_to, !on); show(k_qbtn, !on);
    bool left = !lv_obj_has_flag(k_left, LV_OBJ_FLAG_HIDDEN);   // the bytes left stand beside Send meanwhile
    lv_obj_set_width(k_wrow, DW - 48 - 72 - (left ? 28 : 0));
    lv_obj_set_x(k_left, on ? DW - 72 - 26 : DW - 142);
  }
#endif
  if (on) lv_obj_scroll_to_x(k_wrow, 0, LV_ANIM_OFF);
}

static bool sentence_start() {
  const char* t = lv_textarea_get_text(k_ta);
  size_t n = strlen(t);
  return n == 0 || (n >= 2 && t[n - 1] == ' ' && (t[n - 2] == '.' || t[n - 2] == '?' || t[n - 2] == '!'));
}
static bool pad_on() { lv_keyboard_mode_t m = lv_keyboard_get_mode(k_kb); return m >= LV_KEYBOARD_MODE_USER_1 && m <= LV_KEYBOARD_MODE_USER_3; }
static void kb_mode(lv_keyboard_mode_t m) {
  bool p = m >= LV_KEYBOARD_MODE_USER_1;
  if (m != lv_keyboard_get_mode(k_kb)) lv_keyboard_set_mode(k_kb, m);
  lv_obj_set_style_text_font(k_kb, p || portrait() ? &ms_font_13 : &ms_font_15b, LV_PART_ITEMS);
}
// the capitals key shows what the next word gets; the first word of a sentence gets its capital by itself
static void pad_case_show() {
  if (!pad.active() && !pad_spell && !pad_case_own) pad_case = sentence_start() ? MSPredict::Keypad::FIRST : MSPredict::Keypad::LOWER;
  if (pad_on()) kb_mode((lv_keyboard_mode_t)(LV_KEYBOARD_MODE_USER_1 + pad_case));
}
// The word is finished: what stands in the field stays
static void pad_done() {
  pad.clear(); pad_end = -1; pad_spell = false; pad_key_last = 0;
  if (pad_case != MSPredict::Keypad::ALL) pad_case_own = false;
}
static void word_take(int i) {
  if (i < 0 || i >= k_word_n) return;
  MSPredict::Word w, was; strcpy(w, k_words[i]);
  int old = pad.active() ? (int)strlen(pad.text()) : word_here(was);
  if (!word_swap(old, w, true)) return;
  k_space_at = (int)lv_textarea_get_cursor_pos(k_ta);
  pad_done();
}
static void auto_shift();
static bool slid_off(lv_event_t* e) {   // the finger left the button before it came up
  lv_indev_t* in = lv_indev_active();
  if (!in) return false;
  lv_point_t p; lv_area_t a;
  lv_indev_get_point(in, &p);
  lv_obj_get_click_area((lv_obj_t*) lv_event_get_current_target(e), &a);
  return p.x < a.x1 || p.x > a.x2 || p.y < a.y1 || p.y > a.y2;
}
static void word_cb(lv_event_t* e) {
  if (slid_off(e)) return;
  int i = (int)(intptr_t) lv_event_get_user_data(e);
  if (i >= 0) word_take(i);
  else {   // Spell: begin this word again, letter by letter; once more: back to words
    bool spell = !pad_spell;
    if (pad.active()) word_swap((int)strlen(pad.text()), "", false);
    bool own = pad_case_own; MSPredict::Keypad::Case c = pad_case;
    pad_done();
    pad_spell = spell;
    if (spell) { pad_case = c; pad_case_own = own; }
    pad_end = (int)lv_textarea_get_cursor_pos(k_ta);
  }
  auto_shift(); pad_case_show(); words_update();
}

// A key of the keypad
static void pad_press(const char* key) {
  using MSPredict::Keypad;
  bool typed = key[0] && key[1] == '\n';               // "2\nabc": a digit key
  person_typing();
  int at = (int)lv_textarea_get_cursor_pos(k_ta);
  if ((pad.active() || pad_spell || pad_key_last) && at != pad_end) pad_done();
  bool held = millis() - kb_down_ms >= PAD_HOLD_MS && !pad.active() && !pad_spell;
  bool again = pad_key_last == key[0] && millis() - pad_key_ms < PAD_NEXT_MS;
  char one[2] = { 0, 0 };
  if (typed && key[0] >= '0' && key[0] <= '9' && held) {   // held: the digit itself
    one[0] = key[0]; k_space_at = -1; word_swap(0, one, false); pad_done();
  } else if (typed && key[0] >= '2' && key[0] <= '9' && pad_spell) {
    const char* l = MSPredict::lettersOf(key[0]);
    pad_taps = again ? pad_taps + 1 : 0;
    MSPredict::Word w; bool first = (again ? word_here(w) <= 1 : word_here(w) == 0);
    one[0] = l[pad_taps % strlen(l)];
    if (pad_case == Keypad::ALL || (pad_case == Keypad::FIRST && first)) one[0] -= 32;
    if (word_swap(again ? 1 : 0, one, false)) { pad_key_last = key[0]; pad_key_ms = millis(); }
    k_space_at = -1;
  } else if (typed && key[0] >= '2' && key[0] <= '9') {
    if (!pad.active()) pad.setCase(pad_case);
    int old = (int)strlen(pad.text()), was = pad.picked();
    if (pad.press(key[0]) && !word_swap(old, pad.text(), false)) { pad.back(); pad.choose(was); }   // the field still holds that word
    k_space_at = -1;
  } else if (key[0] == '1' && typed) {
    static const char P[] = ".,?!'-:1";
    pad_taps = again ? pad_taps + 1 : 0;
    one[0] = P[pad_taps % (sizeof(P) - 1)];
    if (!again) { space_back(); bool s = pad_spell; pad_done(); pad_spell = s && one[0] == '\''; }
    if (word_swap(again ? 1 : 0, one, false)) { pad_key_last = '1'; pad_key_ms = millis(); }
  } else if (key[0] == '0' && typed) {
    pad_done();
    if (k_space_at == at) k_space_at = -1;              // the space came with the word already
    else word_swap(0, " ", false);
  } else if (strcmp(key, "next\nword") == 0) {
    pad_key_last = 0;                                   // spelling: the next letter may be on the same key
    if (pad.active()) { int old = (int)strlen(pad.text()); int was = pad.picked(); pad.next(); if (!word_swap(old, pad.text(), false)) pad.choose(was); }
  } else if (strcmp(key, LV_SYMBOL_BACKSPACE) == 0) {
    k_space_at = -1; pad_key_last = 0;
    if (pad.active()) { int old = (int)strlen(pad.text()); pad.back(); word_swap(old, pad.text(), false); if (!pad.active()) pad_done(); }
    else { k_busy = true; lv_textarea_delete_char(k_ta); k_busy = false; compose_bytes_update(); }
  } else if (strcmp(key, "abc") == 0 || strcmp(key, "Abc") == 0 || strcmp(key, "ABC") == 0) {
    int old = (int)strlen(pad.text());
    pad_case = (Keypad::Case)((pad_case + 1) % 3); pad_case_own = true;
    if (pad.active()) { pad.setCase(pad_case); word_swap(old, pad.text(), false); }
  } else if (strcmp(key, LV_SYMBOL_NEW_LINE) == 0) {
    k_space_at = -1; pad_done(); word_swap(0, "\n", false);
  } else if (strcmp(key, "1#") == 0) {
    pad_done(); kb_mode(LV_KEYBOARD_MODE_SPECIAL);
  } else if (strcmp(key, "qwerty") == 0) {
    pad_done(); kb_use_t9(false);
  }
  pad_end = (int)lv_textarea_get_cursor_pos(k_ta);
  pad_case_show(); words_update();
}

static void kb_use_t9(bool on) {
  if (kb_t9 != on) { kb_t9 = on; Preferences p; if (p.begin("msui", false)) { p.putBool("t9", on); p.end(); } }
  kb_mode(on ? LV_KEYBOARD_MODE_USER_1 : LV_KEYBOARD_MODE_TEXT_LOWER);
  if (!on) auto_shift();
}

// Runs before LVGL types a key of the message keyboard. Taken care of here: LVGL does nothing more with it.
static void kb_first_cb(lv_event_t* e) {
  if (k_mode != 0) return;
  uint32_t id = lv_buttonmatrix_get_selected_button(k_kb);
  const char* key = id == LV_BUTTONMATRIX_BUTTON_NONE ? nullptr : lv_buttonmatrix_get_button_text(k_kb, id);
  if (!key) return;
  bool mine = true;
  if (pad_on()) pad_press(key);
  else if (strcmp(key, "T9") == 0) { kb_use_t9(true); pad_case_show(); words_update(); }
  else if (strcmp(key, "abc") == 0 && kb_t9) { kb_mode(LV_KEYBOARD_MODE_USER_1); pad_case_show(); }   // back from the numbers
  else {
    mine = false;
    if (key[0] && !key[1] && strchr(".,?!;:", key[0])) space_back();
    else if (strcmp(key, " ") == 0 && k_space_at == (int)lv_textarea_get_cursor_pos(k_ta)) mine = true;   // the space came with the word already
    if (strcmp(key, "1#") != 0 && strcasecmp(key, "abc") != 0) k_space_at = -1;   // the "?" is on the other page
  }
  if (!mine) return;
  last_activity = millis(); person_typing();
  lv_event_stop_processing(e);
}
// A space that fills a line puts the cursor on the next one, which LVGL does not scroll to: held sideways, with one line in sight, it was gone.
static void cursor_in_view() {
  const lv_textarea_t* t = (const lv_textarea_t*)k_ta;
  lv_area_t in; lv_obj_get_content_coords(k_ta, &in);
  lv_obj_update_layout(k_ta);
  const int below = t->label->coords.y1 + t->cursor.area.y2 - in.y2;
  if (below > 2) lv_obj_scroll_by(k_ta, 0, -below, LV_ANIM_OFF);
}
static void ta_changed_cb(lv_event_t* e) {
  (void)e;
  cursor_in_view();
  if (k_busy) return;
  if (k_mode == 3) { command_help(); return; }
  if (!k_trimming) compose_bytes_update();
  if (pad.active() || pad_spell || pad_key_last) pad_done();   // changed by something else: a phrase, another keyboard
  if (k_mode == 0) pad_case_show();
  words_update();
}
// a tap in the text moves the cursor: to another word
static void ta_tapped_cb(lv_event_t* e) { (void)e; if (k_mode != 0) return; k_space_at = -1; if ((int)lv_textarea_get_cursor_pos(k_ta) != pad_end) pad_done(); words_update(); }

static void compose_send() {
  const char* txt = lv_textarea_get_text(k_ta);
  if (k_mode == 3 && MSCliCore::needsValue(txt)) {
    lv_obj_set_style_text_color(k_to, C(C_DANGER), 0);   // the line over the field says what goes after it
    return;
  }
  if (k_mode != 0) {   // password, command or text prompt: hand the text to whoever asked
    static char buf[160];
    strncpy(buf, txt ? txt : "", sizeof(buf) - 1); buf[sizeof(buf) - 1] = 0;
    lv_textarea_set_text(k_ta, "");
    k_mode = 0;
    compose_close();
    if (k_done) k_done(buf);
    return;
  }
  if (txt && *txt && !thread_send_text(txt)) {
    // refused at once (the contact or channel is gone, or the radio's queue is full): keep the text, say so
    toast("Not sent", "Your radio could not take it. The text is kept: try Send again.", -1);
    refresh_page(P_THREAD, true);
    return;
  }
  lv_textarea_set_text(k_ta, "");
  person = true;
  compose_close();
  lv_refr_now(disp);        // the keyboard goes at once; the text shows when the radio has had its turn
  sent_ms = max(millis(), 1UL);   // after the drawing, which takes 0.7 s in a long chat
  thread_refresh_soon();
}

static void auto_shift() {
  if (!k_kb) return;
  if (k_mode != 0) return;   // never auto-capitalise a password or a name
  const char* t = lv_textarea_get_text(k_ta);
  size_t n = strlen(t);
  static size_t caps_len = 0;   // one capital per shift, unless the user touched ABC again after it
  if (n < caps_len) caps_len = 0;   // that capital is gone (sent or deleted): the next one counts again, else "TIme"
  bool start = sentence_start();
  lv_keyboard_mode_t m = lv_keyboard_get_mode(k_kb);
  if (start && m == LV_KEYBOARD_MODE_TEXT_LOWER) lv_keyboard_set_mode(k_kb, LV_KEYBOARD_MODE_TEXT_UPPER);
  else if (!start && m == LV_KEYBOARD_MODE_TEXT_UPPER && n > 0 && t[n - 1] >= 'A' && t[n - 1] <= 'Z') {
    if (n != caps_len) { caps_len = n; lv_keyboard_set_mode(k_kb, LV_KEYBOARD_MODE_TEXT_LOWER); }
  }
}

static void kb_cb(lv_event_t* e) {
  lv_event_code_t code = lv_event_get_code(e);
  // The bottom-right key is a new line (Andy, 2026-11-29: the old send key sent half-typed messages by accident).
  // Messages are sent only with Send at the top; a password or name prompt is one line, so its new-line key is Join / OK.
  if (code == LV_EVENT_READY) { if (k_mode != 0) compose_send(); }
  else if (code == LV_EVENT_CANCEL) compose_close();
  else if (code == LV_EVENT_VALUE_CHANGED) { last_activity = millis(); person_typing(); auto_shift(); }
}

static void quick_panel_show(bool on);
// tap: add the phrase to the message; hold: add it and send at once
static void quick_cb(lv_event_t* e) {
  int i = (int)(intptr_t) lv_event_get_user_data(e);
  if (i < 0 || i >= QUICK_N) return;
  if (slid_off(e)) return;   // neither touches nor holds the phrase: a slow slide used to send it
  char q[64];
  if (!quick_expand(QUICK[i].text, q, sizeof(q))) return;
  const char* cur = lv_textarea_get_text(k_ta);
  bool row = QUICK[i].group == QG_EMOJI && cur && *cur && (cur[strlen(cur) - 1] & 0x80);   // emoji after emoji: no space
  if (cur && *cur && cur[strlen(cur) - 1] != ' ' && !row) lv_textarea_add_char(k_ta, ' ');
  lv_textarea_add_text(k_ta, q);
  quick_panel_show(false);
  if (lv_event_get_code(e) == LV_EVENT_LONG_PRESSED) { compose_send(); return; }
  auto_shift(); pad_case_show();
}
static void quick_more_cb(lv_event_t* e) { (void)e; quick_panel_show(k_qpanel && lv_obj_has_flag(k_qpanel, LV_OBJ_FLAG_HIDDEN)); }

// the chip row (most used) and the full grouped panel; rebuilt on every open so {hops}/{snr}/{near} are current
static void quick_fill() {
  if (!k_qpanel) return;
  char q[64];
  if (k_qrow && portrait()) {   // chips above the keyboard (landscape has no room for them: the keys get it)
  lv_obj_clean(k_qrow);
  lv_obj_t* more = button(k_qrow, LV_SIZE_CONTENT, 26, C_SURF_HI, C_TEXT, LV_SYMBOL_LIST " All", quick_more_cb, nullptr);
  lv_obj_set_style_pad_hor(more, 10, 0); lv_obj_set_style_radius(more, 13, 0);
  for (int i = 0; i < QUICK_N; i++) {
    if (!QUICK[i].chip || !quick_expand(QUICK[i].text, q, sizeof(q))) continue;
    lv_obj_t* b = button(k_qrow, LV_SIZE_CONTENT, 26, C_ACCENT_CT, C_ON_ACCENT_CT, q, quick_cb, (void*)(intptr_t)i);
    lv_obj_add_event_cb(b, quick_cb, LV_EVENT_LONG_PRESSED, (void*)(intptr_t)i);
    lv_obj_set_style_pad_hor(b, 10, 0); lv_obj_set_style_radius(b, 13, 0);
  }
  }
  lv_obj_t* list = lv_obj_get_child(k_qpanel, 1);
  lv_obj_clean(list);
  int bw = portrait() ? (DW - 18) / 2 : (DW - 24) / 3;
  for (int g = 0; g < QG_COUNT; g++) {
    lv_obj_t* cap = label(list, &ms_font_11, C_MUTED, QG_NAMES[g]);
    lv_obj_set_width(cap, DW - 12);
    for (int i = 0; i < QUICK_N; i++) {
      if (QUICK[i].group != g || !quick_expand(QUICK[i].text, q, sizeof(q))) continue;
      // sized to the phrase (a fixed grid wrapped and clipped the longer ones), at least a comfortable tap width
      lv_obj_t* b = button(list, LV_SIZE_CONTENT, KEYSZ(32, 24), C_SURF_HI, C_TEXT, q, quick_cb, (void*)(intptr_t)i);
      lv_obj_add_event_cb(b, quick_cb, LV_EVENT_LONG_PRESSED, (void*)(intptr_t)i);
      lv_obj_set_style_min_width(b, g == QG_EMOJI ? 42 : bw / 2, 0);
      lv_obj_set_style_pad_hor(b, g == QG_EMOJI ? 4 : 12, 0);
    }
  }
}
static void quick_panel_show(bool on) {
  if (!k_qpanel) return;
#ifdef MS_KEY_NAV
  on = k_mode == 0;   // always in sight under a message, never over a password or a name
#endif
  if (on) { lv_obj_remove_flag(k_qpanel, LV_OBJ_FLAG_HIDDEN); lv_obj_move_foreground(k_qpanel); }
  else lv_obj_add_flag(k_qpanel, LV_OBJ_FLAG_HIDDEN);
}

#ifdef MS_BOARD_TDECK
// The signs the T-Deck's keyboard doesn't have, in two rows at the bottom: always there for passwords and names, behind
// the "#%" button while a message is written.
static lv_obj_t *k_sym = nullptr, *k_symb = nullptr;
static void sym_show(bool on) {
  if (!k_sym) return;
  if (on) { lv_obj_remove_flag(k_sym, LV_OBJ_FLAG_HIDDEN); lv_obj_move_foreground(k_sym); } else lv_obj_add_flag(k_sym, LV_OBJ_FLAG_HIDDEN);
}
static void sym_cb(lv_event_t* e) { keyInput((uint8_t)(intptr_t)lv_event_get_user_data(e)); }
static void build_sym(int bar_h) {
  static const char SYM[] = "%&<=>[]{}^~|\\`";
  const int n = sizeof(SYM) - 1, per = n / 2, gap = 4, w = (DW - gap) / per - gap, h = 34;
  k_sym = box(k_overlay, DW, 2 * (h + gap) + 4 * gap, C_BG);
  lv_obj_align(k_sym, LV_ALIGN_BOTTOM_MID, 0, 0);
  lv_obj_add_flag(k_sym, LV_OBJ_FLAG_CLICKABLE);
  for (int i = 0; i < n; i++) {
    char t[2] = { SYM[i], 0 };
    lv_obj_t* b = button(k_sym, w, h, C_SURF_HST, C_TEXT, t, sym_cb, (void*)(intptr_t)(uint8_t)SYM[i]);
    lv_obj_set_pos(b, gap + (i % per) * (w + gap), 4 * gap + (i / per) * (h + gap));
  }
  k_symb = button(k_overlay, 44, bar_h, C_SURF_HI, C_TEXT, "#%", [](lv_event_t*) { sym_show(lv_obj_has_flag(k_sym, LV_OBJ_FLAG_HIDDEN)); }, nullptr);
  lv_obj_set_pos(k_symb, DW - 68 - 48, 2);   // the place of a password's eye
}
#endif
static void compose_cancel_cb(lv_event_t* e) { (void)e; compose_close(); if (k_mode != 0) { k_mode = 0; lv_textarea_set_text(k_ta, ""); } }
static void compose_send_cb(lv_event_t* e) { (void)e; compose_send(); }

// Where the question, the text field and the keyboard go. A message or password: the field under a one-line title.
// A question (k_mode 2) is shown whole, wrapped: held upright under the buttons, sideways between them. When it needs more
// room than there is, the keyboard gives it.
#ifdef MS_KEY_NAV
static const int KEY_TA_H = 58;   // the field of a message on a radio with keys: three lines
#endif
static void prompt_layout() {
  if (!k_kb) return;
  bool por = portrait();
  int ta_y = por ? 36 : KEYSZ(32, 28), ta_h = por ? 52 : 28, ky = k_ky;
  const lv_font_t* f = &ms_font_11;
  if (k_mode == 2) {
    int x = por ? 8 : 50, y = por ? 38 : 2, w = por ? DW - 16 : DW - 50 - 74;
    ta_h = lv_font_get_line_height(&ms_font_13) + 12;
    if (ta_h < 28) ta_h = 28;
    int room = por ? ky - 2 - ta_h - 4 - y : 28;
    lv_point_t sz;
    f = &ms_font_13;
    lv_text_get_size(&sz, k_title, f, 0, 0, w, LV_TEXT_FLAG_NONE);
    if (sz.y > room) { f = &ms_font_11; lv_text_get_size(&sz, k_title, f, 0, 0, w, LV_TEXT_FLAG_NONE); }
    lv_label_set_long_mode(k_to, LV_LABEL_LONG_WRAP);
    lv_obj_set_size(k_to, w, LV_SIZE_CONTENT);
    lv_obj_set_pos(k_to, x, !por && sz.y < 28 ? 2 + (28 - sz.y) / 2 : y);
    lv_obj_set_style_text_color(k_to, C(C_TEXT), 0);
    ta_y = por ? y + sz.y + 4 : 2 + (sz.y > 28 ? sz.y : 28) + 2;
    if (ta_y + ta_h + 2 > ky) ky = ta_y + ta_h + 2;
  } else {
    lv_label_set_long_mode(k_to, LV_LABEL_LONG_DOT);
    lv_obj_set_height(k_to, LV_SIZE_CONTENT);
  }
  if (k_mode == 3) {   // one line, and the chips under it: sideways the keyboard gives them the room
    ta_h = lv_font_get_line_height(&ms_font_13) + 12;
    ky = ta_y + ta_h + 34;
  }
  if (k_qrow) lv_obj_set_y(k_qrow, ta_y + ta_h + 3);
  lv_obj_set_style_text_font(k_to, f, 0);
  lv_obj_set_pos(k_ta, 4, ta_y);
  lv_obj_set_height(k_ta, ta_h);
  lv_obj_set_height(k_kb, SH - ky);
  lv_obj_align(k_kb, LV_ALIGN_BOTTOM_MID, 0, 0);
#ifdef MS_KEY_NAV
  if (k_mode == 0) lv_obj_set_height(k_ta, KEY_TA_H);
#endif
}

static void compose_open(lv_event_t* e) {
  (void)e;
  if (k_mode == 1) lv_label_set_text_fmt(k_to, "%s%s%s", k_title, k_note[0] ? "\n" : "", k_note);
  else if (k_mode == 2) lv_label_set_text(k_to, k_title);
  else if (!clock_set()) lv_label_set_text_fmt(k_to, "To %s\n" LV_SYMBOL_WARNING " Clock not set: wrong send time", k_toname);
  else lv_label_set_text_fmt(k_to, "To %s", k_toname);
  bool clk_warn = (k_mode == 0 && !clock_set()) || (k_mode == 1 && k_note[0]);   // the message would carry a 1970/2024 time stamp
  lv_obj_set_style_text_color(k_to, C(k_mode == 1 && k_note_err ? C_DANGER : (clk_warn && k_mode == 0 ? C_BEACON : C_MUTED)), 0);
  lv_obj_set_pos(k_to, 50, portrait() ? (clk_warn ? 3 : 10) : (clk_warn ? 2 : KEYSZ(9, 6)));
  // a password is hidden while typed (the eye shows it); the last key shows for a moment
  lv_textarea_set_password_mode(k_ta, k_mode == 1 && !k_reveal);
  if (k_eye) {
    if (k_mode == 1) lv_obj_remove_flag(k_eye, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(k_eye, LV_OBJ_FLAG_HIDDEN);
    if (lv_obj_get_child(k_eye, 0)) lv_label_set_text(lv_obj_get_child(k_eye, 0), k_reveal ? LV_SYMBOL_EYE_CLOSE : LV_SYMBOL_EYE_OPEN);
  }
  int to_w = DW - 50 - (k_mode == 1 || !portrait() ? 116 : 72);
  if (k_mode == 0 && k_left) {   // room for the bytes-left count between the recipient and the buttons
    to_w -= 30;
    lv_obj_set_pos(k_left, 50 + to_w + 2, portrait() ? 11 : KEYSZ(9, 6));
  }
  lv_obj_set_width(k_to, to_w);
  lv_textarea_set_one_line(k_ta, k_mode != 0);   // a message takes new lines; a password or name is one line
  if (k_qrow) lv_obj_clean(k_qrow);
  if (k_kb) {
    lv_keyboard_set_map(k_kb, LV_KEYBOARD_MODE_TEXT_LOWER, k_mode == 0 ? KM_LOWER_M : KM_LOWER, k_mode == 0 ? KC_ROWS_M : KC_ROWS);
    lv_keyboard_set_map(k_kb, LV_KEYBOARD_MODE_TEXT_UPPER, k_mode == 0 ? KM_UPPER_M : KM_UPPER, k_mode == 0 ? KC_ROWS_M : KC_ROWS);
    pad_done(); pad_case_own = false; k_space_at = -1;
    kb_mode(k_mode == 0 && kb_t9 ? LV_KEYBOARD_MODE_USER_1 : k_mode == 2 && k_digits ? LV_KEYBOARD_MODE_SPECIAL : LV_KEYBOARD_MODE_TEXT_LOWER);
  }
  if (k_wrow) lv_obj_add_flag(k_wrow, LV_OBJ_FLAG_HIDDEN);
  lv_obj_remove_flag(k_to, LV_OBJ_FLAG_HIDDEN);
  prompt_layout();
  lv_textarea_set_placeholder_text(k_ta, k_mode == 1 ? "Password" : (k_mode == 3 ? "Command" : k_mode == 2 ? "" : "Message"));
  quick_panel_show(false);
#ifdef MS_BOARD_TDECK
  sym_show(k_mode != 0);
  if (k_mode != 0) lv_obj_add_flag(k_symb, LV_OBJ_FLAG_HIDDEN); else lv_obj_remove_flag(k_symb, LV_OBJ_FLAG_HIDDEN);
#endif
  compose_bytes_update();
  if (k_mode == 3) command_help();
  if (k_qrow) { if (k_mode != 3 && (k_mode != 0 || !portrait())) lv_obj_add_flag(k_qrow, LV_OBJ_FLAG_HIDDEN); else lv_obj_remove_flag(k_qrow, LV_OBJ_FLAG_HIDDEN); }
  if (k_qbtn) { if (k_mode != 0) lv_obj_add_flag(k_qbtn, LV_OBJ_FLAG_HIDDEN); else lv_obj_remove_flag(k_qbtn, LV_OBJ_FLAG_HIDDEN); }
  if (k_mode == 0) quick_fill();
  lv_obj_t* sendb = k_send;
  if (sendb && lv_obj_get_child(sendb, 0)) lv_label_set_text(lv_obj_get_child(sendb, 0), k_mode == 0 || k_mode == 3 ? "Send" : (k_mode == 1 ? "Join" : "OK"));
  lv_obj_remove_flag(k_overlay, LV_OBJ_FLAG_HIDDEN);
  lv_obj_move_foreground(k_overlay);
  cursor_blink(true);
  auto_shift();
  if (k_mode == 0) { pad_case_show(); words_update(); }
}

// ------------------------------------------------------------------ dialogs
// Safety (0.4 Phase 7): a dialog ignores taps for DIALOG_LOCK_MS after it opens, so a tap meant for the screen under it
// (the dialog popped up just as the finger came down) cannot answer it; the safe answer is always on the left.
static uint32_t dlg_opened = 0;
static void dialog_opened() { dlg_opened = millis(); }
bool dialog_locked() { return dlg_opened && millis() - dlg_opened < DIALOG_LOCK_MS; }

static lv_obj_t* yn_ov = nullptr; static void (*yn_cb)(bool, void*) = nullptr; static void* yn_ud = nullptr; static uint32_t yn_until = 0;
static void yn_close(bool yes) {
  if (yn_ov) { lv_obj_delete(yn_ov); yn_ov = nullptr; }
  yn_until = 0;
  void (*cb)(bool, void*) = yn_cb; void* ud = yn_ud; yn_cb = nullptr;
  if (cb) cb(yes, ud);
}
static void yn_btn(lv_event_t* e) { if (dialog_locked()) return; yn_close(lv_event_get_user_data(e) != nullptr); }
void askYesNo(const char* title, const char* text, const char* yes, const char* no, void (*cb)(bool, void*), void* ud, uint32_t timeout_ms) {
  if (yn_ov) yn_close(false);
  wake();
  yn_cb = cb; yn_ud = ud; yn_until = timeout_ms ? millis() + timeout_ms : 0;
  dialog_opened();
  yn_ov = box(lv_layer_top(), DW, SH, NONE);
  lv_obj_set_style_bg_color(yn_ov, lv_color_black(), 0); lv_obj_set_style_bg_opa(yn_ov, LV_OPA_70, 0);
  lv_obj_add_flag(yn_ov, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_t* c = box(yn_ov, SW - 40, LV_SIZE_CONTENT, C_SURF_HI, 12);
  lv_obj_center(c);
  lv_obj_set_style_pad_all(c, 12, 0);
  flex(c, LV_FLEX_FLOW_COLUMN, 8, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  label(c, &ms_font_15b, C_TEXT, title);
  lv_obj_t* t = label(c, &ms_font_13, C_MUTED, text);
  lv_obj_set_width(t, SW - 64); lv_label_set_long_mode(t, LV_LABEL_LONG_WRAP);
  lv_obj_t* row = box(c, SW - 64, KEYSZ(38, 28), NONE);
  int bw = (SW - 72) / 2;
  lv_obj_t* nb = button(row, bw, KEYSZ(36, 26), C_SURF_HST, C_TEXT, no, yn_btn, nullptr);   // the safe answer: left
  lv_obj_align(nb, LV_ALIGN_LEFT_MID, 0, 0);
  lv_obj_t* yb = button(row, bw, KEYSZ(36, 26), C_ACCENT, C_ON_ACCENT, yes, yn_btn, (void*)1);
  lv_obj_align(yb, LV_ALIGN_RIGHT_MID, 0, 0);
}

// A full-screen list to pick one row (title, rows, current row highlighted). cb(index) or cb(-1) on Back.
static lv_obj_t* pk_ov = nullptr; static void (*pk_cb)(int) = nullptr;
#ifdef MS_KEY_NAV
static lv_obj_t* pk_now = nullptr;   // the row that is set now: the outline starts there
lv_obj_t* pick_current() { return pk_ov ? pk_now : nullptr; }
#endif
static void pick_close(int idx) {
  if (pk_ov) { lv_obj_delete(pk_ov); pk_ov = nullptr; }
  void (*cb)(int) = pk_cb; pk_cb = nullptr;
  if (cb) cb(idx);
}
void pickList(const char* title, const char* const* rows, int n, int current, void (*cb)(int)) {
  if (pk_ov) pick_close(-1);
  wake();
  pk_cb = cb;
  dialog_opened();
  pk_ov = box(lv_layer_top(), DW, SH, C_BG);
  lv_obj_add_flag(pk_ov, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_t* hb = button(pk_ov, KEYSZ(44, 32), KEYSZ(30, 24), C_SURF_HI, C_TEXT, LV_SYMBOL_LEFT, [](lv_event_t*) { if (!dialog_locked()) pick_close(-1); }, nullptr);
  lv_obj_set_pos(hb, 4, 3);
  lv_obj_t* t = label(pk_ov, &ms_font_15b, C_TEXT, title);
  lv_obj_set_width(t, DW - 60); lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
  lv_obj_set_pos(t, KEYSZ(54, 44), KEYSZ(8, 6));
  lv_obj_t* list = scroll_list(pk_ov, DW, SH - KEYSZ(38, 30));
  lv_obj_set_pos(list, 0, KEYSZ(38, 30));
  lv_obj_set_style_pad_all(list, 6, 0);
  lv_obj_set_style_pad_row(list, 4, 0);
#ifdef MS_KEY_NAV
  pk_now = nullptr;
#endif
  for (int i = 0; i < n; i++) {
    lv_obj_t* r = card(list, DW - 12, KEYSZ(38, 28));
    pressable(r);
#ifdef MS_KEY_NAV
    if (i == current || !i) pk_now = r;
#endif
    lv_obj_add_event_cb(r, [](lv_event_t* e) { if (!dialog_locked()) pick_close((int)(intptr_t)lv_event_get_user_data(e)); }, LV_EVENT_CLICKED, (void*)(intptr_t)i);
    lv_obj_t* l = label(r, &ms_font_13, i == current ? C_ACCENT : C_TEXT, i == current ? (String(LV_SYMBOL_OK "  ") + rows[i]).c_str() : rows[i]);
    lv_obj_set_width(l, DW - 32); lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_align(l, LV_ALIGN_LEFT_MID, 10, 0);
  }
  corner_reach(pk_ov, hb);
#ifdef MS_KEY_NAV
  lv_obj_update_layout(pk_ov);
  if (pk_now) lv_obj_scroll_to_view(pk_now, LV_ANIM_OFF);
#endif
}

// Hold to confirm (0.4 Phase 7): for actions that destroy something (delete a chat, remove a contact, forget a network,
// restart a repeater...). Cancel on the left; on the right a button that must be held for HOLD_MS while a bar fills
// across it. Lifting early empties the bar and nothing happens. Like the yes/no dialog it ignores the first 300 ms.
static lv_obj_t *hd_ov = nullptr, *hd_fill = nullptr, *hd_btn = nullptr;
static void (*hd_cb)(void*) = nullptr; static void* hd_ud = nullptr;
static bool hd_firing = false;
static void hold_close() {
  if (hd_fill) lv_anim_delete(hd_fill, nullptr);
  if (hd_ov) { lv_obj_delete(hd_ov); hd_ov = nullptr; }
  hd_fill = hd_btn = nullptr;
}
#ifdef MS_KEY_NAV
// Hold to confirm with keys: OK three times, each within 3 seconds of the last; the bar fills a third each time. An arrow,
// Back or a pause starts again.
static const int HOLD_PRESSES = 3; static const uint32_t HOLD_KEY_MS = 3000;
#ifdef MS_NO_TOUCH
#define HOLD_KEY_TEXT "Press OK"
#else
#define HOLD_KEY_TEXT "Hold, or click"   // a finger holds, the trackball clicks
#endif
static int hk_n = 0; static uint32_t hk_at = 0;
static void hold_key_text() {
  if (!hd_btn) return;
  char t[60]; int left = HOLD_PRESSES - hk_n;
  snprintf(t, sizeof(t), hk_n ? "%d more time%s" : HOLD_KEY_TEXT " %d time%s", left, left == 1 ? "" : "s");   // the title says what it does
  lv_label_set_text(lv_obj_get_child(hd_btn, 1), t);
  if (hd_fill) lv_obj_set_width(hd_fill, lv_obj_get_width(hd_btn) * hk_n / HOLD_PRESSES);
}
static void hold_fire(void*);
static void hold_key_reset() { if (hk_n && !hd_firing) { hk_n = 0; hold_key_text(); } }
static void hold_key_loop() { if (hk_n && (!hd_ov || focus_object() != hd_btn || millis() - hk_at > HOLD_KEY_MS)) hold_key_reset(); }
bool hold_key(lv_obj_t* o) {
  if (!hd_btn || o != hd_btn) return false;
  if (dialog_locked() || hd_firing) return true;
  hk_n++; hk_at = millis(); hold_key_text();
  if (hk_n >= HOLD_PRESSES) { hd_firing = true; hk_n = 0; lv_async_call(hold_fire, nullptr); }
  return true;
}
#endif
// The screen goes dark: an open list, question or hold-to-confirm closes unanswered, so the touch that lights it cannot answer.
static void questions_close() {
  if (yn_ov && !yn_until) yn_close(false);   // one with its own time limit (an app that asks) waits for that
  if (pk_ov) pick_close(-1);
  if (hd_ov && !hd_firing) { hd_cb = nullptr; hold_close(); }
}

static void hold_fire(void*) {   // async: never delete the dialog from inside its own animation
  hd_firing = false;
  void (*cb)(void*) = hd_cb; void* ud = hd_ud; hd_cb = nullptr;
  hold_close();
  if (cb) cb(ud);
}
static void hold_width(void* o, int32_t v) { lv_obj_set_width((lv_obj_t*)o, v); }
static void hold_done(lv_anim_t*) { if (!hd_firing) { hd_firing = true; lv_async_call(hold_fire, nullptr); } }
static void hold_btn_cb(lv_event_t* e) {
  lv_event_code_t code = lv_event_get_code(e);
  if (!hd_fill || hd_firing) return;
  if (code == LV_EVENT_PRESSED) {
    if (dialog_locked()) return;
    lv_anim_t a; lv_anim_init(&a);
    lv_anim_set_var(&a, hd_fill);
    lv_anim_set_exec_cb(&a, hold_width);
    lv_anim_set_values(&a, lv_obj_get_width(hd_fill), lv_obj_get_width(hd_btn));
    lv_anim_set_duration(&a, HOLD_MS);
    lv_anim_set_completed_cb(&a, hold_done);
    lv_anim_start(&a);
  } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
    lv_anim_delete(hd_fill, nullptr);
    lv_obj_set_width(hd_fill, 0);
  }
}
void askHold(const char* title, const char* text, const char* action, void (*cb)(void* ud), void* ud) {
  if (hd_ov) { hd_cb = nullptr; hold_close(); }
  if (yn_ov) yn_close(false);
  wake();
  hd_cb = cb; hd_ud = ud; hd_firing = false;
  dialog_opened();
  hd_ov = box(lv_layer_top(), DW, SH, NONE);
  lv_obj_set_style_bg_color(hd_ov, lv_color_black(), 0); lv_obj_set_style_bg_opa(hd_ov, LV_OPA_70, 0);
  lv_obj_add_flag(hd_ov, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_t* c = box(hd_ov, SW - 40, LV_SIZE_CONTENT, C_SURF_HI, 12);
  lv_obj_center(c);
  lv_obj_set_style_pad_all(c, 12, 0);
  lv_obj_set_style_border_color(c, C(C_DANGER), 0);
  lv_obj_set_style_border_width(c, BORDER_W, 0);
  flex(c, LV_FLEX_FLOW_COLUMN, 8, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  label(c, &ms_font_15b, C_TEXT, title);
  lv_obj_t* t = label(c, &ms_font_13, C_MUTED, text);
  lv_obj_set_width(t, SW - 64); lv_label_set_long_mode(t, LV_LABEL_LONG_WRAP);
  int bh = KEYSZ(portrait() ? 46 : 38, 2 * lv_font_get_line_height(&ms_font_13) + 2);   // portrait buttons are narrow: the label takes two lines
  lv_obj_t* row = box(c, SW - 64, bh + 2, NONE);
  int bw = (SW - 72) / 2;
  lv_obj_t* nb = button(row, bw, bh, C_SURF_HST, C_TEXT, "Cancel", [](lv_event_t*) { if (!dialog_locked() && !hd_firing) { hd_cb = nullptr; hold_close(); } }, nullptr);
  lv_obj_align(nb, LV_ALIGN_LEFT_MID, 0, 0);
  hd_btn = box(row, bw, bh, C_SURF_HST, 7);
  lv_obj_align(hd_btn, LV_ALIGN_RIGHT_MID, 0, 0);
  lv_obj_add_flag(hd_btn, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_ext_click_area(hd_btn, 4);
  lv_obj_set_style_border_color(hd_btn, C(C_DANGER), 0);
  lv_obj_set_style_border_width(hd_btn, 2, 0);
  lv_obj_set_style_clip_corner(hd_btn, true, 0);
  hd_fill = box(hd_btn, 0, LV_PCT(100), C_DANGER);
  lv_obj_set_style_bg_opa(hd_fill, LV_OPA_50, 0);
  lv_obj_align(hd_fill, LV_ALIGN_LEFT_MID, 0, 0);
#ifdef MS_KEY_NAV
  char lb[40]; hk_n = 0; (void)action;
  snprintf(lb, sizeof(lb), HOLD_KEY_TEXT " %d times", HOLD_PRESSES);
#else
  char lb[40]; snprintf(lb, sizeof(lb), "Hold to %s", action ? action : "confirm");
#endif
  lv_obj_t* l = label(hd_btn, &ms_font_13, C_TEXT, lb);
  lv_obj_set_width(l, bw - 8); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_center(l);
  lv_obj_add_event_cb(hd_btn, hold_btn_cb, LV_EVENT_PRESSED, nullptr);
  lv_obj_add_event_cb(hd_btn, hold_btn_cb, LV_EVENT_RELEASED, nullptr);
  lv_obj_add_event_cb(hd_btn, hold_btn_cb, LV_EVENT_PRESS_LOST, nullptr);
}
bool hold_open() { return hd_ov != nullptr; }
// console / test: "hold" shows a test dialog; "hold confirm" fires the open one as if held (the integrator's scripts)
bool hold_console(const char* arg) {
  if (arg && strcmp(arg, "confirm") == 0) {
    if (!hd_ov) { Serial.println("ERR no hold dialog open"); return true; }
    hd_firing = true; lv_async_call(hold_fire, nullptr); Serial.println("OK confirmed"); return true;
  }
  if (arg && strcmp(arg, "cancel") == 0) { hd_cb = nullptr; hold_close(); Serial.println("OK cancelled"); return true; }
  askHold("Test", "Hold the right button for one second. Nothing is deleted: this is a test.", "test",
          [](void*) { toast("Hold to confirm", "Held for one second: the action would run now", -1); Serial.println("HOLD fired"); }, nullptr);
  Serial.println("OK hold dialog open");
  return true;
}

void compose_open_with(const char* to_name, const char* initial) {
  k_mode = 0; k_for_chat = true;
  strncpy(k_toname, to_name ? to_name : "", sizeof(k_toname) - 1);
  lv_textarea_set_text(k_ta, initial ? initial : "");
  compose_open(nullptr);
}

void compose_open_for_thread(const char* to_name) {
  k_mode = 0; k_for_chat = true;
  strncpy(k_toname, to_name ? to_name : "", sizeof(k_toname) - 1);
  lv_textarea_set_text(k_ta, thread_draft());   // this chat's draft, never another chat's
  compose_open(nullptr);
}

void promptPassword(const char* title, const char* note, bool note_is_error, const char* initial, void (*done)(const char* text)) {
  k_mode = 1; k_for_chat = false;
  strncpy(k_title, title ? title : "", sizeof(k_title) - 1); k_title[sizeof(k_title) - 1] = 0;
  strlcpy(k_note, note ? note : "", sizeof(k_note));
  k_note_err = note_is_error; k_reveal = false;
  k_done = done;
  lv_textarea_set_text(k_ta, initial ? initial : "");
  compose_open(nullptr);
}

void promptText(const char* title, const char* initial, void (*done)(const char* text), bool digits) {
  k_digits = digits;
  k_mode = 2; k_for_chat = false;
  strncpy(k_title, title ? title : "", sizeof(k_title) - 1); k_title[sizeof(k_title) - 1] = 0;
  k_done = done;
  lv_textarea_set_text(k_ta, initial ? initial : "");
  compose_open(nullptr);
}

void promptCommand(const char* to_name, uint8_t type, const char* initial, void (*done)(const char* text)) {
  k_mode = 3; k_for_chat = false; k_node = type;
  strlcpy(k_toname, to_name ? to_name : "", sizeof(k_toname));
  k_done = done;
  lv_textarea_set_text(k_ta, initial ? initial : "");
  compose_open(nullptr);
}

// ---- key picking on the screen keyboard (MSKeySnap): nearest key, decided on lift
static const int KB_SNAP_MAX = 14;   // px: a lift further than this from every key types nothing
static int kb_lx = -1, kb_ly = -1;   // where the finger is (UI frame)
static uint32_t kb_snaps = 0, kb_lifts = 0;   // console "kbsnap": touches that landed off a key, keys typed on lift
static int kb_key_at(int x, int y) {
  if (!k_kb) return -1;
  lv_buttonmatrix_t* bm = (lv_buttonmatrix_t*)k_kb;
  if (!bm->button_areas || !bm->ctrl_bits || bm->btn_cnt == 0) return -1;
  lv_area_t oc; lv_obj_get_coords(k_kb, &oc);
  auto rect_of = [&](int i, MSKeySnap::Rect& r) {
    if (bm->ctrl_bits[i] & (LV_BUTTONMATRIX_CTRL_HIDDEN | LV_BUTTONMATRIX_CTRL_DISABLED)) return false;
    const lv_area_t& a = bm->button_areas[i];   // relative to the keyboard's top-left corner
    r.x1 = oc.x1 + a.x1; r.y1 = oc.y1 + a.y1; r.x2 = oc.x1 + a.x2; r.y2 = oc.y1 + a.y2;
    return true;
  };
  int id = MSKeySnap::snap_key((int)bm->btn_cnt, rect_of, x, y, KB_SNAP_MAX);
#ifdef MS_TOUCH_SHARES_LCD_RESET
  // V4-R8: between two letters of a message, the one the word goes on with (MSKeySnap.h). Off with Word suggestions.
  auto letter = [&](int i) { const char* t = lv_buttonmatrix_get_button_text(k_kb, i); return t && t[0] && !t[1] && MSPredict::digitOf(t[0]) ? (t[0] | 32) - 'a' : -1; };
  if (id >= 0 && reach_mode && k_mode == 0 && word_row_on && letter(id) >= 0) {
    static MSPredict::Word asked = "?"; static float p[26]; static bool known = false;
    MSPredict::Word w;
    const char* t = lv_textarea_get_text(k_ta); int at = cursor_byte(t);
    bool start = !word_here(w);
    if (start && (word_char(t[at]) || (at > 0 && t[at - 1] != ' ' && t[at - 1] != '\n'))) return id;   // inside a word, or after a number
    if (strcmp(w, asked) != 0) { strcpy(asked, w); known = MSPredict::nextLetters(w, p); }
    if (known) id = MSKeySnap::likely_key((int)bm->btn_cnt, rect_of, [&](int i) { int l = letter(i); return l < 0 ? -1.0f : p[l]; }, id, x, y);
  }
#endif
  return id;
}
static void kb_select(int id) {
  if (id < 0) return;
  if ((uint32_t)id != lv_buttonmatrix_get_selected_button(k_kb)) lv_buttonmatrix_set_selected_button(k_kb, (uint32_t)id);
}
// PRESSED / PRESSING run after LVGL's own handler (which drops the key when the finger leaves it): put the nearest key
// back under the finger, so the highlight and popover follow it. RELEASED runs BEFORE LVGL's handler (LV_EVENT_PREPROCESS):
// the key under the finger now is selected, and LVGL then types it (every key is CLICK_TRIG: typed on release).
static void kb_touch_cb(lv_event_t* e) {
  lv_event_code_t code = lv_event_get_code(e);
  lv_indev_t* in = lv_indev_active();
  if (code == LV_EVENT_PRESSED || code == LV_EVENT_PRESSING) {
    if (!in) return;
    lv_point_t p; lv_indev_get_point(in, &p);
    kb_lx = p.x; kb_ly = p.y;
    if (code == LV_EVENT_PRESSED) kb_down_ms = millis();
    uint32_t before = lv_buttonmatrix_get_selected_button(k_kb);
    int id = kb_key_at(p.x, p.y);
    if (code == LV_EVENT_PRESSED && id >= 0 && before == LV_BUTTONMATRIX_BUTTON_NONE) kb_snaps++;
    kb_select(id);
  } else if (code == LV_EVENT_RELEASED) {
    int id = kb_lx >= 0 ? kb_key_at(kb_lx, kb_ly) : -1;
    if (id >= 0) { kb_select(id); kb_lifts++; }
    else if (lv_buttonmatrix_get_selected_button(k_kb) != LV_BUTTONMATRIX_BUTTON_NONE) {
      lv_buttonmatrix_set_selected_button(k_kb, LV_BUTTONMATRIX_BUTTON_NONE);   // lifted well off the keys: nothing typed
    }
    kb_lx = kb_ly = -1;
  } else if (code == LV_EVENT_PRESS_LOST) {
    kb_lx = kb_ly = -1;
  }
}

// Compose: the same parts in both orientations (Andy, 2026-11-28: "it needs to work in port or landscape mode").
// Portrait: top bar (close, recipient, Send), a 52 px text field, a row of quick-message chips ("All" opens the grouped
// list over the keyboard), then a full QWERTY keyboard with keys about 24 x 46 px.
// Landscape (0.4 Phase 7): the keyboard gets every pixel it can, so each of its 4 rows is at least 40 px tall (about
// 30 x 41 px keys): one thin top bar (close, recipient, quick messages, Send) and a one-line text field. The chip row
// does not fit there; the quick-message button opens the same grouped list over the keyboard.
// The whole panel (DW), the tab rail included: before 2.4.7 the page behind showed in a strip on the right.
static void build_compose() {
  k_overlay = box(scr, DW, SH, C_BG);
  lv_obj_add_flag(k_overlay, LV_OBJ_FLAG_HIDDEN);
  lv_obj_add_flag(k_overlay, LV_OBJ_FLAG_CLICKABLE);
  k_kb = nullptr; k_qrow = nullptr; k_wrow = nullptr; k_qpanel = nullptr; k_send = nullptr; k_qbtn = nullptr; k_eye = nullptr;
  bool por = portrait();
  int bar_h = por ? 30 : KEYSZ(28, 24);

  // top bar: close, recipient, (landscape: quick messages), send
  lv_obj_t* close = button(k_overlay, 40, bar_h, C_SURF_HI, C_TEXT, LV_SYMBOL_CLOSE, compose_cancel_cb, nullptr);
  lv_obj_set_pos(close, 4, por ? 3 : 2);
  reach_later(k_overlay, close);
  k_to = label(k_overlay, &ms_font_11, C_MUTED, "To");
  lv_obj_set_pos(k_to, 50, KEYSZ(10, 6));
  lv_obj_set_width(k_to, DW - 50 - (por ? 72 : 116));
  lv_label_set_long_mode(k_to, LV_LABEL_LONG_DOT);
  k_send = button(k_overlay, 64, bar_h, C_ACCENT, C_ON_ACCENT, "Send", compose_send_cb, nullptr);
  lv_obj_set_pos(k_send, DW - 68, por ? 3 : 2);
  k_left = label(k_overlay, &ms_font_11, C_MUTED, "");
  lv_obj_set_width(k_left, 26);
  lv_obj_set_style_text_align(k_left, LV_TEXT_ALIGN_RIGHT, 0);
  lv_obj_add_flag(k_left, LV_OBJ_FLAG_HIDDEN);
  if (!por) {
    k_qbtn = button(k_overlay, 40, bar_h, C_ACCENT_CT, C_ON_ACCENT_CT, LV_SYMBOL_LIST, quick_more_cb, nullptr);
    lv_obj_set_pos(k_qbtn, DW - 112, 2);
  }
  // password prompt: show / hide what is typed
  k_eye = button(k_overlay, 44, bar_h, C_SURF_HI, C_TEXT, LV_SYMBOL_EYE_OPEN,
                 [](lv_event_t*) { k_reveal = !k_reveal; lv_textarea_set_password_mode(k_ta, k_mode == 1 && !k_reveal);
                                   lv_label_set_text(lv_obj_get_child(k_eye, 0), k_reveal ? LV_SYMBOL_EYE_CLOSE : LV_SYMBOL_EYE_OPEN); }, nullptr);
  lv_obj_set_pos(k_eye, DW - 116, por ? 3 : 2);
  lv_obj_add_flag(k_eye, LV_OBJ_FLAG_HIDDEN);

  int ta_y = por ? 36 : KEYSZ(32, 28), ta_h = por ? 52 : 28;
  k_ta = lv_textarea_create(k_overlay);
  lv_obj_set_pos(k_ta, 4, ta_y);
  lv_obj_set_size(k_ta, DW - 8, ta_h);
  lv_textarea_set_one_line(k_ta, k_mode != 0);
  lv_textarea_set_max_length(k_ta, 160);   // characters; the byte limit is kept by compose_bytes_update
  lv_obj_add_event_cb(k_ta, ta_changed_cb, LV_EVENT_VALUE_CHANGED, nullptr);
  lv_obj_add_event_cb(k_ta, ta_tapped_cb, LV_EVENT_CLICKED, nullptr);
  lv_textarea_set_placeholder_text(k_ta, "Message");
  lv_obj_set_style_text_font(k_ta, &ms_font_13, 0);
  lv_obj_set_style_bg_color(k_ta, C(C_SURF_HI), 0);
  lv_obj_set_style_text_color(k_ta, C(C_TEXT), 0);
  lv_obj_set_style_border_color(k_ta, C(C_ACCENT), 0);
  lv_obj_set_style_border_width(k_ta, BORDER_W, 0);
  lv_obj_set_style_pad_all(k_ta, por ? 5 : 4, 0);
  for (lv_state_t st : { LV_STATE_DEFAULT, LV_STATE_FOCUSED }) {   // the cursor: a bar before the next letter
    const lv_style_selector_t cur = (lv_style_selector_t)LV_PART_CURSOR | st;
    lv_obj_set_style_border_side(k_ta, LV_BORDER_SIDE_LEFT, cur);
    lv_obj_set_style_border_width(k_ta, 2, cur);
    lv_obj_set_style_border_color(k_ta, C(C_ACCENT), cur);
    lv_obj_set_style_pad_left(k_ta, 0, cur);
    lv_obj_set_style_anim_duration(k_ta, 0, cur);
  }

  int ky;
  // chips above the keyboard: quick messages (upright only: one tap adds the phrase, hold sends it), or what fits a command
  int qy = ta_y + ta_h + 3;
  k_qrow = box(k_overlay, DW, 30, NONE);
  lv_obj_set_pos(k_qrow, 0, qy);
  lv_obj_add_flag(k_qrow, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(k_qrow, LV_DIR_HOR);
  lv_obj_set_scrollbar_mode(k_qrow, LV_SCROLLBAR_MODE_OFF);
  flex(k_qrow, LV_FLEX_FLOW_ROW, 5, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_hor(k_qrow, 4, 0);
  // the words that fit what is typed; made once, a key only changes their text
  k_wrow = box(k_overlay, por ? DW : DW - 48 - 72, por ? 30 : bar_h, NONE);
  lv_obj_set_pos(k_wrow, por ? 0 : 48, por ? qy : 2);
  lv_obj_add_flag(k_wrow, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(k_wrow, LV_DIR_HOR);
  lv_obj_set_scrollbar_mode(k_wrow, LV_SCROLLBAR_MODE_OFF);
  flex(k_wrow, LV_FLEX_FLOW_ROW, 4, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER);
  if (por) {
    lv_obj_set_style_pad_hor(k_wrow, 4, 0);
    k_wlist = button(k_wrow, 34, 28, C_SURF_HI, C_TEXT, LV_SYMBOL_LIST, quick_more_cb, nullptr);
  } else k_wlist = nullptr;
  for (int i = -1; i < 6; i++) {
    lv_obj_t* b = button(k_wrow, LV_SIZE_CONTENT, KEYSZ(28, 24), C_SURF_HST, C_TEXT, i < 0 ? "Spell" : "", word_cb, (void*)(intptr_t)i);
    lv_obj_set_style_min_width(b, 52, 0);
    lv_obj_set_style_pad_hor(b, 9, 0);
    if (i < 0) k_wspell = b; else k_wbtn[i] = b;
  }
  lv_obj_add_flag(k_wrow, LV_OBJ_FLAG_HIDDEN);
  if (por) {
    ky = qy + 30 + 2;
  } else {
    ky = ta_y + ta_h + 2;   // 62: 178 px of keyboard, 41 px rows
  }

  k_ky = ky;
  k_kb = lv_keyboard_create(k_overlay);
  lv_obj_set_size(k_kb, DW, SH - ky);
  lv_obj_align(k_kb, LV_ALIGN_BOTTOM_MID, 0, 0);
  lv_keyboard_set_map(k_kb, LV_KEYBOARD_MODE_TEXT_LOWER, KM_LOWER, KC_ROWS);
  lv_keyboard_set_map(k_kb, LV_KEYBOARD_MODE_TEXT_UPPER, KM_UPPER, KC_ROWS);
  lv_keyboard_set_map(k_kb, LV_KEYBOARD_MODE_SPECIAL, KM_SPECIAL, KC_ROWS);
  lv_keyboard_set_map(k_kb, LV_KEYBOARD_MODE_USER_1, KM_PAD_LOW, KC_PAD);
  lv_keyboard_set_map(k_kb, LV_KEYBOARD_MODE_USER_2, KM_PAD_FIRST, KC_PAD);
  lv_keyboard_set_map(k_kb, LV_KEYBOARD_MODE_USER_3, KM_PAD_ALL, KC_PAD);
  lv_keyboard_set_mode(k_kb, LV_KEYBOARD_MODE_TEXT_LOWER);
  lv_keyboard_set_popovers(k_kb, true);
  lv_keyboard_set_textarea(k_kb, k_ta);
  lv_obj_set_style_bg_color(k_kb, C(C_SURF), 0);
  lv_obj_set_style_pad_all(k_kb, por ? 1 : 2, 0);
  lv_obj_set_style_pad_gap(k_kb, por ? 2 : 3, 0);
  lv_obj_set_style_text_font(k_kb, por ? &ms_font_13 : &ms_font_15b, LV_PART_ITEMS);
  lv_obj_set_style_bg_color(k_kb, C(C_SURF_HST), LV_PART_ITEMS);
  lv_obj_set_style_bg_color(k_kb, C(C_ACCENT), LV_PART_ITEMS | LV_STATE_PRESSED);
  lv_obj_set_style_text_color(k_kb, C(C_TEXT), LV_PART_ITEMS);
  lv_obj_set_style_text_color(k_kb, C(C_ON_ACCENT), LV_PART_ITEMS | LV_STATE_PRESSED);
  lv_obj_set_style_bg_color(k_kb, C(C_SURF_HI), LV_PART_ITEMS | LV_STATE_CHECKED);
  lv_obj_set_style_text_color(k_kb, C(C_MUTED), LV_PART_ITEMS | LV_STATE_CHECKED);
  // High contrast: every key outlined; other themes: flat keys
  lv_obj_set_style_border_width(k_kb, BORDER_W > 1 ? 1 : 0, LV_PART_ITEMS);
  lv_obj_set_style_border_color(k_kb, C(C_OUTLINE_V), LV_PART_ITEMS);
  lv_obj_set_style_radius(k_kb, 5, LV_PART_ITEMS);
  lv_obj_set_style_shadow_width(k_kb, 0, LV_PART_ITEMS);
  lv_obj_set_style_text_align(k_kb, LV_TEXT_ALIGN_CENTER, LV_PART_ITEMS);
  lv_obj_add_event_cb(k_kb, kb_first_cb, (lv_event_code_t)(LV_EVENT_VALUE_CHANGED | LV_EVENT_PREPROCESS), nullptr);
  lv_obj_add_event_cb(k_kb, kb_cb, LV_EVENT_ALL, nullptr);
  lv_obj_add_event_cb(k_kb, kb_touch_cb, LV_EVENT_PRESSED, nullptr);
  lv_obj_add_event_cb(k_kb, kb_touch_cb, LV_EVENT_PRESSING, nullptr);
  lv_obj_add_event_cb(k_kb, kb_touch_cb, LV_EVENT_PRESS_LOST, nullptr);
  lv_obj_add_event_cb(k_kb, kb_touch_cb, (lv_event_code_t)(LV_EVENT_RELEASED | LV_EVENT_PREPROCESS), nullptr);
  kb_lx = kb_ly = -1;

  // the full quick-message list, over the keyboard
#ifdef MS_KEY_NAV
  // The radio has its own keys: none are drawn. A message gets a taller field, its words under it and the quick phrases
  // in the rest of the screen.
  lv_obj_add_flag(k_kb, LV_OBJ_FLAG_HIDDEN);
  if (k_qbtn) { lv_obj_delete(k_qbtn); k_qbtn = nullptr; }
  if (k_wlist) { lv_obj_delete(k_wlist); k_wlist = nullptr; }
#ifdef MS_BOARD_TDECK
  build_sym(bar_h);
#endif
  lv_obj_delete(k_wspell); k_wspell = nullptr;
  lv_obj_set_size(k_wrow, DW, 30); lv_obj_set_pos(k_wrow, 0, ta_y + KEY_TA_H + 3); lv_obj_set_style_pad_hor(k_wrow, 4, 0);
  ky = ta_y + KEY_TA_H + 36;
#endif
  k_qpanel = box(k_overlay, DW, SH - ky, C_BG);
  lv_obj_set_pos(k_qpanel, 0, ky);
  lv_obj_add_flag(k_qpanel, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_t* hint = label(k_qpanel, &ms_font_11, C_MUTED,
#ifdef MS_NO_TOUCH
                         "OK adds one. Menu key: send it now.");
#else
                         "Tap adds it. Hold sends it now.");
#endif
  lv_obj_set_pos(hint, 6, 2);
  lv_obj_t* list = box(k_qpanel, DW, SH - ky - 18, NONE);
  lv_obj_set_pos(list, 0, 18);
  lv_obj_add_flag(list, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(list, LV_DIR_VER);
  flex(list, LV_FLEX_FLOW_ROW_WRAP, 4, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  lv_obj_set_style_pad_all(list, 4, 0);
  lv_obj_add_flag(k_qpanel, LV_OBJ_FLAG_HIDDEN);
}

// console "kbsnap": the keyboard's key rows and the snap counters
bool kb_console(const char* arg) {
  if (!k_kb) { Serial.println("ERR no keyboard"); return true; }
  lv_buttonmatrix_t* bm = (lv_buttonmatrix_t*)k_kb;
  if (arg && *arg) {   // kbsnap X Y: which key a touch there types
    int x = -1, y = -1;
    if (sscanf(arg, "%d %d", &x, &y) == 2) {
      int id = kb_key_at(x, y);
      Serial.printf("KBSNAP %d,%d -> %d \"%s\"\n", x, y, id, id >= 0 ? lv_buttonmatrix_get_button_text(k_kb, id) : "");
      return true;
    }
  }
  lv_area_t oc; lv_obj_get_coords(k_kb, &oc);
  int rows = 0, last_y = -1000, min_h = 999;
  for (uint32_t i = 0; bm->button_areas && i < bm->btn_cnt; i++) {
    const lv_area_t& a = bm->button_areas[i];
    if (a.y1 != last_y) { rows++; last_y = a.y1; int h = a.y2 - a.y1 + 1; if (h < min_h) min_h = h; }
  }
  Serial.printf("KBSNAP keyboard %dx%d at y=%d, %d keys in %d rows, smallest row %d px; touches snapped=%lu typed on lift=%lu\n",
                (int)lv_obj_get_width(k_kb), (int)lv_obj_get_height(k_kb), (int)oc.y1, (int)bm->btn_cnt, rows, min_h,
                (unsigned long)kb_snaps, (unsigned long)kb_lifts);
  return true;
}

// ------------------------------------------------------------------ more (device and settings) and info
// v2: the More tab is gone. Its items moved to the Quick panel (MSUIQuick.cpp: Bluetooth, brightness, screen off,
// rotation, Wi-Fi) and Settings (Device info, Wi-Fi, Updates).

// Device info: a dense two-column table in groups, what people check first on top: Radio (name, key, frequency and
// modulation, TX power, airtime, noise), Connections (Bluetooth and its PIN, phone app, Wi-Fi and IP, web page,
// MeshSonar uplink and account, drive driver key), Device (board, firmware, MeshCore, battery, uptime, memory, storage,
// SD card, touch, motion sensor, rotation), Contacts and messages. Cells are made once; refresh changes their text.
enum { I_NAME, I_KEY, I_FREQ, I_MOD, I_TX, I_AIR, I_NOISE, I_LAST,
       I_BLE, I_APP, I_WIFI, I_IP, I_WEB, I_UPLINK, I_OWNER, I_DRIVEKEY,
       I_BOARD, I_FEM, I_FW, I_CORE, I_BATT, I_UP, I_RAM, I_PSRAM, I_FLASH, I_SD, I_TOUCH, I_IMU, I_ROT, I_TEMP, I_RESTART, I_LOOP,
       I_CONTACTS, I_MSGS, I_UNREAD, I_HEARD1H, I_COUNT };
static lv_obj_t* i_v[I_COUNT];

// one button that shows or hides what is under it (Device info, Sharing): "> Technical" / "v Technical"
static void fold_cb(lv_event_t* e) {
  lv_obj_t* b = (lv_obj_t*)lv_event_get_target(e); lv_obj_t* in = (lv_obj_t*)lv_event_get_user_data(e);
  bool open = lv_obj_has_flag(in, LV_OBJ_FLAG_HIDDEN);
  if (open) lv_obj_remove_flag(in, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(in, LV_OBJ_FLAG_HIDDEN);
  lv_obj_t* l = lv_obj_get_child(b, 0);
  char t[48]; snprintf(t, sizeof(t), "%s%s", open ? LV_SYMBOL_DOWN : LV_SYMBOL_RIGHT, lv_label_get_text(l) + strlen(LV_SYMBOL_RIGHT));
  lv_label_set_text(l, t);
}
static lv_obj_t* fold(lv_obj_t* body, int w, const char* closed_text, int gap) {
  lv_obj_t* b = button(body, w, KEYSZ(34, 26), C_SURF_HI, C_TEXT, closed_text, nullptr, nullptr);
  lv_obj_t* in = box(body, w, LV_SIZE_CONTENT, NONE);
  flex(in, LV_FLEX_FLOW_COLUMN, gap, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  lv_obj_add_flag(in, LV_OBJ_FLAG_HIDDEN);
  lv_obj_add_event_cb(b, fold_cb, LV_EVENT_CLICKED, in);
  return in;
}

static void info_back(lv_event_t* e) { (void)e; nav_back(); }

static void build_info() {
  lv_obj_t* p = pages[P_INFO] = make_page(true);
  lv_obj_t* sub = nullptr;
  header(p, "Device info", info_back, nullptr, nullptr, &sub);
  lv_label_set_text(sub,  MS_FW_VERSION " · MeshCore " MS_CORE_VERSION);
  lv_obj_set_width(sub, SW - 56); lv_label_set_long_mode(sub, LV_LABEL_LONG_DOT);
  lv_obj_t* body = scroll_list(p, SW, FH() - 34);
  lv_obj_set_pos(body, 0, 34);
  lv_obj_set_style_pad_all(body, 6, 0);
  lv_obj_set_style_pad_row(body, 4, 0);
  int iw = SW - 12;
  lv_obj_t* g = fact_grid(body, iw);
  i_v[I_NAME] = fact(g, F_WIDE, "Name");               i_v[I_KEY] = fact(g, F_WIDE, "Public key");
  i_v[I_FW] = fact(g, F_HALF, "Firmware");   i_v[I_CORE] = fact(g, F_HALF, "MeshCore");
  i_v[I_BATT] = fact(g, F_HALF, "Battery");            i_v[I_UP] = fact(g, F_HALF, "Uptime");
  button(body, iw, KEYSZ(34, 26), C_SURF_HST, C_TEXT, "Sensors and 24 h chart", [](lv_event_t*) { showPage(P_SENSORS); }, nullptr);
  body = fold(body, iw, LV_SYMBOL_RIGHT " Technical", 4);
  fact_caption(body, "RADIO");
  g = fact_grid(body, iw);
  i_v[I_FREQ] = fact(g, F_HALF, "Frequency");          i_v[I_MOD] = fact(g, F_HALF, "kHz · SF · CR");
  i_v[I_TX] = fact(g, F_HALF, "TX power");             i_v[I_AIR] = fact(g, F_HALF, "Airtime");
  i_v[I_NOISE] = fact(g, F_HALF, "Noise floor");       i_v[I_LAST] = fact(g, F_HALF, "Last packet");
  fact_caption(body, "CONNECTIONS");
  g = fact_grid(body, iw);
  i_v[I_BLE] = fact(g, F_WIDE, "Bluetooth");           i_v[I_APP] = fact(g, F_HALF, "Phone app");
  i_v[I_WIFI] = fact(g, F_FULL, "Wi-Fi");              i_v[I_IP] = fact(g, F_FULL, "IP address");
  i_v[I_WEB] = fact(g, F_FULL, "Web page (upload code)");
  i_v[I_UPLINK] = fact(g, F_WIDE, "MeshSonar upload"); i_v[I_OWNER] = fact(g, F_WIDE, "Account");
  i_v[I_DRIVEKEY] = fact(g, F_FULL, "Drive upload (driver key)");
  fact_caption(body, "DEVICE");
  g = fact_grid(body, iw);
  i_v[I_BOARD] = fact(g, F_FULL, "Board");             i_v[I_FEM] = fact(g, F_FULL, "Amplifier");
  i_v[I_RAM] = fact(g, F_WIDE, "RAM free · largest"); i_v[I_PSRAM] = fact(g, F_WIDE, "PSRAM free");
  i_v[I_FLASH] = fact(g, F_WIDE, "Storage"); i_v[I_SD] = fact(g, F_WIDE, "SD card");
#ifdef MS_BOARD_M9   // what tells the two hardware versions apart, and what a wrong guess would show
  i_v[I_TOUCH] = fact(g, F_FULL, "Keyboard");          i_v[I_IMU] = fact(g, F_FULL, "GPS");
  i_v[I_ROT] = fact(g, F_HALF, "Radio chip");        i_v[I_TEMP] = fact(g, F_HALF, "Chip temp");
#else
  i_v[I_TOUCH] = fact(g, F_HALF, "Touch");             i_v[I_IMU] = fact(g, F_HALF, "Motion sensor");
  i_v[I_ROT] = fact(g, F_HALF, "Rotation");          i_v[I_TEMP] = fact(g, F_HALF, "Chip temp");
#endif
  i_v[I_RESTART] = fact(g, F_FULL, "Last restart");    i_v[I_LOOP] = fact(g, F_FULL, "Slowest screen update");
  fact_caption(body, "CONTACTS AND MESSAGES");
  g = fact_grid(body, iw);
  i_v[I_CONTACTS] = fact(g, F_HALF, "Contacts");       i_v[I_HEARD1H] = fact(g, F_HALF, "Heard in 1 h");
  i_v[I_MSGS] = fact(g, F_HALF, "Messages stored");    i_v[I_UNREAD] = fact(g, F_HALF, "Unread");
}

static void fmt_kb(char* out, size_t n, uint32_t bytes) {
  if (bytes >= 1048576) snprintf(out, n, "%.1f MB", bytes / 1048576.0f); else snprintf(out, n, "%u KB", (unsigned)(bytes / 1024));
}

static void fact_set(lv_obj_t* v, const char* t) { lbl_set_fit(v, &ms_font_13, &ms_font_11, t); }

static void refresh_info() {
  NodePrefs* pr = T->prefs();
  const uint8_t* pk = the_mesh.self_id.pub_key;
  char b[128], x[24], y[24];
  static uint32_t asked = 0, fs_at = 0;
  static char fs_txt[40] = "-";
  uint32_t now = millis();
  if (!asked || now - asked > 15000) { asked = now; MSCmd::stats(1); }
  // radio
  fact_set(i_v[I_NAME], pr->node_name);
  snprintf(b, sizeof(b), "%02X%02X%02X%02X %02X%02X%02X%02X...", pk[0], pk[1], pk[2], pk[3], pk[4], pk[5], pk[6], pk[7]);
  fact_set(i_v[I_KEY], b);
  snprintf(b, sizeof(b), "%.3f MHz", pr->freq); fact_set(i_v[I_FREQ], b);
  snprintf(b, sizeof(b), "%g · SF%d · CR%d", pr->bw, pr->sf, pr->cr); fact_set(i_v[I_MOD], b);
  { int16_t a = MSBoard::antennaDbm10(pr->tx_power_dbm);
    if (a != INT16_MIN) snprintf(b, sizeof(b), "%d dBm · %.0f out", pr->tx_power_dbm, a / 10.0f);
    else snprintf(b, sizeof(b), "%d dBm", pr->tx_power_dbm);
    fact_set(i_v[I_TX], b); }
  const MSCmd::Reply* rr = MSCmd::lastRadio();
  if (rr) {
    uint32_t up = now / 1000; if (!up) up = 1;
    snprintf(b, sizeof(b), "TX %.1f · RX %.1f %%", rr->air_tx_s * 100.0f / up, rr->air_rx_s * 100.0f / up); fact_set(i_v[I_AIR], b);
    snprintf(b, sizeof(b), "%d dBm", rr->noise_floor); fact_set(i_v[I_NOISE], b);
    { int8_t lr, ls; uint32_t la;
      if (MSUplink::lastHeard(lr, ls, la)) snprintf(b, sizeof(b), "%d · %+.1f dB", lr, ls / 4.0f);
      else if (MSUplink::tapOn()) snprintf(b, sizeof(b), "None yet");
      else snprintf(b, sizeof(b), "%d · %+.1f dB", rr->last_rssi, rr->last_snr4 / 4.0f); } fact_set(i_v[I_LAST], b);
  } else { fact_set(i_v[I_AIR], "Asking..."); fact_set(i_v[I_NOISE], "Asking..."); fact_set(i_v[I_LAST], "-"); }
  // connections
  if (!T->bleOn()) fact_set(i_v[I_BLE], "Off");
  else { snprintf(b, sizeof(b), "On · PIN %06u", (unsigned)the_mesh.getBLEPin()); fact_set(i_v[I_BLE], b); }
  fact_set(i_v[I_APP], T->appConnected() ? "Connected" : "Not connected");
  lbl_color(i_v[I_APP], T->appConnected() ? C_GOOD : C_TEXT);
  bool wc = MSWifi::connected();
  String ip = MSWifi::ip();
  if (wc) { snprintf(b, sizeof(b), "%s · %d dBm", MSWifi::ssid(), MSWifi::rssi()); fact_set(i_v[I_WIFI], b); }
  else fact_set(i_v[I_WIFI], MSWifi::enabled() ? MSWifi::stateText() : "Off");
  fact_set(i_v[I_IP], wc && ip.length() ? ip.c_str() : "-");
  if (wc && ip.length()) { snprintf(b, sizeof(b), "http://%s · code %s", ip.c_str(), MSWeb::code()); fact_set(i_v[I_WEB], b); }
  else fact_set(i_v[I_WEB], "Waiting for Wi-Fi");
  fact_set(i_v[I_UPLINK], MSUplink::shareOn() ? (MSUplink::mqttConnected() ? "Sharing" : MSUplink::stateText()) : (MSUplink::captureOn() ? "Off (logging only)" : "Off"));
  lbl_color(i_v[I_UPLINK], MSUplink::shareOn() && MSUplink::mqttConnected() ? C_GOOD : C_TEXT);
  fact_set(i_v[I_OWNER], MSUplink::linked() ? (MSUplink::ownerName()[0] ? MSUplink::ownerName() : "Linked") : "Not linked");
  MSDrive::UploadStatus us; MSDrive::uploadStatus(us);
  const char* ks = us.key == MSDrive::KEY_OK ? "key OK" : us.key == MSDrive::KEY_REQUESTING ? "asking for a key" : us.key == MSDrive::KEY_BAD ? "key refused" : "no key yet";
  if (us.key == MSDrive::KEY_OK && us.key_prefix && us.key_prefix[0]) snprintf(b, sizeof(b), "Key %s... · %lu waiting · %s", us.key_prefix, (unsigned long)us.pending, us.last ? us.last : "");
  else snprintf(b, sizeof(b), "%c%s · %lu waiting", toupper(ks[0]), ks + 1, (unsigned long)us.pending);
  fact_set(i_v[I_DRIVEKEY], b);
  lbl_color(i_v[I_DRIVEKEY], us.key == MSDrive::KEY_BAD ? C_DANGER : C_TEXT);
  // device
  fact_set(i_v[I_BOARD], MSBoard::caps().model); fact_set(i_v[I_FEM], MSBoard::femName());
  if (MSBoard::lastWasCrash() && MSBoard::lastCrashNote()[0]) snprintf(b, sizeof(b), "%s · was on %s", MSBoard::resetReason(), MSBoard::lastCrashNote());
  else snprintf(b, sizeof(b), "%s", MSBoard::resetReason());
  fact_set(i_v[I_RESTART], b); lbl_color(i_v[I_RESTART], MSBoard::lastWasCrash() ? C_DANGER : C_TEXT);
  snprintf(b, sizeof(b), "%lu ms · %lu over 100 ms", (unsigned long)MSBoard::loopMaxMs(), (unsigned long)MSBoard::loopSlowCount());
  fact_set(i_v[I_LOOP], b);
  fact_set(i_v[I_FW], MS_FW_VERSION);
  fact_set(i_v[I_CORE], MS_CORE_VERSION);
  { int mv = T->battMv(); snprintf(b, sizeof(b), "%.2f V · %d %%", mv / 1000.0f, batt_pct());
#ifdef MS_USB_ABOVE_MV
    if (on_usb()) strcpy(b, "On USB");
#endif
    fact_set(i_v[I_BATT], b); }
  { uint32_t m = now / 60000;
    if (m < 60) snprintf(b, sizeof(b), "%lu min", (unsigned long)m);
    else if (m < 1440) snprintf(b, sizeof(b), "%lu h %lu min", (unsigned long)(m / 60), (unsigned long)(m % 60));
    else snprintf(b, sizeof(b), "%lu d %lu h", (unsigned long)(m / 1440), (unsigned long)(m / 60 % 24));
    fact_set(i_v[I_UP], b); }
  fmt_kb(x, sizeof(x), heap_caps_get_free_size(MALLOC_CAP_INTERNAL)); fmt_kb(y, sizeof(y), heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
  snprintf(b, sizeof(b), "%s · %s", x, y); fact_set(i_v[I_RAM], b);
  lbl_color(i_v[I_RAM], heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) < 10240 ? C_BEACON : C_TEXT);
  if (heap_caps_get_total_size(MALLOC_CAP_SPIRAM)) {
    fmt_kb(x, sizeof(x), heap_caps_get_free_size(MALLOC_CAP_SPIRAM)); fmt_kb(y, sizeof(y), heap_caps_get_total_size(MALLOC_CAP_SPIRAM));
    snprintf(b, sizeof(b), "%s of %s", x, y); fact_set(i_v[I_PSRAM], b);
  } else fact_set(i_v[I_PSRAM], "No PSRAM");
  if (!fs_at || now - fs_at > 10000) {   // filesystem info: every 10 s, not every refresh
    fs_at = now ? now : 1;
    size_t tot = SPIFFS.totalBytes(), used = SPIFFS.usedBytes();
    if (tot) { fmt_kb(x, sizeof(x), used); fmt_kb(y, sizeof(y), tot); snprintf(fs_txt, sizeof(fs_txt), "%s of %s", x, y); }
    else snprintf(fs_txt, sizeof(fs_txt), "Not mounted");
  }
  fact_set(i_v[I_FLASH], fs_txt);
  fact_set(i_v[I_SD], MSSd::stateText());   // quick: the free space is counted once, when the card is mounted
#ifdef MS_BOARD_M9
  board_facts(b, sizeof(b), 0); fact_set(i_v[I_TOUCH], b);
  board_facts(b, sizeof(b), 1); fact_set(i_v[I_IMU], b);
  board_facts(b, sizeof(b), 2); fact_set(i_v[I_ROT], b);
#else
  static const char* const SENS[] = { "low", "medium", "high" };
  snprintf(b, sizeof(b), "%s", TOUCH.isOk() ? "OK" : "Not found");
  if (TOUCH.isOk()) snprintf(b, sizeof(b), "OK · sensitivity %s", SENS[TOUCH.sensitivity() % 3]);
  fact_set(i_v[I_TOUCH], b);
  fact_set(i_v[I_IMU], IMU.isOk() ? "DA217 found" : "Not found");
#endif
  snprintf(b, sizeof(b), "%.0f %s", MSUnits::metric() ? temperatureRead() : temperatureRead() * 9 / 5 + 32, MSUnits::metric() ? "°C" : "°F"); fact_set(i_v[I_TEMP], b);
#ifndef MS_BOARD_M9
  snprintf(b, sizeof(b), "%d° · %s", rot * 90, rot_locked ? "locked" : "auto"); fact_set(i_v[I_ROT], b);
#endif
  // contacts and messages
  snprintf(b, sizeof(b), "%d of %d", the_mesh.getNumContacts(), MAX_CONTACTS); fact_set(i_v[I_CONTACTS], b);
  snprintf(b, sizeof(b), "%d", T->messageCount()); fact_set(i_v[I_MSGS], b);
  snprintf(b, sizeof(b), "%d", T->unread()); fact_set(i_v[I_UNREAD], b);
  lbl_color(i_v[I_UNREAD], T->unread() ? C_ACCENT : C_TEXT);
  { static AdvertPath* hb = nullptr;   // PSRAM
    if (!hb) hb = (AdvertPath*) heap_caps_calloc(16, sizeof(AdvertPath), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    int n = hb ? T->getRecentlyHeard(hb, 16) : 0, h1 = 0;
    uint32_t t = rtc_clock.getCurrentTime();
    for (int i = 0; i < n; i++) if (hb[i].recv_timestamp && t - hb[i].recv_timestamp < 3600) h1++;
    snprintf(b, sizeof(b), "%d", h1); fact_set(i_v[I_HEARD1H], b); }
}

// Wi-Fi page: MSUIWifi.cpp (build_wifi, refresh_wifi)

// ------------------------------------------------------------------ MeshSonar page: sharing switches and the on-device analyzer
static lv_obj_t *s_sw_lbl[3], *s_sw_sub[3], *s_state, *s_stat[8], *s_bars[24], *s_chart_cap;
static lv_obj_t *s_brk_lbl[2], *s_brk_sub[2];   // "Also share with" (MSBrokers slots)

// The sharing choice in plain words: On = through the phone app, or every 15 min on Wi-Fi (MSUplink calls it hand off)
const char* share_word() { uint8_t m = MSUplink::shareMode(); return m == MSUplink::SHARE_LIVE ? "Live" : m == MSUplink::SHARE_HANDOFF ? "On" : "Off"; }

static void sonar_back(lv_event_t* e) { (void)e; if (settings_return == P_SONAR) settings_return = -1; nav_back(); }
static void sonar_toggle(lv_event_t* e) {
  int i = (int)(intptr_t) lv_event_get_user_data(e);
  if (i == 0) MSUplink::setCapture(!MSUplink::captureOn());
  if (i == 1) {   // On (hand off) -> Live -> Off -> On
    uint8_t m = MSUplink::shareMode();
    MSUplink::setShareMode(m == MSUplink::SHARE_HANDOFF ? MSUplink::SHARE_LIVE : m == MSUplink::SHARE_LIVE ? MSUplink::SHARE_OFF : MSUplink::SHARE_HANDOFF);
  }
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
  static const char* titles[3] = { "Log packets", "Share packets", "GPS track" };
  // Share packets and the numbers people look at; the rest is under Advanced (2.4.4)
  lv_obj_t* top = box(body, SW - 12, LV_SIZE_CONTENT, NONE), *adv;
  flex(top, LV_FLEX_FLOW_COLUMN, 6, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  s_state = label(body, &ms_font_11, C_ON_ACCENT_CT, "");
  lv_obj_set_width(s_state, SW - 12);
  lv_label_set_long_mode(s_state, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_bg_color(s_state, C(C_ACCENT_CT), 0);
  lv_obj_set_style_bg_opa(s_state, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(s_state, 8, 0);
  lv_obj_set_style_pad_all(s_state, 6, 0);

  lv_obj_t* grid = box(body, SW - 12, LV_SIZE_CONTENT, NONE);
  flex(grid, LV_FLEX_FLOW_ROW_WRAP, 5, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  s_chart_cap = label(body, &ms_font_11, C_MUTED, "Per hour, last 24 h");
  lv_obj_t* chart = card(body, SW - 12, 64);
  int bw = (SW - 12 - 12) / 24;
  for (int i = 0; i < 24; i++) {
    s_bars[i] = box(chart, bw - 2, 2, i == 23 ? C_ACCENT : C_CHART_BAR, 1);
    lv_obj_set_pos(s_bars[i], 6 + i * bw, 58);
  }
  adv = fold(body, SW - 12, LV_SYMBOL_RIGHT " Advanced", 6);
  lv_obj_t* grid2 = box(adv, SW - 12, LV_SIZE_CONTENT, NONE);
  flex(grid2, LV_FLEX_FLOW_ROW_WRAP, 5, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  const int cols = 2, w = (SW - 12 - 5) / 2;   // four across cut the captions beside the rail
  static const char* caps[8] = { "Heard 1 h", "Heard total", "Sent 1 h", "To upload", "Repeaters 1 h", "Best SNR", "Log", "GPS points" };
  for (int i = 0; i < 8; i++) {
    bool main = i == 0 || i == 2 || i == 3 || i == 4;
    lv_obj_t* t = card(main ? grid : grid2, w, 40);
    lv_obj_t* cl = label(t, &ms_font_11, C_MUTED, caps[i]); lv_obj_align(cl, LV_ALIGN_TOP_LEFT, 7, 2);
    s_stat[i] = label(t, &ms_font_15b, C_TEXT, "0"); lv_obj_align(s_stat[i], LV_ALIGN_BOTTOM_LEFT, 7, -2);
  }
  for (int i = 0; i < 3; i++) {
    lv_obj_t* c = card(i == 1 ? top : adv, SW - 12, KEYSZ(42, 38));
    pressable(c);
    lv_obj_add_event_cb(c, sonar_toggle, LV_EVENT_CLICKED, (void*)(intptr_t)i);
    s_sw_lbl[i] = label(c, &ms_font_13, C_TEXT, titles[i]);
    lv_obj_set_size(s_sw_lbl[i], SW - 100, lv_font_get_line_height(&ms_font_13)); lv_label_set_long_mode(s_sw_lbl[i], LV_LABEL_LONG_DOT);   // clear of the On/Off pill
    lv_obj_align(s_sw_lbl[i], LV_ALIGN_TOP_LEFT, 10, 4);
    s_sw_sub[i] = label(c, &ms_font_11, C_MUTED, "");
    lv_obj_set_width(s_sw_sub[i], SW - 100); lv_label_set_long_mode(s_sw_sub[i], LV_LABEL_LONG_DOT);
    lv_obj_align(s_sw_sub[i], LV_ALIGN_BOTTOM_LEFT, 10, -4);
    lv_obj_t* pill = box(c, 72, 22, C_SURF_HI, 11);
    lv_obj_align(pill, LV_ALIGN_RIGHT_MID, -8, 0);
    label(pill, &ms_font_11, C_TEXT, "");
    lv_obj_center(lv_obj_get_child(pill, 0));
  }
  // extra observer brokers (MSBrokers): Off until picked; live packets + status, same region as MeshSonar
  for (int i = 0; i < MSBrokers::slots(); i++) {
    lv_obj_t* c = card(adv, SW - 12, KEYSZ(42, 38));
    pressable(c);
    lv_obj_add_event_cb(c, [](lv_event_t* e) {
      static int slot; slot = (int)(intptr_t)lv_event_get_user_data(e);
      static const char* rows[40]; int n = 0;
      rows[n++] = "Off (MeshSonar only)";
      for (int k = 0; k < MSBrokers::presetCount() && n < 40; k++) rows[n++] = MSBrokers::preset(k).label;
      pickList("Also share with", rows, n, MSBrokers::slotPreset(slot) + 1, [](int idx) {
        if (idx >= 0) MSBrokers::setSlotPreset(slot, idx - 1);
        refresh_page(P_SONAR, false);
      });
    }, LV_EVENT_CLICKED, (void*)(intptr_t)i);
    s_brk_lbl[i] = label(c, &ms_font_13, C_TEXT, "");
    lv_obj_set_width(s_brk_lbl[i], SW - 40); lv_label_set_long_mode(s_brk_lbl[i], LV_LABEL_LONG_DOT);
    lv_obj_align(s_brk_lbl[i], LV_ALIGN_TOP_LEFT, 10, 4);
    s_brk_sub[i] = label(c, &ms_font_11, C_MUTED, "");
    lv_obj_set_width(s_brk_sub[i], SW - 40); lv_label_set_long_mode(s_brk_sub[i], LV_LABEL_LONG_DOT);
    lv_obj_align(s_brk_sub[i], LV_ALIGN_BOTTOM_LEFT, 10, -4);
  }
}

static void refresh_sonar() {
  for (int i = 0; i < MSBrokers::slots(); i++) {
    if (!s_brk_lbl[i]) continue;
    int pi = MSBrokers::slotPreset(i);
    lv_label_set_text_fmt(s_brk_lbl[i], "Also share with%s: %s", MSBrokers::slots() > 1 ? (i ? " (2)" : " (1)") : "",
                          pi < 0 ? "Off" : MSBrokers::preset(pi).label);
    lv_label_set_text(s_brk_sub[i], pi < 0 ? MS_TAP " to pick one" : MSBrokers::slotState(i));
    lv_obj_set_style_text_color(s_brk_sub[i], C(MSBrokers::slotConnected(i) ? C_GOOD : C_MUTED), 0);
  }
  bool on[3] = { MSUplink::captureOn(), MSUplink::shareOn(), MSUplink::wardriveOn() };
  const char* subs[3] = { "Kept on the radio", MSUplink::mqttConnected() ? "Connected" : MSUplink::shareOn() ? MSUplink::shareMode() == MSUplink::SHARE_HANDOFF ? "By app or Wi-Fi" : "Not connected now" : "Off", "A point every 15 s" };
  for (int i = 0; i < 3; i++) {
    lv_label_set_text(s_sw_sub[i], subs[i]);
    lv_obj_t* pill = lv_obj_get_child(lv_obj_get_parent(s_sw_lbl[i]), 2);
    lv_obj_set_style_bg_color(pill, C(on[i] ? C_ACCENT : C_SURF_HI), 0);
    lv_obj_t* pl = lv_obj_get_child(pill, 0);
    lv_label_set_text(pl, i == 1 ? share_word() : on[i] ? "On" : "Off");
    lv_obj_set_style_text_color(pl, C(on[i] ? C_ON_ACCENT : C_MUTED), 0);
  }
  MSUplink::Stats st; MSUplink::getStats(st);
  if (MSUplink::shareMode() == MSUplink::SHARE_HANDOFF && !MSUplink::mqttConnected())
    lv_label_set_text(s_state, "The MeshSonar app uploads what this radio hears. On Wi-Fi it uploads by itself every 15 min.");
  else if (MSUplink::shareOn() && !MSWifi::connected())
    lv_label_set_text(s_state, "Waiting for Wi-Fi. Packets are kept until then.");
  else if (MSUplink::shareOn())
    lv_label_set_text_fmt(s_state, "%s%s%s · as observer %02X%02X%02X%02X", MSUplink::stateText(),
                          MSUplink::regionKnown() ? " · region " : "", MSUplink::iata(),
                          the_mesh.self_id.pub_key[0], the_mesh.self_id.pub_key[1], the_mesh.self_id.pub_key[2], the_mesh.self_id.pub_key[3]);
  else lv_label_set_text(s_state, "Off. Turn it on to send what this radio hears to MeshSonar.");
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
  lv_label_set_text_fmt(s_chart_cap, "Per hour, last 24 h (peak %u)", mx);
}

// ------------------------------------------------------------------ refresh
// Packets is not a list page: its rows are made once and refresh with the 2 s label refresh
static bool is_list_page(Page p) { return p == P_CHATS || p == P_THREAD || p == P_NODES || p == P_MAP ||
#ifdef MS_TDECK_UI
  p == P_DRIVE || p == P_ANALYZE || p == P_PEOPLE ||
#endif
  p == P_NEWCHAT || p == P_DISCOVER; }

// A setting MeshCore keeps is sent as a command and taken on a later pass of the loop. The page drawn right after the tap
// still had the old value, until the 2 s refresh: it looked as if the tap was missed, and a second tap changed it twice.
void refresh_soon() {
  static lv_timer_t* t = nullptr;
  if (t) { lv_timer_set_repeat_count(t, 4); lv_timer_reset(t); lv_timer_resume(t); return; }
  t = lv_timer_create([](lv_timer_t*) { refresh_page(cur_page, false); }, 80, nullptr);
  lv_timer_set_repeat_count(t, 4);
  lv_timer_set_auto_delete(t, false);
}
void refresh_page(Page p, bool lists) {
  switch (p) {
    case P_HOME: MSNetStats::refreshIfOlder(15 * 60); refresh_home(); break;
    case P_CHATS: if (lists) refresh_chats(); break;
    case P_THREAD: if (lists) refresh_thread(); break;
    case P_NODES: if (lists) refresh_nodes(); break;
#ifdef MS_TDECK_UI
    case P_MAP: if (lists) { map_attach(P_MAP); refresh_map(); } break;
    case P_DRIVE: if (lists) { map_attach(P_DRIVE); refresh_map(); } refresh_drive(); break;
    case P_ANALYZE: if (lists) { map_attach(P_ANALYZE); refresh_map(); } refresh_analyze(); break;
    case P_PACKS: refresh_packs(); break;
    case P_TOOL2: refresh_tool2(); break;
    case P_LOOK: refresh_look(); break;
    case P_KEYS: refresh_keys(); break;
    case P_PEOPLE: if (lists) refresh_people(); break;
#else
    case P_MAP: if (lists) refresh_map(); break;
#endif
    case P_INFO: refresh_info(); break;
    case P_WIFI: refresh_wifi(); break;
    case P_SONAR: refresh_sonar(); break;
    case P_NEWCHAT: if (lists) refresh_newchat(); break;
    case P_CONTACT: refresh_contact(); break;
    case P_CMD: if (lists) refresh_cmdline(); break;
    case P_TOOLS: refresh_tools(); break;
    case P_RFMON: refresh_rfmon(); break;
    case P_RADIO: refresh_radio(); break;
    case P_DISCOVER: if (lists) refresh_discover(); break;
    case P_SETTINGS: refresh_settings(); break;
    case P_GPS: refresh_gps(); break;
    case P_SENSORS: refresh_sensors(); break;
    case P_NOTIFY: refresh_notify(lists); break;
    case P_UPDATE: refresh_update(lists); break;
    case P_LINK: refresh_link(lists); break;
    case P_RFTOOLS: refresh_rftools(); break;
    default: break;
  }
}

// The radio goes first. MeshCore puts it back on receive from the main loop, and the other side answers a text 0.2 s after
// our packet. Drawing a long chat (0.7 to 1.5 s) or a write to the flash (up to 0.6 s, it stops the whole chip) in that
// moment lost the answer: the text had arrived and the chat said "Not delivered". So nothing is drawn or written while we
// send and, after a text, until its answer is here or was due.
static const uint32_t SEND_WAIT_MS = 2500;       // the longest the screen waits for the end of a packet
static uint32_t rf_text_ms = 0, rf_sending_ms = 0, rf_listen_ms = 0, rf_pass_ms = 0, rf_longest = 0, rf_wrote = 0;
static uint8_t rf_mode = 3;                      // console "sendwait N", for measuring: 1 = drawing waits, 2 = the flash waits
static void rf_hold(uint32_t ms) { if (rf_mode & 2) MSFs::hold(ms); }
void textSent() { rf_text_ms = rf_pass_ms = max(millis(), 1UL); rf_listen_ms = rf_longest = 0; rf_wrote = MSFs::wroteMs(); rf_hold(1500); }
static void text_line(const char* how) {
  uint32_t now = millis();
  Serial.printf("SEND %s %lu ms after the text (radio listening since %lu ms); longest pass %lu ms, flash %lu ms, wait %u\n", how, (unsigned long)(now - rf_text_ms),
                rf_listen_ms ? (unsigned long)(now - rf_listen_ms) : 0UL, (unsigned long)rf_longest, (unsigned long)(MSFs::wroteMs() - rf_wrote), rf_mode);
  rf_text_ms = 0;
}
void textAnswered() { if (rf_text_ms) text_line("answered"); }
void sendWait(int mode) { if (mode >= 0) rf_mode = mode & 3; Serial.printf("OK sendwait %u\n", rf_mode); }
static bool radio_first() {
  uint32_t now = max(millis(), 1UL);   // never 0, and never ahead of the clock: the differences below are unsigned
  if (sent_ms && now - sent_ms > 3000) sent_ms = 0;
  if (rf_text_ms) { if (now - rf_pass_ms > rf_longest) rf_longest = now - rf_pass_ms; rf_pass_ms = now; }
  if (!radio_driver.isInRecvMode()) {
    if (!rf_sending_ms) rf_sending_ms = now;
    if (now - rf_sending_ms >= SEND_WAIT_MS) return false;
    rf_hold(400);
    if (sent_ms && rf_text_ms) sent_ms = now;   // touches are read after the wait
    return rf_mode & 1;
  }
  if (rf_sending_ms) { if (rf_text_ms) rf_listen_ms = now; rf_sending_ms = 0; }   // of the newest packet: another one of ours may go first
  if (!rf_text_ms) return false;
  uint32_t due = 500 + 2 * radio_driver.getEstAirtimeFor(12);   // the answer: 0.2 s of delay, a short packet, some slack
  if (due > 1500) due = 1500;
  if (now - rf_text_ms >= 6000 || (rf_listen_ms && now - rf_listen_ms >= due)) { text_line("no answer"); return false; }
  if (!rf_listen_ms) return false;               // not on the air yet (on a busy channel MeshCore waits up to 4 s)
  rf_hold(400);
  if (sent_ms) sent_ms = now;
  return rf_mode & 1;
}
static bool thread_due = false;
void thread_refresh_soon() { thread_due = true; }   // as soon as the radio has had its turn

void onEvent(Event e) { if (e == EV_MESSAGE) last_activity = millis(); list_dirty = true; }
void onDelivery(bool delivered) { notify_event(delivered ? NE_DELIVERED : NE_FAILED); }

// ------------------------------------------------------------------ build / rebuild (rotation)
static void build_ui() {
  settings_keep();
  reach_n = 0; building = true;
  scr = lv_screen_active();
#ifdef MS_KEY_NAV
  focus_restart();
#endif
  lv_obj_clean(scr);
  DW = lv_display_get_horizontal_resolution(disp);
  SH = lv_display_get_vertical_resolution(disp);
#ifdef MS_TDECK_UI
  RAIL = look_.rail_names ? 52 : 34;
#else
  RAIL = DW > SH ? KEYSZ(48, 50) : 0;   // landscape: nav rail on the left (v2: 48 px, 5 items)
#endif
  SW = DW - RAIL;
  lv_obj_set_style_bg_color(scr, C(C_BG), 0);
  lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
  for (int i = 0; i < P_COUNT; i++) pages[i] = nullptr;
  build_chrome();
#ifdef MS_TDECK_UI
  kit_sheet_close();
  SW = DW; build_map(); build_drive(); build_analyze(); SW = DW - RAIL;
  build_packs(); build_tool2(); build_look(); build_keys(); build_people();
  build_home(); build_chats(); build_thread(); build_nodes(); build_info();
#else
  build_home(); build_chats(); build_thread(); build_nodes(); build_map(); build_info();
#endif
  build_wifi(); build_sonar();
  build_newchat(); build_contact(); build_cmdline(); build_tools(); build_rfmon(); build_radio(); build_discover();
  build_settings(); build_gps(); build_sensors();
  build_notify(); build_update(); build_link();
  build_rftools();   // Phase 6 tools: noise floor, channel scan, Hear me, link budget (MSUIRfTools.cpp)
  build_compose();
  building = false;
  for (int i = 0; i < reach_n; i++) lv_obj_move_foreground(reach_all[i]);
  showPage(cur_page);
  settings_restore();
  update_status();
  setup_build();
  if (lock_active()) lock_show();   // rotation rebuilt the screens: redraw the lock pad at the new size
}

static void apply_rotation(int r) {
  r &= 3;
  if (r == rot && DW == lv_display_get_horizontal_resolution(disp)) return;
  rot = r;
#ifdef MS_TOUCH_SHARES_LCD_RESET
  TOUCH.setTurn(r);
#endif
  static const lv_display_rotation_t R[4] = { LV_DISPLAY_ROTATION_0, LV_DISPLAY_ROTATION_90, LV_DISPLAY_ROTATION_180, LV_DISPLAY_ROTATION_270 };
  bool kb_open = k_overlay && !lv_obj_has_flag(k_overlay, LV_OBJ_FLAG_HIDDEN);
  char draft[168] = "";
  if (kb_open) utf8_copy(draft, lv_textarea_get_text(k_ta), sizeof(draft));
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
#ifdef MS_TOUCH_SHARES_LCD_RESET
bool taptest_on();
#endif
static void imu_poll() {
  if (!IMU.isOk() || rot_locked || calibrating || screen_off) return;
#ifdef MS_TOUCH_SHARES_LCD_RESET
  if (taptest_on()) return;
#endif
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

#if defined(MS_BOARD_M9) || defined(MS_BOARD_TDECK)   // the keys fix which way up it is held
  rot = 0; rot_locked = true;
#endif

  settings_load();
#ifdef MS_TDECK_UI
  pl_load();
  { static const Page TAB[7] = { P_CHATS, P_NODES, P_MAP, P_DRIVE, P_ANALYZE, P_TOOLS, P_SETTINGS }; cur_page = TAB[look_.first_tab]; }
#endif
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
  // as Meshtastic's device-ui on the same kits: 10 px before a drag scrolls, 700 ms long press, a read every 20 ms
  // 2026-12-05, from wadamesh (same CHSC6x panel), whose users found Meshtastic's values made taps turn into small
  // scrolls: a finger must move 20 px before a list scrolls, a long press is 500 ms, LVGL reads every 15 ms, and the
  // panel is sampled every 10 ms off the loop (MSTouch.h)
  lv_indev_set_scroll_limit(indev, 20);
  lv_indev_set_long_press_time(indev, 500);
  lv_timer_set_period(lv_indev_get_read_timer(indev), 15);
#ifdef MS_TOUCH_ON_BOARD_I2C
  TOUCH.startTask(20);   // Kit V2 (V4-R8): the rate found good on Greg's R8 (2026-11-28) and used by Meshtastic. The 10 ms came later, from the V4's panel
#else
  TOUCH.startTask(10);
#endif

  int start_rot = rot; rot = -1;
  static const lv_display_rotation_t R[4] = { LV_DISPLAY_ROTATION_0, LV_DISPLAY_ROTATION_90, LV_DISPLAY_ROTATION_180, LV_DISPLAY_ROTATION_270 };
  rot = start_rot;
  lv_display_set_rotation(disp, R[rot]);
  build_ui();
  last_activity = millis();
  MSWifi::begin();
  MSTcp::setAskHook([](const char* address) {   // a new app on Wi-Fi: nothing reaches the mesh until it is allowed here
    static char t[120];
    snprintf(t, sizeof(t), "An app at %s wants to use this radio over Wi-Fi (messages, contacts, settings). Allow it?", address);
    askYesNo("App on Wi-Fi", t, "Allow", "Not now", [](bool yes, void*) { MSTcp::decide(yes, true); refresh_page(P_WIFI, false); }, nullptr, 60000);
  });
  // no first-boot touch calibration: the mapping is fixed (MSTouch::map)
}

#ifdef MS_TOUCH_SHARES_LCD_RESET
#include "MSTapTest.h"
#endif

// IO button (GPIO 0): tap = back (the back stack), hold 1 s = Chats. A press on a dark screen only wakes it.
static void button_back() { nav_back(); }
// double tap (Settings > Screen > Press the button twice): when an action is set, a single tap waits 350 ms for a second one
static uint32_t btn_tap_pending = 0;
static void button_double() {
  if (btn_double_action == 1) sleep_screen(true);
  else if (btn_double_action == 2) { T->sendAdvert(); toast("Zero-hop advert", "Sent to nodes in direct range", -1); }
#if !defined(MS_BOARD_TDECK) && !defined(MS_BOARD_M9)
  else if (btn_double_action == 3) setRotation((rotation() + 1) % 4, true);   // a quarter turn, and it stays so
#endif
}
#ifdef PIN_USER_BTN
static void button_poll(uint32_t now) {
  static bool down = false, held = false, woke = false; static uint32_t t0 = 0;
  bool pressed = digitalRead(PIN_USER_BTN) == LOW;
  if (pressed && !down) { down = true; held = false; t0 = now; woke = screen_off; ui_light(); person = true; last_person_ms = now | 1; }
  else if (pressed && down && !held && !woke && now - t0 > 1000) {
    held = true; btn_tap_pending = 0;
    if (!lock_active()) { compose_close(); showPage(P_CHATS); }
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
#endif

#ifdef MS_KEY_NAV
lv_obj_t* compose_object() { return k_overlay && !lv_obj_has_flag(k_overlay, LV_OBJ_FLAG_HIDDEN) ? k_overlay : nullptr; }
lv_obj_t* compose_text() { return compose_object() ? k_ta : nullptr; }
lv_obj_t* nav_object() { return nav; }
// The keys of a radio without touch. 1 or 0: done or not known; -1: the text field and the dialogs below take it.
static int nav_key(uint8_t c) {
  if (lock_active()) return -1;                                     // digits, Del and OK
  lv_obj_t* ta = compose_text();
  bool sheet = yn_ov || pk_ov || hd_ov || quick_is_open();
  hold_key_loop();
  switch (c) {
    case K_LEFT: case K_RIGHT:
      if (ta && !sheet && (!focus_object() || focus_object() == ta)) return -1;   // the cursor
      if (map_key(c)) return 1;
      return focus_key(c);
    case K_UP: case K_DOWN: case K_MENU:
      if (map_key(c)) return 1;
      return focus_key(c);
    case K_OK:
      if (ta && !sheet && (!focus_object() || focus_object() == ta)) return -1;   // send
      if (map_key(c)) return 1;
      return focus_key(c);
    case K_BACK:
      if (hd_ov && !hd_firing) { hd_cb = nullptr; hold_close(); return 1; }
      if (yn_ov || pk_ov) return -1;
      if (map_key(c)) return 1;
      return ta && !quick_is_open() ? -1 : (sheet_back(true) || (nav_back(), true));
    case K_CLEAR: if (ta) lv_textarea_set_text(k_ta, ""); return 1;
    case K_HOME: case K_CHATS: case K_MAP: case K_PLACE: case K_QUICK: {
      if (setup_open()) return 1;
      if (yn_ov || hd_ov) return 1;                                 // a question is answered first
      if (pk_ov) pick_close(-1);
      if (c == K_QUICK) { if (quick_is_open()) quick_close(); else quick_open(); return 1; }
      quick_close(); for (int i = 0; i < 4 && sheet_back(false); i++) {}
      if (compose_object()) compose_cancel_cb(nullptr);
      if (c == K_PLACE && cur_page == P_MAP && map_key('c')) return 1;
      showPage(c == K_HOME ? P_HOME : c == K_CHATS ? P_CHATS : c == K_MAP ? P_MAP : P_GPS);
      return 1;
    }
  }
  if (sheet) return 1;                                              // letters never reach the page under a question
  if (ta && focus_object() && focus_object() != ta) focus_set(ta);  // typing goes on in the text
  if (!ta && map_key(c)) return 1;
  return -1;
}
#endif

// hardware keyboard (CardKB codes: Enter 0x0D, Esc 0x1B, Backspace 0x08, Delete 0x7F, arrows 0xB4 left 0xB5 up
// 0xB6 down 0xB7 right). Typing into the compose / prompt field; Enter = send or OK, Esc = cancel (or back).
bool keyInput(uint8_t c) {
#ifdef MS_TDECK_UI
  if (pl) { pl_key(c); return true; }
#endif
  last_activity = millis(); last_person_ms = last_activity | 1; person = true;
  if (screen_off) { wake(); return true; }
#ifdef MS_TDECK_UI
  if (c == 0x0C) c = K_ALTL;                                   // older keyboards report only Alt+C
  if (setup_open() && !compose_text()) {                       // first start: no tabs, shortcuts or searches under it
    if (c == K_RAIL || c == K_HINTS || (c >= K_ALT0 && c < K_ALT0 + 26 && c != K_ALTL) || (c > 0x20 && c < 0x7F)) return true;
    if (c == K_DEL) c = K_BACK;
  }
  if (c == K_RAIL) { if (map_page(cur_page)) { if (rail_shown()) rail_hide(); else rail_show(); } return true; }
  if (c == K_HINTS) { shortcuts_help(); return true; }
  if (c == K_HINTS_OFF) { kit_sheet_close(); return true; }
  if (c >= K_ALT0 && c < K_ALT0 + 26) { if (lock_active() || yn_ov || hd_ov) return true; return shortcut('a' + c - K_ALT0); }
  if ((cur_page == P_NODES || cur_page == P_NEWCHAT) && !compose_text() && !lock_active() && !yn_ov && !pk_ov && !hd_ov && !kit_sheet_is_open() && !quick_is_open() &&
      (cur_page == P_NODES ? nodes_key(c) : newchat_key(c))) return true;   // typing on a list of people looks for a name
  if (cur_page == P_PACKS && !compose_text() && !lock_active() && !yn_ov && !hd_ov && !pk_ov && packs_key(c)) return true;   // typing there searches
  if (cur_page == P_SETTINGS && !compose_text() && !lock_active() && !yn_ov && !hd_ov && !pk_ov && !kit_sheet_is_open() && !quick_is_open() && settings_key(c)) return true;
  if (c == K_DEL && !compose_text() && !lock_active()) c = K_BACK;   // Backspace goes back when nothing is being written
  if (c == K_BACK && kit_sheet_is_open()) { kit_sheet_close(); return true; }
  if (c == K_BACK && sb_gone && map_page(cur_page)) { status_hide(false); return true; }
#endif
  if (calibrating) return false;
#ifdef MS_KEY_NAV
  if (c == K_HELD) c = K_MENU;
  if (c == K_CLICK) { if (compose_text() && focus_object() == compose_text() && !yn_ov && !pk_ov) return true; c = K_OK; }   // a ball click never sends a text
  { int k = nav_key(c); if (k >= 0) return k; }
#endif
  if (yn_ov) { if (c == 0x0D) yn_close(true); else if (c == 0x1B) yn_close(false); return true; }
  if (lock_active()) return lock_key(c);
  if (pk_ov) { if (c == 0x1B) pick_close(-1); return true; }
  bool open = !lv_obj_has_flag(k_overlay, LV_OBJ_FLAG_HIDDEN);
  if (!open) {
    if (c == 0x1B) { nav_back(); return true; }
    if (cur_page == P_CMD && c >= 0x20 && c < 0x7F) { cmdline_type(); open = !lv_obj_has_flag(k_overlay, LV_OBJ_FLAG_HIDDEN); }
    if (cur_page == P_THREAD && c >= 0x20 && c < 0x7F) { thread_compose_open(); open = !lv_obj_has_flag(k_overlay, LV_OBJ_FLAG_HIDDEN); }
    if (!open) return false;
  }
  switch (c) {
    case 0x0D: compose_send(); break;
    case 0x1B: compose_cancel_cb(nullptr); break;
    case 0x09:   // Tab completes a command, or takes the first word
      if (k_mode == 3) offer_take(0);
      else if (k_mode == 0 && k_word_n) { word_take(pad.picked()); auto_shift(); pad_case_show(); words_update(); }
      else return false;
      break;
    case 0x08: lv_textarea_delete_char(k_ta); break;
    case 0x7F: lv_textarea_delete_char_forward(k_ta); break;
    case 0xB4: lv_textarea_cursor_left(k_ta); break;
    case 0xB7: lv_textarea_cursor_right(k_ta); break;
    case 0xB5: lv_textarea_cursor_up(k_ta); break;
    case 0xB6: lv_textarea_cursor_down(k_ta); break;
    default:
      if (c >= 0x20 && c < 0x7F) {
        if (k_mode == 0 && strchr(".,?!;:", c)) space_back();
        k_space_at = -1;
        lv_textarea_add_char(k_ta, c);
      } else return false;
  }
  if (c >= 0xB4 && c <= 0xB7) { k_space_at = -1; words_update(); }   // the cursor stands at another word
  return true;
}

static bool rebuild_pending = false;
void request_rebuild() { rebuild_pending = true; }

// A stuck contact (MSTouch::STUCK_MS without moving) blocks every real tap: a real finger then arrives as the
// controller's second point. Reset the controller so it takes a new baseline; at most 3 times per boot, after that the
// stuck contact is only ignored.
static void touch_watch() {
  static uint32_t seen = 0; static uint8_t resets = 0;
  if (TOUCH.stuckEvents() == seen) return;
  seen = TOUCH.stuckEvents();
  if (resets >= 3) { Serial.println("TOUCH stuck contact ignored (reset limit reached)"); return; }
  resets++;
  Serial.printf("TOUCH stuck contact for %lu s: resetting the touch controller (%u of 3)\n", (unsigned long)(MSTouch::STUCK_MS / 1000), resets);
#ifdef MS_TOUCH_SHARES_LCD_RESET
  D->waitIdle();
  D->reinit();
  TOUCH.reset(false);
  lv_obj_invalidate(lv_screen_active());
  lv_obj_invalidate(lv_layer_top());
#else
  TOUCH.reset(true);
#endif
}

void loop() {
  uint32_t now = millis();
#if !defined(MS_BOARD_TDECK) && !defined(MS_BOARD_M9)   // T-Deck: GPIO 0 is the trackball's click (MSKeysTDeck). M9: no button
  MS_PROF("button", button_poll(now));
#endif
  touch_watch();
#ifdef MS_TOUCH_SHARES_LCD_RESET
  if (!screen_off) sense_watch();
#endif
  MS_PROF("kbd", MSKbd::poll(now));
#ifdef MS_KEY_NAV
  hold_key_loop();
  if (!screen_off) MS_PROF("focus", focus_loop());
#endif
#ifdef MS_TDECK_UI
  pl_loop(now); rail_loop(now); kit_undo_loop(now);
#endif
  setup_loop();
  MS_PROF("notify", notify_loop(now));
  MS_PROF("clock", clock_watch(now));
  if (rebuild_pending) {   // font size or theme changed: rebuild every screen (never from inside an LVGL event)
    rebuild_pending = false;
    bool kb_open = !lv_obj_has_flag(k_overlay, LV_OBJ_FLAG_HIDDEN);
    char draft[168] = "";
    if (kb_open) utf8_copy(draft, lv_textarea_get_text(k_ta), sizeof(draft));
    // a theme change: LVGL's own theme (scrollbars, default widget parts) takes the new accent, and the banner on the
    // top layer is made again in the new colours the next time it shows
    lv_display_set_theme(disp, lv_theme_default_init(disp, C(C_ACCENT), C(C_BEACON), true, &ms_font_13));
    if (toast_obj) { lv_obj_delete(toast_obj); toast_obj = nullptr; toast_until = 0; }
    build_ui();
    if (kb_open) { lv_textarea_set_text(k_ta, draft); compose_open(nullptr); }
  }
  if (yn_until && now > yn_until) yn_close(false);
  bool kb_open = !lv_obj_has_flag(k_overlay, LV_OBJ_FLAG_HIDDEN);
  // the screen stays on while a drive runs (2.1.0: it went dark on the road and hid the drive)
  bool driving = MSDrive::state() == MSDrive::RUNNING;
  // signed: a key read above can stamp last_activity later than `now`, and unsigned that read as hours idle (screen black on fast ball rolls)
#ifdef MS_TDECK_UI
  if (pl) last_activity = now;
#endif
  if (!screen_off && !calibrating && screen_timeout_ms && (int32_t)(now - last_activity) > (int32_t)screen_timeout_ms && !kb_open && !driving) sleep_screen();
  brightness_loop();
  MS_PROF("imu", imu_poll());
  if (toast_until && millis() > toast_until) { toast_until = 0; if (toast_obj) lv_obj_add_flag(toast_obj, LV_OBJ_FLAG_HIDDEN); }
  MS_PROF("wifi", MSWifi::loop());
  MS_PROF("ota", MSOta::loop());
  {   // Bluetooth file transfer (MSHandoff): progress banner, keep the screen on, then the outcome
    static int fx_last = -1; static uint32_t fx_shown = 0;
    char b[96];
    if (MSHandoff::progressText(b, sizeof(b))) {
      last_activity = now;
      int p = MSHandoff::progress();
      if (p != fx_last || now - fx_shown > 3000) { fx_last = p; fx_shown = now; toast("Bluetooth transfer", b, -1); }
    } else fx_last = -1;
    if (MSHandoff::takeResult(b, sizeof(b))) toast("Bluetooth transfer", b, -1);
  }
  MS_PROF("webui", MSWeb::serviceUI());                              // phone app API calls that need UI/mesh data run here
  MS_PROF("home", home_loop());
  cmdline_loop();
  MS_PROF("chat", chat_loop());
  MS_PROF("nodes", nodes_loop(now));                                 // contact page answers and countdowns, discovery history
  MS_PROF("rftools", rftools_loop(now));                               // noise floor samples, channel scan steps (MSUIRfTools.cpp)
  MS_PROF("radiotry", radio_try_loop(now));                             // Radio page: 60 s keep-or-revert after Save (MSUITools.cpp)
  MS_PROF("maploop", map_loop(now));                                   // map pack reload, downloads, pulses, follow (MSUIMap.cpp)
  if (!calibrating && now - last_status > 1000) { last_status = now; update_status(); MSBoard::subAdd("status", millis() - now); }

  if (radio_first()) return;

  // never rebuild lists under a finger, or right after a touch (that is what cancels taps and scrolls)
  bool quiet = !finger_down && now - last_touch_ms > 1500 && !kb_open && !calibrating;
  if (T->changeSeq() != last_seq) { last_seq = T->changeSeq(); list_dirty = true; }
  if (thread_due && !finger_down && !kb_open) {
    thread_due = false;
    if (cur_page == P_THREAD) { list_dirty = false; last_list_refresh = now; refresh_page(P_THREAD, true); }
    if (sent_ms) sent_ms = max(millis(), 1UL);   // this drawing is long too
  }
  if (quiet && list_dirty && is_list_page(cur_page) && now - last_list_refresh > 500) {
    list_dirty = false; last_list_refresh = now;
    uint32_t t = millis(); refresh_page(cur_page, true); MSBoard::secAdd(MSBoard::SEC_UI_REFRESH, millis() - t);
    MSBoard::subAdd(page_name(cur_page), millis() - t);
  }
  if (quiet && now - last_label_refresh > 2000) {
    last_label_refresh = now;
    if (!is_list_page(cur_page)) { uint32_t t = millis(); refresh_page(cur_page, false); MSBoard::secAdd(MSBoard::SEC_UI_REFRESH, millis() - t); }
  }
  { uint32_t t = millis(); lv_timer_handler(); MSBoard::secAdd(MSBoard::SEC_UI_DRAW, millis() - t); }
}

void injectTap(int x, int y, uint32_t hold_ms) { inj_x2 = -1; inj_x = x; inj_y = y; inj_until = millis() + hold_ms; }
void injectDrag(int x1, int y1, int x2, int y2, uint32_t ms) {
  inj_x = x1; inj_y = y1; inj_x2 = x2; inj_y2 = y2; inj_start = millis(); inj_len = ms ? ms : 1; inj_until = millis() + ms + 60;
}
MSTouch* touch() { return &TOUCH; }
MSDisplay* display() { return D; }
MSImu* imu() { return &IMU; }
void setTouchLog(bool on) { touch_log = on; }
void setImuLog(bool on) { imu_log = on; }

// Writes a screenshot strip over USB. HWCDC::write blocks while the computer reads and returns short once it has made no
// progress for its timeout (100 ms): then the reader went away and the rest of the frame is dropped, so a reader that
// stops half way never holds the radio for more than one strip. (A loop on availableForWrite() was tried and stalls:
// the buffer only drains while write() keeps the USB interrupt armed.)
static bool shot_write(const uint8_t* p, size_t n) { return Serial.write(p, n) == n; }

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
  bool aborted = false;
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
    if (!shot_write(buf->data, (size_t)stride * rows)) { aborted = true; break; }
  }
  lv_refr_set_disp_refreshing(disp_old);
  if (!aborted) Serial.println("\nEND");
  lv_draw_buf_destroy(buf);
}

}  // namespace MSUI

// distances in the radio's units (Settings > Display > Distances, MSUnits.h), the same steps as the app and site
namespace MSUI {
void fmt_dist_m(char* out, size_t n, double m) { MSUnits::dist(out, n, m); }
}   // namespace MSUI
