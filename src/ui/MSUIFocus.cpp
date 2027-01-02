// MeshSonar Firmware (GPL-3.0). Using every screen with keys (boards built with MS_KEY_NAV: ThinkNode M9, T-Deck).
//
// No page knows about keys. An arrow looks at what is on the screen right now, takes the nearest thing that answers a tap
// in that direction and puts an orange outline on it; OK then taps the middle of it, so the page runs the same code as
// for a finger. The menu key holds instead of tapping. Past the last thing in view the list scrolls.
//
// What counts: a visible object with a tap handler that a finger could really hit there (the same search LVGL does for a
// touch), smaller than most of the screen (the backdrops that close a sheet are left to the Back key).
#ifdef MS_KEY_NAV
#include "MSUIPriv.h"
#include "MSUIFocus.h"
#include <src/misc/lv_event_private.h>

namespace MSUI {

static lv_obj_t* f_obj = nullptr;       // the outlined thing
static lv_obj_t* f_ring = nullptr;
static bool f_on = false;               // keys are in use: the outline shows (a touch puts it away)
static const void* f_root = nullptr;    // what the outline moves in: a sheet, or the page
static int f_page = -1;
static lv_area_t f_area;                // where the outlined thing stood last
static bool f_area_ok = false;
struct Spot { lv_area_t a; bool ok; };
static Spot f_spot[P_COUNT];            // each page's last place
static const int RING = 3;

// ---- the tap or hold given to LVGL as if a finger did it. Counted in reads, not in time: a slow screen cannot lose it.
enum { TAP_NONE, TAP_WAIT, TAP_DOWN, TAP_UP };
static uint8_t tap_state = TAP_NONE; static bool tap_hold = false;
static int tap_x = 0, tap_y = 0; static uint32_t tap_since = 0;
static const uint32_t TAP_HOLD_MS = 650;   // LVGL's long press is 500 (MSUI.cpp)
bool focus_pointer(int& x, int& y, bool& down) {
  if (tap_state == TAP_NONE) return false;
  x = tap_x; y = tap_y; down = true;
  if (tap_state == TAP_WAIT) { tap_state = TAP_DOWN; tap_since = millis(); }
  else if (tap_state == TAP_DOWN) { if (!tap_hold || millis() - tap_since > TAP_HOLD_MS) { tap_state = TAP_UP; down = false; } }
  else { tap_state = TAP_NONE; return false; }
  return true;
}
static void tap(int x, int y, bool hold) { if (tap_state != TAP_NONE) return; tap_x = x; tap_y = y; tap_hold = hold; tap_state = TAP_WAIT; }
bool focus_busy() { return tap_state != TAP_NONE; }

// ---- what can be pressed
enum { ANS_NONE, ANS_HOLD, ANS_TAP };      // ANS_HOLD: only a long press does something (a message in a chat)
static int answer(lv_obj_t* o) {
  if (!lv_obj_has_flag(o, LV_OBJ_FLAG_CLICKABLE) || lv_obj_has_flag(o, KEY_SKIP) || lv_obj_has_state(o, LV_STATE_DISABLED)) return ANS_NONE;
  int r = ANS_NONE;
  for (uint32_t i = 0; i < lv_obj_get_event_count(o); i++) {
    uint32_t f = lv_obj_get_event_dsc(o, i)->filter & ~(uint32_t)LV_EVENT_PREPROCESS;
    if (f == LV_EVENT_ALL || f == LV_EVENT_CLICKED || f == LV_EVENT_SHORT_CLICKED || f == LV_EVENT_PRESSED || f == LV_EVENT_VALUE_CHANGED) return ANS_TAP;
    if (f == LV_EVENT_LONG_PRESSED) r = ANS_HOLD;
  }
  return r;
}
static bool answers(lv_obj_t* o) { return answer(o) != ANS_NONE; }
static bool shown(lv_obj_t* o) { for (; o; o = lv_obj_get_parent(o)) if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return false; return true; }
static bool in_view(lv_obj_t* o, lv_area_t& v) { lv_obj_get_coords(o, &v); return shown(o) && lv_obj_area_is_visible(o, &v) && lv_area_get_width(&v) > 2 && lv_area_get_height(&v) > 2; }
static bool too_big(lv_obj_t* o) { return lv_obj_get_width(o) * lv_obj_get_height(o) > DW * SH * 55 / 100; }
static lv_obj_t* at(int x, int y) {
  lv_point_t p = { x, y };
  lv_obj_t* top = lv_layer_top();
  for (int i = (int)lv_obj_get_child_count(top) - 1; i >= 0; i--) {
    lv_obj_t* c = lv_obj_get_child(top, i);
    if (c == toast_object()) continue;   // a banner is put away before the tap
    if (lv_obj_t* h = lv_indev_search_obj(c, &p)) return h;
  }
  return lv_indev_search_obj(lv_screen_active(), &p);
}
// a point where a tap reaches o and nothing else
static bool tap_point(lv_obj_t* o, int& x, int& y) {
  lv_area_t v; if (!in_view(o, v)) return false;
  int w = lv_area_get_width(&v), h = lv_area_get_height(&v);
  static const uint8_t AT[][2] = { { 50, 50 }, { 20, 50 }, { 80, 50 }, { 50, 15 }, { 50, 85 }, { 8, 20 }, { 92, 20 }, { 8, 85 }, { 92, 85 }, { 35, 50 }, { 65, 50 } };
  for (auto& k : AT) {
    x = v.x1 + (w - 1) * k[0] / 100; y = v.y1 + (h - 1) * k[1] / 100;
    lv_obj_t* hit = at(x, y);
    if (hit == o) return true;
    if (hit && lv_obj_has_flag(hit, KEY_SKIP) && lv_obj_get_event_count(hit) && lv_event_dsc_get_user_data(lv_obj_get_event_dsc(hit, 0)) == o) return true;   // corner_reach
  }
  return false;
}

// ---- the part of the screen the arrows move in
struct Roots { lv_obj_t* r[6]; int n; const void* key; bool modal; };
static void roots(Roots& R) {
  R.n = 0; R.modal = false; R.key = pages[cur_page];
  lv_obj_t* top = lv_layer_top();
  for (int i = (int)lv_obj_get_child_count(top) - 1; i >= 0 && !R.modal; i--) {
    lv_obj_t* c = lv_obj_get_child(top, i);
    if (c == f_ring || c == toast_object() || lv_obj_has_flag(c, LV_OBJ_FLAG_HIDDEN) || !lv_obj_has_flag(c, LV_OBJ_FLAG_CLICKABLE)) continue;
    if (lv_obj_get_width(c) * lv_obj_get_height(c) > DW * SH * 45 / 100) { R.r[0] = c; R.n = 1; R.key = c; R.modal = true; }
    else if (R.n < 2) R.r[R.n++] = c;      // a bar over the page (SOS): both can be reached
  }
  if (R.modal) return;
  if (lv_obj_t* k = compose_object()) { R.r[R.n++] = k; R.key = k; R.modal = true; return; }
  if (setup_box() && cur_page != P_HOME) { R.r[0] = setup_box(); R.n = 1; R.key = setup_box(); R.modal = true; return; }
  R.r[R.n++] = lv_screen_active();         // page, tabs and status strip; what a sheet covers fails the tap test
}
static bool under(lv_obj_t* o, lv_obj_t* anc) { for (; o; o = lv_obj_get_parent(o)) if (o == anc) return true; return false; }

static int room(lv_obj_t* s, int dx, int dy) {
  int r = dy > 0 ? lv_obj_get_scroll_bottom(s) : dy < 0 ? lv_obj_get_scroll_top(s) : dx > 0 ? lv_obj_get_scroll_right(s) : lv_obj_get_scroll_left(s);
  return r > 0 ? r : 0;
}
static bool scrolls(lv_obj_t* s, bool vert) {
  if (!lv_obj_has_flag(s, LV_OBJ_FLAG_SCROLLABLE) || !(lv_obj_get_scroll_dir(s) & (vert ? LV_DIR_VER : LV_DIR_HOR))) return false;
  return vert ? room(s, 0, 1) + room(s, 0, -1) > 1 : room(s, 1, 0) + room(s, -1, 0) > 1;
}
static lv_obj_t* scroller(lv_obj_t* o, bool vert) { for (o = o ? lv_obj_get_parent(o) : nullptr; o; o = lv_obj_get_parent(o)) if (scrolls(o, vert)) return o; return nullptr; }
static void biggest(lv_obj_t* o, bool vert, lv_obj_t*& best, int& size) {
  if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return;
  lv_area_t v;
  if (scrolls(o, vert) && in_view(o, v) && (int)lv_area_get_size(&v) > size && under(at((v.x1 + v.x2) / 2, (v.y1 + v.y2) / 2), o)) { best = o; size = lv_area_get_size(&v); }
  for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) biggest(lv_obj_get_child(o, i), vert, best, size);
}

