// Apps: the app list (installed apps and the MeshSonar catalog), the running app's screen, and the Lua `ui` library.
//
// The app's widgets are kept as a small model in the app's own memory arena and drawn from it by app_ui_tick (an LVGL
// timer, never inside a touch event), so an app can clear or rebuild its screen from a button press, the screen can be
// rotated while the app runs, and closing the app frees everything at once.
#include "MSUIPriv.h"
#include "lua/MSApps.h"
#include "lua/MSLuaHost.h"
#include "MSWifi.h"

namespace MSUI {

using namespace MSApps;

// ------------------------------------------------------------------ widget model
enum WType : uint8_t { W_LABEL, W_BUTTON, W_BAR, W_CHART, W_LIST };
struct WItem { char* title; char* sub; char* right; char* tag; uint8_t color; };
struct Widget {
  uint8_t type, size, color, width;
  bool dirty, hidden, line;
  int fn;                      // registry ref: button press / list tap
  char* text;                  // label and button text, bar and chart caption, list "empty" text
  float value, max;            // bar
  int32_t* vals; uint16_t nvals, h; float vmax;   // chart (values x10); chart and list height
  int32_t none[2];             // empty points when the chart has no values (LVGL 9.2 bar charts divide by count-1: never fewer than 2)
  WItem* items; uint16_t nitems;
  lv_obj_t *obj, *a, *b;       // drawn objects (null until drawn)
  lv_chart_series_t* ser;
};
static const int MAX_W = 40, MAX_ITEMS = 60;
static Widget* W = nullptr;
static int nw = 0;
static char* app_title = nullptr;
static bool title_dirty = true, struct_dirty = true;
static uint8_t ui_gen = 1;     // changes on ui.clear and when the app closes; widget handles carry it
static uint32_t run_gen = 1;   // changes when the app closes (pending prompts and dialogs check it)

static lv_obj_t *a_body = nullptr, *a_title = nullptr, *a_sub = nullptr, *a_hide = nullptr;

static const uint32_t COLORS[] = { C_TEXT, C_MUTED, C_ACCENT, C_BEACON, C_DANGER };
static const char* const COLOR_NAMES[] = { "text", "muted", "accent", "warn", "danger" };
static const char* const SIZE_NAMES[] = { "small", "normal", "big", "huge" };
static const char* const WIDTH_NAMES[] = { "full", "half", "third" };
static const lv_font_t* font_of(uint8_t s) { return s == 0 ? &ms_font_11 : s == 2 ? &ms_font_15b : s == 3 ? &ms_font_22c : &ms_font_13; }

static int iw() { return SW - 12; }
static int w_px(uint8_t w) { return w == 1 ? (iw() - 6) / 2 : w == 2 ? (iw() - 12) / 3 : iw(); }
static uint32_t accent_of(uint8_t c) { return COLORS[c == 0 ? 2 : c]; }

static void free_items(Widget& w) {
  for (int i = 0; i < w.nitems; i++) { Host::dealloc(w.items[i].title); Host::dealloc(w.items[i].sub); Host::dealloc(w.items[i].right); Host::dealloc(w.items[i].tag); }
  Host::dealloc(w.items); w.items = nullptr; w.nitems = 0;
}

void app_ui_reset() {
  if (a_body) lv_obj_clean(a_body);   // objects first: a chart reads its values from the arena
  W = nullptr; nw = 0; app_title = nullptr;
  ui_gen++; if (!ui_gen) ui_gen = 1;
  run_gen++;
  struct_dirty = true; title_dirty = true;
}

// ------------------------------------------------------------------ drawing
static void w_click(lv_event_t* e);
static void row_click(lv_event_t* e);

static lv_obj_t* app_row(lv_obj_t* list, int width, const WItem& it, lv_event_cb_t cb, intptr_t ud) {
  lv_obj_t* r = box(list, width, 40, NONE);
  pressable(r);
  lv_obj_set_style_border_side(r, LV_BORDER_SIDE_BOTTOM, 0);
  lv_obj_set_style_border_color(r, C(C_SURF_HI), 0);
  lv_obj_set_style_border_width(r, 1, 0);
  if (cb) lv_obj_add_event_cb(r, cb, LV_EVENT_SHORT_CLICKED, (void*)ud);
  int x = 8;
  if (it.tag && it.tag[0]) {
    lv_obj_t* tg = box(r, 30, 28, C_SURF_HI, 6);
    lv_obj_align(tg, LV_ALIGN_LEFT_MID, 6, 0);
    lv_obj_t* tl = label(tg, &ms_font_11, COLORS[it.color], it.tag); lv_obj_center(tl);
    x = 44;
  }
  int rw = it.right && it.right[0] ? 64 : 0;
  int tw = width - x - rw - 8;
  bool two = it.sub && it.sub[0];
  lv_obj_t* t = label(r, &ms_font_13, it.tag && it.tag[0] ? C_TEXT : COLORS[it.color], it.title ? it.title : "");
  lv_obj_set_width(t, tw); lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
  lv_obj_align(t, two ? LV_ALIGN_TOP_LEFT : LV_ALIGN_LEFT_MID, x, two ? 3 : 0);
  if (two) {
    lv_obj_t* s = label(r, &ms_font_11, C_MUTED, it.sub);
    lv_obj_set_width(s, tw); lv_label_set_long_mode(s, LV_LABEL_LONG_DOT);
    lv_obj_align(s, LV_ALIGN_BOTTOM_LEFT, x, -4);
  }
  if (rw) {
    lv_obj_t* rl = label(r, &ms_font_11, it.tag && it.tag[0] ? C_ACCENT : C_MUTED, it.right);
    lv_obj_set_width(rl, rw - 4); lv_label_set_long_mode(rl, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(rl, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_align(rl, LV_ALIGN_RIGHT_MID, -8, 0);
  }
  return r;
}

static void list_fill(Widget& w, int idx) {
  lv_obj_clean(w.obj);
  int n = w.nitems < MAX_ITEMS ? w.nitems : MAX_ITEMS;
  for (int i = 0; i < n; i++) app_row(w.obj, iw(), w.items[i], row_click, (intptr_t)((idx << 8) | (i & 0xFF)));
  if (n == 0) {
    lv_obj_t* l = label(w.obj, &ms_font_11, C_MUTED, w.text ? w.text : "Nothing to show yet.");
    lv_obj_set_width(l, iw() - 16); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_pad_all(l, 8, 0);
  }
}

static void bar_text(Widget& w) {
  char v[24];
  if (w.max == 100) snprintf(v, sizeof(v), "%.0f %%", w.value);
  else if (fabsf(w.value - roundf(w.value)) < 0.05f && fabsf(w.max - roundf(w.max)) < 0.05f) snprintf(v, sizeof(v), "%.0f / %.0f", w.value, w.max);
  else snprintf(v, sizeof(v), "%.1f / %.1f", w.value, w.max);
  lv_label_set_text(w.b, v);
  float mx = w.max > 0 ? w.max : 1;
  int pm = (int)(w.value * 1000 / mx); pm = pm < 0 ? 0 : pm > 1000 ? 1000 : pm;
  lv_bar_set_value(w.a, pm, LV_ANIM_OFF);
  lv_label_set_text(lv_obj_get_child(w.obj, 0), w.text ? w.text : "");
}

static void chart_apply(Widget& w) {
  lv_label_set_text(lv_obj_get_child(w.obj, 0), w.text ? w.text : "");
  float mx = w.vmax, mn = 0;
  if (mx <= 0) { mx = 1; for (int i = 0; i < w.nvals; i++) if (w.vals[i] / 10.0f > mx) mx = w.vals[i] / 10.0f; }
  for (int i = 0; i < w.nvals; i++) if (w.vals[i] / 10.0f < mn) mn = w.vals[i] / 10.0f;
  w.none[0] = w.none[1] = LV_CHART_POINT_NONE;
  lv_chart_set_ext_y_array(w.a, w.ser, w.nvals ? w.vals : w.none);   // array first: with an array set, the count never reallocates
  lv_chart_set_point_count(w.a, w.nvals >= 2 ? w.nvals : 2);   // values are padded to 2 (see chart_values)
  lv_chart_set_range(w.a, LV_CHART_AXIS_PRIMARY_Y, (int32_t)(mn * 10), (int32_t)(mx * 10));
  lv_chart_refresh(w.a);
}

static void draw(int i) {
  Widget& w = W[i];
  int px = w_px(w.width);
  switch (w.type) {
    case W_LABEL: {
      w.obj = label(a_body, font_of(w.size), COLORS[w.color], w.text ? w.text : "");
      lv_obj_set_width(w.obj, px); lv_label_set_long_mode(w.obj, LV_LABEL_LONG_WRAP);
      break;
    }
    case W_BUTTON: {
      bool acc = w.color == 2, dan = w.color == 4;
      w.obj = button(a_body, px, 38, acc ? C_ACCENT : dan ? C_DANGER : C_SURF_HI, acc ? C_ON_ACCENT : dan ? C_BG : C_TEXT, w.text ? w.text : "", w_click, (void*)(intptr_t)i);
      lv_obj_t* l = lv_obj_get_child(w.obj, 0);
      lv_obj_set_width(l, px - 10); lv_label_set_long_mode(l, LV_LABEL_LONG_DOT); lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
      lv_obj_center(l);
      break;
    }
    case W_BAR: {
      w.obj = card(a_body, px, 46);
      lv_obj_t* cap = label(w.obj, &ms_font_11, C_MUTED, "");
      lv_obj_set_width(cap, px - 96); lv_label_set_long_mode(cap, LV_LABEL_LONG_DOT);
      lv_obj_align(cap, LV_ALIGN_TOP_LEFT, 8, 5);
      w.b = label(w.obj, &ms_font_13, C_TEXT, "");
      lv_obj_align(w.b, LV_ALIGN_TOP_RIGHT, -8, 3);
      w.a = lv_bar_create(w.obj);
      lv_obj_set_size(w.a, px - 18, 8);
      lv_obj_align(w.a, LV_ALIGN_BOTTOM_MID, 0, -8);
      lv_bar_set_range(w.a, 0, 1000);
      lv_obj_set_style_bg_color(w.a, C(C_SURF_HST), LV_PART_MAIN);
      lv_obj_set_style_bg_color(w.a, C(accent_of(w.color)), LV_PART_INDICATOR);
      lv_obj_set_style_anim_duration(w.a, 0, 0);
      bar_text(w);
      break;
    }
    case W_CHART: {
      w.obj = card(a_body, px, w.h);
      lv_obj_t* cap = label(w.obj, &ms_font_11, C_MUTED, "");
      lv_obj_set_width(cap, px - 16); lv_label_set_long_mode(cap, LV_LABEL_LONG_DOT);
      lv_obj_align(cap, LV_ALIGN_TOP_LEFT, 8, 4);
      w.a = lv_chart_create(w.obj);
      lv_obj_set_size(w.a, px - 14, w.h - 26);
      lv_obj_align(w.a, LV_ALIGN_BOTTOM_MID, 0, -5);
      lv_obj_set_style_bg_opa(w.a, LV_OPA_TRANSP, 0);
      lv_obj_set_style_border_width(w.a, 0, 0);
      lv_obj_set_style_pad_all(w.a, 0, 0);
      lv_obj_set_style_pad_column(w.a, 1, 0);
      lv_obj_set_style_radius(w.a, 0, 0);
      lv_chart_set_div_line_count(w.a, 0, 0);
      lv_chart_set_type(w.a, w.line ? LV_CHART_TYPE_LINE : LV_CHART_TYPE_BAR);
      lv_obj_set_style_size(w.a, 0, 0, LV_PART_INDICATOR);
      lv_obj_set_style_line_width(w.a, 2, LV_PART_ITEMS);
      lv_obj_remove_flag(w.a, LV_OBJ_FLAG_CLICKABLE);
      w.ser = lv_chart_add_series(w.a, C(accent_of(w.color)), LV_CHART_AXIS_PRIMARY_Y);
      chart_apply(w);
      break;
    }
    case W_LIST: {
      w.obj = scroll_list(a_body, iw(), w.h);
      lv_obj_set_style_bg_color(w.obj, C(C_SURF), 0);
      lv_obj_set_style_bg_opa(w.obj, LV_OPA_COVER, 0);
      lv_obj_set_style_radius(w.obj, 8, 0);
      lv_obj_set_style_clip_corner(w.obj, true, 0);
      list_fill(w, i);
      break;
    }
  }
  if (w.hidden) lv_obj_add_flag(w.obj, LV_OBJ_FLAG_HIDDEN);
  w.dirty = false;
}

static void update(int i) {
  Widget& w = W[i];
  w.dirty = false;
  if (!w.obj) return;
  if (w.hidden) lv_obj_add_flag(w.obj, LV_OBJ_FLAG_HIDDEN); else lv_obj_remove_flag(w.obj, LV_OBJ_FLAG_HIDDEN);
  switch (w.type) {
    case W_LABEL: lv_label_set_text(w.obj, w.text ? w.text : ""); lv_obj_set_style_text_color(w.obj, C(COLORS[w.color]), 0); break;
    case W_BUTTON: lv_label_set_text(lv_obj_get_child(w.obj, 0), w.text ? w.text : ""); break;
    case W_BAR: bar_text(w); lv_obj_set_style_bg_color(w.a, C(accent_of(w.color)), LV_PART_INDICATOR); break;
    case W_CHART: lv_chart_set_series_color(w.a, w.ser, C(accent_of(w.color))); chart_apply(w); break;
    case W_LIST: {
      int32_t sy = lv_obj_get_scroll_y(w.obj);
      list_fill(w, i);
      lv_obj_update_layout(w.obj);
      lv_obj_scroll_to_y(w.obj, sy, LV_ANIM_OFF);
      break;
    }
  }
}

static bool finger_down() {
  lv_indev_t* in = lv_indev_get_next(nullptr);
  return in && lv_indev_get_state(in) == LV_INDEV_STATE_PRESSED;
}

static void draw_status_panel();

void app_ui_tick() {
  if (!a_body) return;
  if (title_dirty && a_title) {
    const Info* in = current();
    lv_label_set_text(a_title, app_title ? app_title : in ? in->name : "App");
    if (a_hide) { if (running()) lv_obj_remove_flag(a_hide, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(a_hide, LV_OBJ_FLAG_HIDDEN); }
    title_dirty = false;
  }
  bool live = running() && W;
  if (struct_dirty) {
    if (finger_down()) return;   // never rebuild under a finger (it cancels the tap or the scroll)
    int32_t sy = lv_obj_get_scroll_y(a_body);
    lv_obj_clean(a_body);
    if (W) for (int i = 0; i < nw; i++) { W[i].obj = W[i].a = W[i].b = nullptr; }
    if (live) { for (int i = 0; i < nw; i++) draw(i); }
    else draw_status_panel();
    lv_obj_update_layout(a_body);
    lv_obj_scroll_to_y(a_body, sy, LV_ANIM_OFF);
    struct_dirty = false;
    return;
  }
  if (!live) return;
  for (int i = 0; i < nw; i++) {
    if (!W[i].dirty) continue;
    if (W[i].type == W_LIST && finger_down()) continue;   // rows are rebuilt: wait for the finger to lift
    update(i);
  }
}

void app_ui_state() { struct_dirty = true; title_dirty = true; }

void app_toast(const char* title, const char* text) { toast(title, text, -1); }

// ------------------------------------------------------------------ the ui library
struct Handle { uint16_t idx; uint8_t gen; };
static const char* MT = "msui.widget";

static Widget& check_w(lua_State* L, int arg) {
  Handle* h = (Handle*) luaL_checkudata(L, arg, MT);
  if (!W || h->gen != ui_gen || h->idx >= nw) luaL_error(L, "this widget was removed by ui.clear()");
  return W[h->idx];
}

static void set_text(lua_State* L, char*& dst, int arg) {
  size_t n; const char* s = luaL_tolstring(L, arg, &n);
  if (n > 400) n = 400;
  char* p = Host::dup(s, n);
  if (!p) luaL_error(L, "not enough memory");
  lua_pop(L, 1);
  Host::dealloc(dst);
  dst = p;
}

static uint8_t opt_enum(lua_State* L, int opts, const char* key, const char* const* names, int n, uint8_t dflt) {
  if (lua_type(L, opts) != LUA_TTABLE) return dflt;
  lua_getfield(L, opts, key);
  uint8_t r = dflt;
  if (lua_type(L, -1) == LUA_TSTRING) {
    const char* s = lua_tostring(L, -1);
    bool found = false;
    for (int i = 0; i < n; i++) if (!strcmp(s, names[i])) { r = i; found = true; }
    if (!found) {
      char all[64] = ""; for (int i = 0; i < n; i++) { if (i) strlcat(all, ", ", sizeof(all)); strlcat(all, names[i], sizeof(all)); }
      luaL_error(L, "%s must be one of: %s", key, all);
    }
  }
  lua_pop(L, 1);
  return r;
}
static lua_Integer opt_int(lua_State* L, int opts, const char* key, lua_Integer dflt) {
  if (lua_type(L, opts) != LUA_TTABLE) return dflt;
  lua_getfield(L, opts, key);
  lua_Integer r = lua_isnumber(L, -1) ? (lua_Integer) lua_tonumber(L, -1) : dflt;
  lua_pop(L, 1);
  return r;
}
static bool opt_bool(lua_State* L, int opts, const char* key, bool dflt) {
  if (lua_type(L, opts) != LUA_TTABLE) return dflt;
  lua_getfield(L, opts, key);
  bool r = lua_isnil(L, -1) ? dflt : lua_toboolean(L, -1);
  lua_pop(L, 1);
  return r;
}

// the handle is pushed on the stack; returns the new widget
static Widget& new_w(lua_State* L, WType t, int opts) {
  if (!W) luaL_error(L, "the screen is not ready");
  if (nw >= MAX_W) luaL_error(L, "an app screen holds at most %d widgets (use ui.clear())", MAX_W);
  uint8_t color = opt_enum(L, opts, "color", COLOR_NAMES, 5, 0);
  uint8_t width = opt_enum(L, opts, "width", WIDTH_NAMES, 3, 0);
  uint8_t size = opt_enum(L, opts, "size", SIZE_NAMES, 4, 1);
  Handle* h = (Handle*) lua_newuserdatauv(L, sizeof(Handle), 0);
  h->idx = nw; h->gen = ui_gen;
  luaL_setmetatable(L, MT);
  Widget& w = W[nw];
  memset(&w, 0, sizeof(w));
  w.type = t; w.fn = LUA_NOREF; w.color = color; w.width = width; w.size = size;
  nw++;
  struct_dirty = true;
  return w;
}

static int ui_title(lua_State* L) { set_text(L, app_title, 1); title_dirty = true; return 0; }

static int ui_clear(lua_State* L) {
  (void)L;
  for (int i = 0; i < nw; i++) {
    Widget& w = W[i];
    if (w.type == W_CHART && w.a) { lv_obj_delete(w.a); w.a = nullptr; }   // it reads the values about to be freed (never a button: safe in an event)
    Host::unref(L, w.fn);
    Host::dealloc(w.text); Host::dealloc(w.vals); free_items(w);
  }
  nw = 0;
  ui_gen++; if (!ui_gen) ui_gen = 1;
  struct_dirty = true;
  return 0;
}

static int ui_label(lua_State* L) {
  Widget& w = new_w(L, W_LABEL, 2);
  set_text(L, w.text, 1);
  return 1;
}

static int ui_button(lua_State* L) {
  luaL_checktype(L, 2, LUA_TFUNCTION);
  Widget& w = new_w(L, W_BUTTON, 3);
  set_text(L, w.text, 1);
  w.fn = Host::ref(L, 2);
  return 1;
}

static int ui_bar(lua_State* L) {
  Widget& w = new_w(L, W_BAR, 4);
  set_text(L, w.text, 1);
  w.value = (float) luaL_optnumber(L, 2, 0);
  w.max = (float) luaL_optnumber(L, 3, 100);
  return 1;
}

static void chart_values(lua_State* L, Widget& w, int arg) {
  luaL_checktype(L, arg, LUA_TTABLE);
  int n = (int) lua_rawlen(L, arg);
  if (n > 120) n = 120;
  int32_t* v = n ? (int32_t*) Host::alloc(sizeof(int32_t) * (n < 2 ? 2 : n)) : nullptr;   // one value: a second, empty point follows
  if (n && !v) luaL_error(L, "not enough memory");
  for (int i = 0; i < n; i++) {
    lua_rawgeti(L, arg, i + 1);
    double d = lua_tonumber(L, -1);
    lua_pop(L, 1);
    v[i] = (int32_t)(d * 10);
  }
  if (n == 1) v[1] = LV_CHART_POINT_NONE;
  if (w.obj && w.a && w.ser) {   // the chart must not read the old array after it is freed
    w.none[0] = w.none[1] = LV_CHART_POINT_NONE;
    lv_chart_set_ext_y_array(w.a, w.ser, n ? v : w.none);
    lv_chart_set_point_count(w.a, n >= 2 ? n : 2);
  }
  Host::dealloc(w.vals);
  w.vals = v; w.nvals = n;
}

static int ui_chart(lua_State* L) {
  luaL_checktype(L, 1, LUA_TTABLE);
  Widget& w = new_w(L, W_CHART, 2);
  int h = (int) opt_int(L, 2, "height", 90);
  w.h = h < 50 ? 50 : h > 200 ? 200 : h;
  w.vmax = (float) opt_int(L, 2, "max", 0);
  w.line = opt_bool(L, 2, "line", false);
  if (lua_type(L, 2) == LUA_TTABLE) { lua_getfield(L, 2, "caption"); if (!lua_isnil(L, -1)) set_text(L, w.text, lua_gettop(L)); lua_pop(L, 1); }
  chart_values(L, w, 1);
  return 1;
}

static char* item_field(lua_State* L, int t, const char* k) {
  lua_getfield(L, t, k);
  char* r = nullptr;
  if (!lua_isnil(L, -1)) {
    size_t n; const char* s = luaL_tolstring(L, -1, &n);
    if (n > 120) n = 120;
    r = Host::dup(s, n);
    lua_pop(L, 1);
    if (!r) luaL_error(L, "not enough memory");
  }
  lua_pop(L, 1);
  return r;
}

static void list_items(lua_State* L, Widget& w, int arg) {
  luaL_checktype(L, arg, LUA_TTABLE);
  int n = (int) lua_rawlen(L, arg);
  if (n > MAX_ITEMS) n = MAX_ITEMS;
  free_items(w);
  if (!n) return;
  w.items = (WItem*) Host::alloc(sizeof(WItem) * n);
  if (!w.items) luaL_error(L, "not enough memory");
  memset(w.items, 0, sizeof(WItem) * n);
  for (int i = 0; i < n; i++) {
    w.nitems = i + 1;
    lua_rawgeti(L, arg, i + 1);
    int t = lua_gettop(L);
    WItem& it = w.items[i];
    if (lua_type(L, t) == LUA_TTABLE) {
      it.title = item_field(L, t, "title"); it.sub = item_field(L, t, "sub");
      it.right = item_field(L, t, "right"); it.tag = item_field(L, t, "tag");
      it.color = opt_enum(L, t, "color", COLOR_NAMES, 5, 0);
    } else {
      size_t sn; const char* s = luaL_tolstring(L, t, &sn);
      if (sn > 120) sn = 120;
      it.title = Host::dup(s, sn);
      lua_pop(L, 1);
      if (!it.title) luaL_error(L, "not enough memory");
    }
    lua_pop(L, 1);
  }
}

static int ui_list(lua_State* L) {
  Widget& w = new_w(L, W_LIST, 1);
  int h = (int) opt_int(L, 1, "height", 160);
  w.h = h < 44 ? 44 : h > 400 ? 400 : h;
  if (lua_type(L, 1) == LUA_TTABLE) {
    lua_getfield(L, 1, "empty"); if (!lua_isnil(L, -1)) set_text(L, w.text, lua_gettop(L)); lua_pop(L, 1);
    lua_getfield(L, 1, "items"); if (lua_type(L, -1) == LUA_TTABLE) list_items(L, w, lua_gettop(L)); lua_pop(L, 1);
    lua_getfield(L, 1, "on_tap"); if (lua_type(L, -1) == LUA_TFUNCTION) w.fn = Host::ref(L, lua_gettop(L)); lua_pop(L, 1);
  }
  return 1;
}

// prompt and confirm run their callback later; a closed or restarted app ignores it
static int prompt_ref = LUA_NOREF, confirm_ref = LUA_NOREF;
static uint32_t prompt_gen = 0, confirm_gen = 0;
static int push_str(lua_State* L, void* c) { lua_pushstring(L, (const char*)c); return 1; }
static int push_bool(lua_State* L, void* c) { lua_pushboolean(L, c != nullptr); return 1; }
static void prompt_done(const char* text) {
  if (prompt_gen != run_gen || !running()) return;
  int r = prompt_ref; prompt_ref = LUA_NOREF; prompt_gen = 0;
  Host::callRef(r, push_str, (void*)text);
}
static void confirm_done(bool yes, void* ud) {
  (void)ud;
  if (confirm_gen != run_gen || !running()) return;
  int r = confirm_ref; confirm_ref = LUA_NOREF; confirm_gen = 0;
  Host::callRef(r, push_bool, yes ? (void*)1 : nullptr);
}

static int ui_prompt(lua_State* L) {
  const char* title = luaL_checkstring(L, 1);
  const char* init = luaL_optstring(L, 2, "");
  luaL_checktype(L, 3, LUA_TFUNCTION);
  if (prompt_gen == run_gen) Host::unref(L, prompt_ref);
  prompt_ref = Host::ref(L, 3); prompt_gen = run_gen;
  promptText(title, init, prompt_done);
  return 0;
}

static int ui_confirm(lua_State* L) {
  const char* title = luaL_checkstring(L, 1);
  const char* text = luaL_optstring(L, 2, "");
  luaL_checktype(L, 3, LUA_TFUNCTION);
  if (confirm_gen == run_gen) Host::unref(L, confirm_ref);
  confirm_ref = Host::ref(L, 3); confirm_gen = run_gen;
  askYesNo(title, text, "Yes", "No", confirm_done, nullptr, 0);
  return 0;
}

static int ui_toast(lua_State* L) {
  const char* text = luaL_checkstring(L, 1);
  const Info* in = current();
  toast(luaL_optstring(L, 2, in ? in->name : "App"), text, -1);
  return 0;
}

static int ui_width(lua_State* L) { lua_pushinteger(L, iw()); return 1; }
static int ui_portrait(lua_State* L) { lua_pushboolean(L, portrait()); return 1; }

// widget methods
static int wm_set(lua_State* L) {
  Widget& w = check_w(L, 1);
  switch (w.type) {
    case W_LABEL: case W_BUTTON: set_text(L, w.text, 2); break;
    case W_BAR:
      w.value = (float) luaL_checknumber(L, 2);
      if (!lua_isnoneornil(L, 3)) w.max = (float) luaL_checknumber(L, 3);
      if (!lua_isnoneornil(L, 4)) set_text(L, w.text, 4);
      break;
    case W_CHART:
      chart_values(L, w, 2);
      if (!lua_isnoneornil(L, 3)) set_text(L, w.text, 3);
      break;
    case W_LIST: list_items(L, w, 2); break;
  }
  w.dirty = true;
  lua_settop(L, 1);
  return 1;
}
static int wm_color(lua_State* L) {
  Widget& w = check_w(L, 1);
  luaL_checkstring(L, 2);
  lua_createtable(L, 0, 1); lua_pushvalue(L, 2); lua_setfield(L, -2, "color");
  w.color = opt_enum(L, lua_gettop(L), "color", COLOR_NAMES, 5, w.color);
  if (w.type == W_BUTTON) struct_dirty = true; else w.dirty = true;
  lua_settop(L, 1);
  return 1;
}
static int wm_visible(lua_State* L) {
  Widget& w = check_w(L, 1);
  w.hidden = !lua_toboolean(L, 2);
  w.dirty = true;
  lua_settop(L, 1);
  return 1;
}
static int wm_on_tap(lua_State* L) {
  Widget& w = check_w(L, 1);
  luaL_checktype(L, 2, LUA_TFUNCTION);
  Host::unref(L, w.fn);
  w.fn = Host::ref(L, 2);
  lua_settop(L, 1);
  return 1;
}

void app_ui_open(lua_State* L) {
  W = (Widget*) Host::alloc(sizeof(Widget) * MAX_W);
  if (!W) luaL_error(L, "not enough memory");
  nw = 0; app_title = nullptr; struct_dirty = true; title_dirty = true;
  prompt_ref = confirm_ref = LUA_NOREF; prompt_gen = confirm_gen = 0;
  static const luaL_Reg methods[] = { { "set", wm_set }, { "color", wm_color }, { "visible", wm_visible }, { "on_tap", wm_on_tap }, { nullptr, nullptr } };
  luaL_newmetatable(L, MT);
  luaL_newlib(L, methods);
  lua_setfield(L, -2, "__index");
  lua_pop(L, 1);
  static const luaL_Reg fns[] = { { "title", ui_title }, { "clear", ui_clear }, { "label", ui_label }, { "button", ui_button },
    { "bar", ui_bar }, { "chart", ui_chart }, { "list", ui_list }, { "prompt", ui_prompt }, { "confirm", ui_confirm },
    { "toast", ui_toast }, { "width", ui_width }, { "portrait", ui_portrait }, { nullptr, nullptr } };
  luaL_newlib(L, fns);
}

// ------------------------------------------------------------------ touch into the app
static void w_click(lv_event_t* e) {
  int i = (int)(intptr_t) lv_event_get_user_data(e);
  if (!running() || !W || i >= nw || W[i].fn == LUA_NOREF) return;
  Host::callRef(W[i].fn, nullptr, nullptr);
}
static int push_int(lua_State* L, void* c) { lua_pushinteger(L, (lua_Integer)(intptr_t)c); return 1; }
static void row_click(lv_event_t* e) {
  int ud = (int)(intptr_t) lv_event_get_user_data(e);
  int i = ud >> 8, row = ud & 0xFF;
  if (!running() || !W || i >= nw || W[i].fn == LUA_NOREF) return;
  Host::callRef(W[i].fn, push_int, (void*)(intptr_t)(row + 1));
}

// ------------------------------------------------------------------ running app page
static void app_close_cb(lv_event_t* e) { (void)e; stop(); showPage(P_APPS); }
static void app_hide_cb(lv_event_t* e) { (void)e; showPage(P_HOME); }
static char rerun_id[11];
static void rerun_async(void* ud) { (void)ud; run(rerun_id); }
static void rerun_cb(lv_event_t* e) {
  (void)e;
  const Info* in = current();
  if (!in) return;
  strlcpy(rerun_id, in->id, sizeof(rerun_id));
  lv_async_call(rerun_async, nullptr);   // run() rebuilds this panel: not from inside its own button's event
}
static void to_apps_cb(lv_event_t* e) { (void)e; showPage(P_APPS); }

static void draw_status_panel() {
  bool fail = failed() || (!running() && errorText()[0] && current());
  lv_obj_t* c = card(a_body, iw(), LV_SIZE_CONTENT);
  lv_obj_set_style_pad_all(c, 10, 0);
  flex(c, LV_FLEX_FLOW_COLUMN, 6, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  lv_obj_t* t = label(c, &ms_font_15b, fail ? C_DANGER : C_TEXT, fail ? "The app stopped" : "No app is running");
  (void)t;
  lv_obj_t* m = label(c, &ms_font_13, C_TEXT, fail ? errorText() : "Open an app from the list.");
  lv_obj_set_width(m, iw() - 22); lv_label_set_long_mode(m, LV_LABEL_LONG_WRAP);
  if (fail && logLines()) {
    char buf[300] = ""; int n = logLines(), from = n > 4 ? n - 4 : 0;
    for (int i = from; i < n; i++) { if (buf[0]) strlcat(buf, "\n", sizeof(buf)); strlcat(buf, logLine(i), sizeof(buf)); }
    lv_obj_t* lg = label(c, &ms_font_11, C_MUTED, buf);
    lv_obj_set_width(lg, iw() - 22); lv_label_set_long_mode(lg, LV_LABEL_LONG_WRAP);
  }
  lv_obj_t* row = box(a_body, iw(), 38, NONE);
  flex(row, LV_FLEX_FLOW_ROW, 6);
  int bw = (iw() - 6) / 2;
  if (current()) button(row, bw, 38, C_ACCENT, C_ON_ACCENT, LV_SYMBOL_REFRESH " Run again", rerun_cb, nullptr);
  button(row, bw, 38, C_SURF_HI, C_TEXT, "Back to apps", to_apps_cb, nullptr);
}

void build_app() {
  MSApps::begin();
  lv_obj_t* p = pages[P_APP] = make_page(true);
  lv_obj_t* h = header(p, "App", app_close_cb, nullptr, &a_title, &a_sub);
  lv_obj_set_width(a_title, SW - 52 - 76); lv_label_set_long_mode(a_title, LV_LABEL_LONG_DOT);
  a_hide = button(h, 68, 28, C_SURF_HI, C_TEXT, LV_SYMBOL_HOME " Hide", app_hide_cb, nullptr);
  lv_obj_align(a_hide, LV_ALIGN_RIGHT_MID, -4, 0);
  a_body = scroll_list(p, SW, FH() - 34);
  lv_obj_set_pos(a_body, 0, 34);
  lv_obj_set_style_pad_all(a_body, 6, 0);
  lv_obj_set_style_pad_bottom(a_body, 14, 0);
  flex(a_body, LV_FLEX_FLOW_ROW_WRAP, 6, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  if (W) for (int i = 0; i < nw; i++) { W[i].obj = W[i].a = W[i].b = nullptr; }   // rotation: the old objects are gone
  struct_dirty = true; title_dirty = true;
  app_ui_tick();
}

void refresh_app(bool lists) {
  (void)lists;
  if (!a_sub) return;
  if (running()) {
    Mem m; MSApps::mem(m);
    lv_label_set_text_fmt(a_sub, "Running · memory %u of %u KB · back arrow closes it", (unsigned)((m.used + 1023) / 1024), (unsigned)(m.cap / 1024));
  } else {
    lv_label_set_text(a_sub, failed() ? "Stopped with an error" : "Not running");
  }
  if (a_hide) { if (running()) lv_obj_remove_flag(a_hide, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(a_hide, LV_OBJ_FLAG_HIDDEN); }
}

// ------------------------------------------------------------------ app list page
static lv_obj_t *l_body = nullptr, *l_sub = nullptr, *l_mode = nullptr;
static int l_cat = 0;              // 0 installed, 1 catalog
static uint32_t l_seq = 0;
static char pend_id[11];

static void apps_back(lv_event_t* e) { (void)e; showPage(P_TOOLS); }
static void mode_cb(lv_event_t* e) {
  (void)e;
  l_cat = !l_cat;
  if (l_cat && (catalogState() == CAT_IDLE || catalogState() == CAT_ERROR)) catalogFetch();
  l_seq = 0;
  refresh_apps(true);
}
static void reload_cb(lv_event_t* e) { (void)e; catalogFetch(); }

static void app_tap(lv_event_t* e) {
  int i = (int)(intptr_t) lv_event_get_user_data(e);
  const Info* in = info(i);
  if (!in) return;
  const Info* cur = current();
  if (!(running() && cur && !strcmp(cur->id, in->id))) {
    strlcpy(rerun_id, in->id, sizeof(rerun_id));
    lv_async_call(rerun_async, nullptr);   // start it from a timer, not this touch event: the compiler gets more stack
  }
  showPage(P_APP);
}

static void remove_answer(bool yes, void* ud) {
  (void)ud;
  if (!yes) return;
  const Info* in = find(pend_id);
  char name[24]; strlcpy(name, in ? in->name : pend_id, sizeof(name));
  if (MSApps::remove(pend_id)) toast("Removed", name, -1);
}
static void stop_answer(bool yes, void* ud) { (void)ud; if (yes) { stop(); toast("App", "Stopped", -1); } }

static void app_hold(lv_event_t* e) {
  int i = (int)(intptr_t) lv_event_get_user_data(e);
  const Info* in = info(i);
  if (!in) return;
  const Info* cur = current();
  if (running() && cur && !strcmp(cur->id, in->id)) { askYesNo("Stop this app?", in->name, "Stop", "Keep", stop_answer, nullptr, 0); return; }
  strlcpy(pend_id, in->id, sizeof(pend_id));
  char q[96];
  snprintf(q, sizeof(q), !strcmp(in->src, "builtin") ? "%s is built in: it comes back on the next restart." : "%s and its saved data are deleted from the radio.", in->name);
  askYesNo("Remove this app?", q, "Remove", "Keep", remove_answer, nullptr, 0);
}

static void cat_tap(lv_event_t* e) {
  int i = (int)(intptr_t) lv_event_get_user_data(e);
  const CatEntry* c = catalogEntry(i);
  if (!c) return;
  if (installing()) { toast("Apps", "A download is already running", -1); return; }
  if (installFromCatalog(i)) toast("Installing", c->name, -1);
  else toast("Could not install", installNote(), -1);
}

static void note_card(const char* text) {
  lv_obj_t* l = label(l_body, &ms_font_11, C_MUTED, text);
  lv_obj_set_width(l, SW - 12);
  lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_bg_color(l, C(C_SURF), 0);
  lv_obj_set_style_bg_opa(l, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(l, 8, 0);
  lv_obj_set_style_pad_all(l, 8, 0);
  lv_obj_set_style_margin_left(l, 6, 0);
  lv_obj_set_style_margin_top(l, 6, 0);
}

static void rebuild_list() {
  lv_obj_clean(l_body);
  char sub[80], right[16];
  if (!l_cat) {
    const Info* cur = current();
    for (int i = 0; i < count(); i++) {
      const Info* in = info(i);
      bool on = running() && cur && !strcmp(cur->id, in->id);
      snprintf(sub, sizeof(sub), "%s%s · %s%s", in->version[0] ? "v" : "", in->version,
               !strcmp(in->src, "builtin") ? "built in" : !strcmp(in->src, "catalog") ? "from the catalog" : "uploaded", in->http ? " · uses the web" : "");
      if (in->desc[0]) { strlcat(sub, " · ", sizeof(sub)); strlcat(sub, in->desc, sizeof(sub)); }
      snprintf(right, sizeof(right), on ? "Running" : "Open");
      WItem it{ (char*)in->name, sub, right, (char*)in->icon, (uint8_t)(on ? 2 : 0) };
      lv_obj_t* r = app_row(l_body, SW, it, app_tap, i);
      lv_obj_add_event_cb(r, app_hold, LV_EVENT_LONG_PRESSED, (void*)(intptr_t)i);
    }
    if (!count()) note_card("No apps installed.");
    char t[220];
    if (MSWifi::connected())
      snprintf(t, sizeof(t), "Hold an app to stop or remove it. Get more: tap \"Get more\" for the MeshSonar catalog, or upload your own from a computer at http://%s/apps (code %s).",
               MSWifi::ip().c_str(), MSWeb::code());
    else snprintf(t, sizeof(t), "Hold an app to stop or remove it. Connect Wi-Fi (More > Wi-Fi) to get apps from the MeshSonar catalog or upload your own from a computer.");
    note_card(t);
  } else {
    lv_obj_t* bar = box(l_body, SW, 44, NONE);
    lv_obj_t* rb = button(bar, 150, 34, C_SURF_HI, C_ACCENT, LV_SYMBOL_REFRESH " Reload catalog", reload_cb, nullptr);
    lv_obj_align(rb, LV_ALIGN_LEFT_MID, 6, 0);
    if (catalogState() == CAT_OK) {
      for (int i = 0; i < catalogCount(); i++) {
        const CatEntry* c = catalogEntry(i);
        const Info* have = find(c->id);
        snprintf(sub, sizeof(sub), "v%s · %.1f KB%s%s%s", c->version, c->size / 1024.0f, c->http ? " · uses the web" : "", c->desc[0] ? " · " : "", c->desc);
        snprintf(right, sizeof(right), !have ? "Get" : strcmp(have->version, c->version) ? "Update" : "Installed");
        WItem it{ (char*)c->name, sub, right, (char*)c->icon, (uint8_t)(have ? 1 : 2) };
        app_row(l_body, SW, it, cat_tap, i);
      }
    }
    char t[300];
    snprintf(t, sizeof(t), "%s%s%s\nCatalog: %s", catalogNote(), installNote()[0] ? "\n" : "", installNote(), catalogUrl());
    note_card(t);
  }
}

void build_apps() {
  MSApps::begin();
  lv_obj_t* p = pages[P_APPS] = make_page(true);
  lv_obj_t* h = header(p, "Apps", apps_back, nullptr, nullptr, &l_sub);
  lv_obj_set_width(l_sub, SW - 52 - 96); lv_label_set_long_mode(l_sub, LV_LABEL_LONG_DOT);
  l_mode = button(h, 88, 28, C_SURF_HI, C_ACCENT, "Get more", mode_cb, nullptr);
  lv_obj_align(l_mode, LV_ALIGN_RIGHT_MID, -4, 0);
  l_body = scroll_list(p, SW, FH() - 34);
  lv_obj_set_pos(l_body, 0, 34);
  lv_obj_set_style_pad_bottom(l_body, 10, 0);
  l_seq = 0;
}

void refresh_apps(bool lists) {
  if (!l_body) return;
  lv_label_set_text(lv_obj_get_child(l_mode, 0), l_cat ? "Installed" : "Get more");
  const Info* cur = current();
  if (!l_cat) lv_label_set_text_fmt(l_sub, "%d installed%s%s", count(), running() && cur ? " · running: " : "", running() && cur ? cur->name : "");
  else lv_label_set_text(l_sub, catalogState() == CAT_LOADING ? "Loading the catalog..." : installing() ? installNote() : "MeshSonar app catalog");
  if (lists || changeSeq() != l_seq) {
    l_seq = changeSeq();
    int32_t sy = lv_obj_get_scroll_y(l_body);
    rebuild_list();
    lv_obj_update_layout(l_body);
    lv_obj_scroll_to_y(l_body, lists ? 0 : sy, LV_ANIM_OFF);
  }
}

// ------------------------------------------------------------------ home screen line
void app_home_preset(lv_obj_t* lbl, const char* normal) {
  const char* hl = homeLine();
  const Info* in = current();
  lv_label_set_long_mode(lbl, LV_LABEL_LONG_DOT);
  lv_obj_set_width(lbl, portrait() ? SW - 32 : SW - 12 - 146);
  if (hl[0] && in && (millis() / 4000) % 2) {   // alternate with the radio settings every 4 s
    char b[96]; snprintf(b, sizeof(b), "%s: %s", in->name, hl);
    lv_label_set_text(lbl, b);
    lv_obj_set_style_text_color(lbl, C(C_ACCENT), 0);
  } else {
    lv_label_set_text(lbl, normal);
    lv_obj_set_style_text_color(lbl, C(C_MUTED), 0);
  }
}

}  // namespace MSUI