// ---- choosing
struct Look { lv_area_t from; int dx, dy; lv_obj_t* in; lv_obj_t* skip; lv_obj_t* best; int cost; };
static int gap(int a1, int a2, int b1, int b2) { return b1 > a2 ? b1 - a2 : a1 > b2 ? a1 - b2 : 0; }
static bool inside(const lv_area_t& a, const lv_area_t& b) { return a.x1 >= b.x1 && a.x2 <= b.x2 && a.y1 >= b.y1 && a.y2 <= b.y2; }
// how far c is from the outlined thing in the arrow's direction; -1 = not in that direction
static int distance(const lv_area_t& F, const lv_area_t& c, int dx, int dy) {
  int fx = (F.x1 + F.x2) / 2, fy = (F.y1 + F.y2) / 2, cx = (c.x1 + c.x2) / 2, cy = (c.y1 + c.y2) / 2;
  bool nested = inside(c, F) || inside(F, c);
  if (dy) {
    int a = dy > 0 ? c.y1 - F.y2 : F.y1 - c.y2;                       // edge to edge
    if (dy > 0 ? cy <= fy : cy >= fy) return -1;
    int half = LV_MIN(lv_area_get_height(&F), lv_area_get_height(&c)) / 2;
    if (!nested && a < -half) return -1;                              // beside it, not above or below
    int dl = LV_ABS(c.x1 - F.x1), dc = LV_ABS(cx - fx);
    return LV_MAX(a, 0) * 4 + gap(F.x1, F.x2, c.x1, c.x2) * 6 + LV_MIN(dl, dc) + (nested ? 0 : 1);
  }
  int a = dx > 0 ? c.x1 - F.x2 : F.x1 - c.x2;
  if (dx > 0 ? cx <= fx : cx >= fx) return -1;
  int half = LV_MIN(lv_area_get_width(&F), lv_area_get_width(&c)) / 2, g = gap(F.y1, F.y2, c.y1, c.y2);
  if ((!nested && a < -half) || g > 40) return -1;
  return LV_MAX(a, 0) * 4 + g * 60 + LV_ABS(cy - fy) + (nested ? 0 : 1);
}
static void look(lv_obj_t* o, Look& L) {
  if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return;
  if (L.dy && RAIL && o == nav_object() && !under(L.skip, o)) return;   // the tabs at the side are reached sideways, not from above
  if (o != L.skip && answers(o) && !too_big(o)) {
    lv_area_t c; lv_obj_get_coords(o, &c); int x, y;
    int d = distance(L.from, c, L.dx, L.dy);
    lv_area_t v;
    // in the same list also what is scrolled out of sight; a thing in sight must be free to tap
    if (d >= 0 && (!L.best || d < L.cost) && (tap_point(o, x, y) || (L.in && !in_view(o, v) && shown(o)))) { L.best = o; L.cost = d; }
  }
  for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) look(lv_obj_get_child(o, i), L);
}
static bool in_list(lv_obj_t* o) {
  for (o = lv_obj_get_parent(o); o; o = lv_obj_get_parent(o)) if (lv_obj_has_flag(o, LV_OBJ_FLAG_SCROLLABLE) && (lv_obj_get_scroll_dir(o) & LV_DIR_VER) && lv_obj_get_scroll_dir(o) != LV_DIR_HOR) return true;
  return false;
}
struct Near { const lv_area_t* want; lv_obj_t* best; long cost; bool corner; };
static void nearest(lv_obj_t* o, Near& N) {
  if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return;
  int x, y; lv_area_t v;
  if (answers(o) && !too_big(o) && in_view(o, v)) {
    long c;
    if (N.want) {
      long ax = (v.x1 + v.x2) / 2 - (N.want->x1 + N.want->x2) / 2, ay = (v.y1 + v.y2) / 2 - (N.want->y1 + N.want->y2) / 2;
      c = ax * ax + ay * ay + 4L * LV_ABS(lv_area_get_width(&v) - lv_area_get_width(N.want));
    } else {   // a page never seen: its first thing under the header, the tabs and the Back arrow last
      c = v.y1 * 1000L + v.x1;
      if (!in_list(o)) c += 400000L;       // rows before chips and header buttons
      if (v.x2 < RAIL + 60 && v.y1 < 40) c += 400000L;
      if (nav_object() && under(o, nav_object())) c += 2000000L;
      if (v.y2 <= 18) c += 4000000L;       // the status strip
    }
    if ((!N.best || c < N.cost) && tap_point(o, x, y)) { N.best = o; N.cost = c; }
  }
  for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) nearest(lv_obj_get_child(o, i), N);
}

static void gone_cb(lv_event_t* e) { if (lv_event_get_current_target(e) == f_obj) f_obj = nullptr; }
static void keep_place() {
  if (!f_obj) return;
  lv_area_t v; if (!in_view(f_obj, v)) return;
  lv_obj_get_coords(f_obj, &f_area); f_area_ok = true;
  if (f_root == pages[f_page]) f_spot[f_page] = { f_area, true };
}
static void set(lv_obj_t* o) {
  if (o == f_obj) return;
  if (f_obj) lv_obj_remove_event_cb(f_obj, gone_cb);
  f_obj = o;
  if (o) lv_obj_add_event_cb(o, gone_cb, LV_EVENT_DELETE, nullptr);
}
static void ring_show() {
  lv_area_t v;
  if (!f_on || !f_obj || f_obj == compose_text() || map_key_view() || !in_view(f_obj, v)) { if (f_ring) lv_obj_add_flag(f_ring, LV_OBJ_FLAG_HIDDEN); return; }
  if (!f_ring) {
    f_ring = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(f_ring);
    lv_obj_remove_flag(f_ring, (lv_obj_flag_t)(LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE));
    lv_obj_set_style_border_width(f_ring, 2, 0);
  }
  lv_obj_set_style_border_color(f_ring, C(C_ACCENT), 0);
  int r = lv_obj_get_style_radius(f_obj, 0) + RING - 1;
  lv_area_t a = { LV_MAX(v.x1 - RING, 0), LV_MAX(v.y1 - RING, 0), LV_MIN(v.x2 + RING, DW - 1), LV_MIN(v.y2 + RING, SH - 1) };
  lv_obj_set_style_radius(f_ring, LV_MIN(r, 16), 0);
  lv_obj_set_pos(f_ring, a.x1, a.y1); lv_obj_set_size(f_ring, lv_area_get_width(&a), lv_area_get_height(&a));
  lv_obj_remove_flag(f_ring, LV_OBJ_FLAG_HIDDEN);
  if (lv_obj_get_index(f_ring) != (int)lv_obj_get_child_count(lv_layer_top()) - 1) lv_obj_move_foreground(f_ring);
}
static void find_place(const Roots& R, const lv_area_t* want) {
  Near N = { want, nullptr, 0, false };
  for (int i = 0; i < R.n; i++) nearest(R.r[i], N);
  set(N.best);
  if (f_obj) lv_obj_get_coords(f_obj, &f_area);
  f_area_ok = f_obj != nullptr;
}
// after a page change, a sheet that came or went, or a list that was made again
static void settle(const Roots& R) {
  if (R.key != f_root || f_page != cur_page) {
    static bool wrote = false;            // the writing screen was open
    bool back = f_page == cur_page && !wrote; wrote = compose_object() && compose_object() == R.key;
    set(nullptr); f_area_ok = false; f_root = R.key; f_page = cur_page;
    for (int i = 0; i < R.n; i++) lv_obj_update_layout(R.r[i]);
    lv_obj_t* first = R.modal ? (compose_object() == R.key ? compose_text() : setup_box() == R.key ? setup_focus() : pick_current()) : nullptr;
    int x, y;
    if (first && in_view(first, f_area)) { set(first); if (!tap_point(first, x, y) && first != compose_text()) set(nullptr); }
    const lv_area_t write = { RAIL + 80, SH - 40, RAIL + 180, SH - 10 };   // a chat: where the next message is written
    if (!f_obj) find_place(R, R.modal ? nullptr : cur_page == P_THREAD && !(back && f_spot[cur_page].ok) ? &write : f_spot[cur_page].ok ? &f_spot[cur_page].a : nullptr);
    return;
  }
  if (f_obj && shown(f_obj)) {
    static uint32_t looked = 0;
    if (millis() - looked < 200) return;
    looked = millis();
    int x, y; lv_area_t v;
    if (!in_view(f_obj, v) || tap_point(f_obj, x, y)) return;   // a sheet of the page may have come over it
    find_place(R, nullptr); return;
  }
  find_place(R, f_area_ok ? &f_area : nullptr);
}

static bool step(lv_obj_t* s, int dx, int dy) {
  int r = room(s, dx, dy); if (!r) return false;
  int by = (dy ? lv_obj_get_height(s) : lv_obj_get_width(s)) * 6 / 10; if (by > r) by = r;
  lv_obj_scroll_by(s, -dx * by, -dy * by, LV_ANIM_OFF);
  lv_obj_update_layout(s);
  return true;
}
static void move(int dx, int dy) {
  Roots R; roots(R); settle(R);
  lv_obj_t* s = scroller(f_obj, dy != 0);
  if (!f_obj) { int size = 0; for (int i = 0; i < R.n && !s; i++) biggest(R.r[i], dy != 0, s, size); if (s) step(s, dx, dy); return; }
  Look L; lv_obj_get_coords(f_obj, &L.from); L.dx = dx; L.dy = dy; L.skip = f_obj; L.best = nullptr; L.cost = 0;
  if (s) {
    L.in = s; look(s, L);
    if (L.best) {
      lv_area_t c, a; lv_obj_get_coords(L.best, &c); lv_obj_get_coords(s, &a);
      int off = dy > 0 ? c.y2 - a.y2 : dy < 0 ? a.y1 - c.y1 : dx > 0 ? c.x2 - a.x2 : a.x1 - c.x1;
      int span = dy ? lv_area_get_height(&a) : lv_area_get_width(&a);
      if (off > span * 7 / 10 && step(s, dx, dy)) return;   // a long text between here and there: read it first
      set(L.best); lv_obj_scroll_to_view_recursive(L.best, LV_ANIM_OFF); lv_obj_update_layout(s); keep_place(); return;
    }
    if (step(s, dx, dy)) return;
  }
  L.in = nullptr;
  lv_obj_t* text = nullptr;               // the outline is on a header or a tab: the page's own list may still have to move
  if (!s && dy) { int size = 0; for (int i = 0; i < R.n; i++) biggest(R.r[i], true, text, size); if (text && !room(text, 0, dy)) text = nullptr; }
  lv_area_t v;
  if (!in_view(f_obj, v)) {               // the list was read past the outline: start from the edge we are at
    lv_area_t a; lv_obj_get_coords(s ? s : f_obj, &a);
    L.from = a; if (dy > 0) L.from.y1 = a.y2 - 1; else if (dy < 0) L.from.y2 = a.y1 + 1;
  }
  for (int i = 0; i < R.n; i++) look(R.r[i], L);
  if (text) {
    lv_area_t c; lv_obj_get_coords(text, &v);
    bool ahead = (dy > 0) == (v.y1 + v.y2 > L.from.y1 + L.from.y2);   // from a header down into it, from a foot bar up into it
    bool read = !L.best;                                              // move the list, not the outline
    if (L.best && ahead) { lv_obj_get_coords(L.best, &c); read = !under(L.best, text) && (dy > 0 ? c.y2 > v.y1 + 4 : c.y1 < v.y2 - 4); }
    else if (L.best) { Near N = { nullptr, nullptr, 0, false }; nearest(text, N); read = !N.best; }   // only words in it: back to their start first
    if (read) { step(text, dx, dy); return; }
  }
  if (L.best) { set(L.best); lv_obj_scroll_to_view_recursive(L.best, LV_ANIM_OFF); keep_place(); }
}
static void press(bool hold) {
  Roots R; roots(R); settle(R);
  lv_area_t v; int x, y;
  if (f_obj && !in_view(f_obj, v)) { find_place(R, nullptr); return; }   // scrolled away from it: show where OK would go
  if (!f_obj || !tap_point(f_obj, x, y)) return;
  if (hold_key(f_obj)) return;
  keep_place();
  toast_away(x, y);
  if (answer(f_obj) == ANS_HOLD) { lv_obj_send_event(f_obj, LV_EVENT_LONG_PRESSED, nullptr); return; }   // a message: OK opens its menu too, at once
  tap(x, y, hold);
}
// Back: the arrow or the cross of what lies on top, or its backdrop. page: also a page's own arrow.
static bool sign(lv_obj_t* o, bool words) {
  if (!answers(o) || !lv_obj_get_child_count(o)) return false;
  lv_obj_t* l = lv_obj_get_child(o, 0);
  if (!lv_obj_check_type(l, &lv_label_class)) return false;
  const char* t = lv_label_get_text(l);
  return words ? !strcmp(t, "Cancel") || !strcmp(t, "Revert") : !strcmp(t, LV_SYMBOL_LEFT) || !strcmp(t, LV_SYMBOL_CLOSE);
}
static lv_obj_t* find_back(lv_obj_t* o, bool words) {
  if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return nullptr;
  int x, y; if (sign(o, words) && tap_point(o, x, y)) return o;
  for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) if (lv_obj_t* h = find_back(lv_obj_get_child(o, i), words)) return h;
  return nullptr;
}
bool sheet_back(bool page) {
  Roots R; roots(R);
  if (!R.modal && !page) return false;
  lv_obj_t* r = R.modal ? R.r[0] : lv_screen_active();
  lv_obj_t* b = find_back(r, false); if (!b && R.modal) b = find_back(r, true);
  if (!b && R.modal && answers(r)) b = r;
  if (!b) return false;
  lv_obj_send_event(b, LV_EVENT_CLICKED, nullptr);
  return true;
}
lv_obj_t* focus_at(int x, int y) { return at(x, y); }
static bool slide(int dx) {
  if (!dx || !f_obj || !lv_obj_check_type(f_obj, &lv_slider_class)) return false;
  int lo = lv_slider_get_min_value(f_obj), hi = lv_slider_get_max_value(f_obj), v = lv_slider_get_value(f_obj) + dx * LV_MAX((hi - lo) / 10, 1);
  lv_slider_set_value(f_obj, LV_CLAMP(lo, v, hi), LV_ANIM_OFF);
  lv_obj_send_event(f_obj, LV_EVENT_VALUE_CHANGED, nullptr);
  return true;
}

void focus_touch() { f_on = false; if (f_ring) lv_obj_add_flag(f_ring, LV_OBJ_FLAG_HIDDEN); }
bool focus_on() { return f_on; }
void focus_show() { f_on = true; }
lv_obj_t* focus_object() { return f_on ? f_obj : nullptr; }
void focus_set(lv_obj_t* o) { Roots R; roots(R); settle(R); set(o); keep_place(); }
void focus_first(lv_obj_t* in) {
  Roots R; roots(R); settle(R); lv_obj_update_layout(in);
  Near N = { nullptr, nullptr, 0, false }; nearest(in, N);
  if (N.best) { set(N.best); keep_place(); }
}
void focus_restart() { f_root = nullptr; }      // the screens were made again
bool focus_can(lv_obj_t* o) { int x, y; return answers(o) && !too_big(o) && tap_point(o, x, y); }

// Arrows, OK and the menu key. The first key only shows where the outline is.
bool focus_key(uint8_t c) {
  bool first = !f_on; f_on = true;
  if (focus_busy()) return true;
  if (first && f_page != cur_page) f_root = nullptr;
  if (first) { Roots R; roots(R); settle(R); if (f_obj && f_obj != compose_text()) { ring_show(); return true; } }
  switch (c) {
    case K_LEFT: if (!slide(-1)) move(-1, 0); break;
    case K_RIGHT: if (!slide(1)) move(1, 0); break;
    case K_UP: move(0, -1); break;
    case K_DOWN: move(0, 1); break;
    case K_OK: press(false); break;
    case K_MENU: press(true); break;
    default: return false;
  }
  ring_show();
  return true;
}
// every turn of the screen loop: the outline follows what it is on
void focus_loop() {
  if (!f_on) return;
  if (!focus_busy()) { Roots R; roots(R); settle(R); }
  ring_show();
}

}  // namespace MSUI
#endif
