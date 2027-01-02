// Every path a message took, one by one or all together (2.4.12). The list stands in a message's Details and on a packet's
// page; a touch opens the map with that path alone, its repeaters numbered in order, or with all paths, each in its own color.
// Color and number belong to the path and are the same on the row, on the line and in the bar: the number is on the line as
// well, so the color is never the only sign. Solid = sure; dashed = likely (a 1-byte ID that only one known repeater has);
// dotted and thin = between
// two known repeaters stands one whose position is not known, and the text says which.
#include "MSUIPriv.h"
#include "MSPathCore.h"
#include "MSMapLook.h"
#include "MSMapNet.h"
#include "MSThemePal.h"
#include <math.h>
#include <esp_heap_caps.h>

using namespace MSPathCore;

namespace MSUI {

static const int COLORS = 6;             // paths past the sixth are thin and gray until touched
static uint32_t path_color(int i) {
  static const uint32_t STD[COLORS + 1] = { 0xFF7A00, 0x64B5FB, 0xFEB2C3, 0xFFFBEA, 0x2F7BF5, 0x986347, 0x7C8794 };
  static const uint32_t AMB[COLORS + 1] = { 0xFFC800, 0xF0A800, 0xD89000, 0xC07A00, 0xA46400, 0x8C5200, 0x5A3400 };
  if (i > COLORS) i = COLORS;
  return theme_id == MSTheme::AMBER ? AMB[i] : STD[i];
}
static uint32_t number_color(int i) { return i < (theme_id == MSTheme::AMBER ? 5 : 4) || (i >= COLORS && theme_id != MSTheme::AMBER) ? 0x000000 : theme_id == MSTheme::AMBER ? 0xFFD060 : 0xFFFFFF; }

// ------------------------------------------------------------------ where a hop is
enum { AT_SURE, AT_LIKELY, AT_NOWHERE, AT_MANY };   // placed, probably that one, no position known, several have this ID
static uint8_t hop_where(const uint8_t* h, int sz, double& lat, double& lon) {
  ContactsIterator it = the_mesh.startContactsIterator(); ContactInfo c; int nc = 0; bool pos = false; uint8_t k4[4] = {};
  while (it.hasNext(&the_mesh, c)) {
    if ((c.type != ADV_TYPE_REPEATER && c.type != ADV_TYPE_ROOM) || memcmp(c.id.pub_key, h, sz) != 0) continue;
    if (nc++) continue;
    memcpy(k4, c.id.pub_key, 4);
    if (c.gps_lat || c.gps_lon) { lat = c.gps_lat / 1e6; lon = c.gps_lon / 1e6; pos = true; }
  }
  int nr = 0;
  const MSMapNet::Rpt* r = MSMapNet::overlayBusy() ? nullptr : MSMapNet::rpts();
  for (int i = 0; r && i < MSMapNet::rptCount(); i++) {
    if (memcmp(r[i].key, h, sz) != 0) continue;
    bool this_one = nc && memcmp(r[i].key, k4, 4) == 0;
    if (!this_one) nr++;
    if ((this_one ? pos : nc || nr > 1) || (!r[i].lat_e6 && !r[i].lon_e6)) continue;
    lat = r[i].lat_e6 / 1e6; lon = r[i].lon_e6 / 1e6; pos = true;
  }
  if (nc > 1 || (!nc && nr > 1)) return AT_MANY;
  if (!pos) return AT_NOWHERE;
  return sz == 1 || (nc && nr) ? AT_LIKELY : AT_SURE;
}

// ------------------------------------------------------------------ words
// room for a long path's names. In PSRAM like everything big here: static arrays would take the internal memory Wi-Fi needs
static const int WORDS = 1400;
static char* words() {
  static char* w = nullptr;
  if (!w) w = (char*) heap_caps_calloc(1, WORDS, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  return w;
}
static void hops_text(const Path& p, char* out, size_t n) {
  int h = p.hops();
  if (!h) snprintf(out, n, "Direct"); else snprintf(out, n, "%d hop%s", h, h == 1 ? "" : "s");
}
static void facts_text(const Rec& r, int i, char* out, size_t n) {   // "heard 2 times · +1.2 s · SNR +5.2 dB"
  const Path& p = r.p[i]; int k = 0; out[0] = 0;
  if (p.copies > 1) k += snprintf(out + k, n - k, "heard %d times · ", p.copies);
  if (p.dt100) k += snprintf(out + k, n - k, "+%.1f s · ", p.dt100 / 10.0f);
  snprintf(out + k, n - k, "SNR %+.1f dB", p.snr4 / 4.0f);
}
// keep: only the first so many names, then "3 more" and the last one, for a place too small for all
static void names_text(const Path& p, char* out, size_t n, int keep = MAX_BYTES) {
  int k = 0, last = p.hops() - 1; out[0] = 0; double la, lo;
  for (int i = 0; i <= last && k < (int)n - 90; i++) {
    if (i == keep && last - i > 0) { k += snprintf(out + k, n - k, "%s%d more", i ? " > " : "", last - i); i = last; }
    char nm[56]; hop_name(p.at(i), p.size(), nm, sizeof(nm), "");
    uint8_t w = hop_where(p.at(i), p.size(), la, lo);
    k += snprintf(out + k, n - k, "%s%s%s", i ? " > " : "", nm, w == AT_MANY ? " ?" : w == AT_NOWHERE ? " (no position)" : "");
  }
}

// ------------------------------------------------------------------ the list
static Rec* pl = nullptr; static bool pl_sent = false; static void (*pl_close)() = nullptr;   // the list on the screen now
static lv_obj_t* number_dot(lv_obj_t* parent, int i, int size) {
  lv_obj_t* d = box(parent, size, size, path_color(i), size / 2);
  lv_obj_remove_flag(d, LV_OBJ_FLAG_CLICKABLE);
  char s[4]; snprintf(s, sizeof(s), "%d", i + 1);
  lv_obj_t* l = label(d, &ms_font_11, number_color(i), s); lv_obj_center(l);
  return d;
}
static void pl_cb(lv_event_t* e) {
  int sel = (int)(intptr_t) lv_event_get_user_data(e);
  if (pl && paths_open(*pl, sel, pl_sent) && pl_close) pl_close();
}
static lv_obj_t* pl_row(lv_obj_t* c, int sel) {
  lv_obj_t* r = box(c, LV_PCT(100), LV_SIZE_CONTENT, C_SURF_HST, 8);
  lv_obj_set_style_pad_all(r, 7, 0); lv_obj_set_style_min_height(r, 40, 0);
  flex(r, LV_FLEX_FLOW_ROW, 8, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER);
  lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE); pressable(r);
  lv_obj_add_event_cb(r, pl_cb, LV_EVENT_CLICKED, (void*)(intptr_t)sel);
  return r;
}
void paths_list(lv_obj_t* c, const Rec& rec, bool sent, void (*close)()) {
  if (!rec.n) return;
  if (!pl) pl = (Rec*) heap_caps_malloc(sizeof(Rec), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!pl) return;
  *pl = rec; pl_sent = sent; pl_close = close;
  label(c, &ms_font_11, C_MUTED, "Paths");
  if (rec.n > 1) {
    lv_obj_t* r = pl_row(c, -1);
    for (int i = 0; i < rec.n && i < 3; i++) {   // the colors, overlapping, as a small sign of "together"
      lv_obj_t* d = box(r, 12, 12, path_color(i), 6); lv_obj_remove_flag(d, LV_OBJ_FLAG_CLICKABLE);
      if (i) lv_obj_set_style_margin_left(d, -14, 0);
    }
    char t[40]; snprintf(t, sizeof(t), "All paths (%d) on the map", rec.n + (rec.more ? 1 : 0));
    if (rec.more) snprintf(t, sizeof(t), "All paths (over %d) on the map", rec.n);
    lv_obj_t* l = label(r, &ms_font_13, C_TEXT, t); lv_obj_set_flex_grow(l, 1); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    label(r, &ms_font_11, C_MUTED, LV_SYMBOL_RIGHT);
  }
  char* v = words(); if (!v) return;
  for (int i = 0; i < rec.n; i++) {
    lv_obj_t* r = pl_row(c, i);
    number_dot(r, i, 20);
    lv_obj_t* m = box(r, 10, LV_SIZE_CONTENT, NONE); lv_obj_set_flex_grow(m, 1); lv_obj_remove_flag(m, LV_OBJ_FLAG_CLICKABLE);
    flex(m, LV_FLEX_FLOW_COLUMN, 1, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    auto line = [&](const lv_font_t* f, uint32_t col, const char* t) {
      lv_obj_t* l = label(m, f, col, t); lv_obj_set_width(l, LV_PCT(100)); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    };
    char h[16]; hops_text(rec.p[i], h, sizeof(h)); snprintf(v, WORDS, "Path %d · %s", i + 1, h); line(&ms_font_13, C_TEXT, v);
    facts_text(rec, i, v, WORDS); line(&ms_font_11, C_MUTED, v);
    if (rec.p[i].hops()) { names_text(rec.p[i], v, WORDS); line(&ms_font_11, C_TEXT, v); }
    if (rec.p[i].hops()) label(r, &ms_font_11, C_MUTED, LV_SYMBOL_RIGHT);
  }
}

// ------------------------------------------------------------------ on the map
static const int NODES = 100, SEGS = 260;
struct PNode { float nx, ny; uint8_t at; uint8_t key[3], ksz; char name[34]; };
struct PSeg { uint8_t a, b, path; bool likely, last, gap; };   // a < b, so that two paths over one stretch share its direction
struct Ln { int x1, y1, x2, y2; };
static const int THINGS = 2 * NODES + MAX_PATHS + 24;
struct View {
  Rec rec; PNode node[NODES]; PSeg seg[SEGS]; uint8_t hop[MAX_PATHS][MAX_BYTES]; int nn, ns;
  Ln ln[SEGS]; bool ok[SEGS]; lv_area_t taken[THINGS]; int nx[NODES], ny[NODES];   // where things lie on the glass, while drawing
};
static View* V = nullptr;
static bool pv_on = false, pv_sent = false; static int pv_sel = -1;
static Page pv_from = P_COUNT; static bool pv_seen = false;
static lv_obj_t *pv_bar = nullptr, *pv_all = nullptr, *pv_chips = nullptr, *pv_panel = nullptr, *pv_text = nullptr; static int pv_h = 40, pv_below = 0;

bool paths_on() { return pv_on; }
int paths_panel_h() { return pv_h; }
static bool shown(int path) { return pv_sel < 0 || pv_sel == path; }

static int node_for(const uint8_t* h, int sz) {
  for (int i = 1; i < V->nn; i++) if (V->node[i].ksz == sz && memcmp(V->node[i].key, h, sz) == 0) return i;
  if (V->nn >= NODES) return -1;
  PNode& n = V->node[V->nn]; memset(&n, 0, sizeof(n));
  memcpy(n.key, h, sz); n.ksz = sz;
  char nm[56]; hop_name(h, sz, nm, sizeof(nm), ""); snprintf(n.name, sizeof(n.name), "%s", nm);
  double la = 0, lo = 0; n.at = hop_where(h, sz, la, lo);
  if (n.at <= AT_LIKELY) map_norm(la, lo, n.nx, n.ny);
  return V->nn++;
}
static bool placed(int i) { return i >= 0 && V->node[i].at <= AT_LIKELY; }
static void add_seg(int a, int b, int path, bool last, bool gap) {
  if (!placed(a) || !placed(b) || a == b || V->ns >= SEGS) return;
  V->seg[V->ns++] = { (uint8_t)(a < b ? a : b), (uint8_t)(a < b ? b : a), (uint8_t)path, V->node[a].at == AT_LIKELY || V->node[b].at == AT_LIKELY, last, gap };
}
static void rebuild() {
  V->ns = 0; V->nn = 1;
  PNode& me = V->node[0]; memset(&me, 0, sizeof(me)); me.at = AT_NOWHERE;
  double la, lo; if (my_position(la, lo)) { map_norm(la, lo, me.nx, me.ny); me.at = AT_SURE; }
  for (int p = 0; p < V->rec.n; p++) {
    const Path& P = V->rec.p[p]; int n = P.hops(), before = pv_sent ? 0 : -1; bool gap = false;   // sent: from this radio on
    for (int i = 0; i < n; i++) {
      int k = node_for(P.at(i), P.size()); V->hop[p][i] = k < 0 ? 0xFF : (uint8_t)k;
      if (!placed(k)) { gap = before >= 0; continue; }     // between: dotted to the next one that is on the map
      if (placed(before)) add_seg(before, k, p, before == 0, gap);
      before = k; gap = false;
    }
    if (n && !pv_sent && placed(before)) add_seg(before, 0, p, true, gap);                 // received: from the last repeater to this radio
  }
}

static int fit(bool look = false) {
  float x[NODES], y[NODES]; int n = 0; bool used[NODES] = {};
  for (int s = 0; s < V->ns; s++) if (shown(V->seg[s].path)) used[V->seg[s].a] = used[V->seg[s].b] = true;
  for (int p = 0; p < V->rec.n; p++) if (shown(p)) for (int i = 0; i < V->rec.p[p].hops(); i++) if (placed(V->hop[p][i])) used[V->hop[p][i]] = true;
  for (int i = 0; i < V->nn; i++) if (used[i]) { x[n] = V->node[i].nx; y[n++] = V->node[i].ny; }
  return n ? map_fit(x, y, n, pv_sel < 0 ? 5 : 9, look) : 0;
}

static int pv_less = 0, pv_kept = 0;   // lines given to the map; names before the counted middle
static bool pv_full = false;   // a touch on the text: every name of a long path, to scroll
static void say() {
  char* v = words(); if (!v) return;
  char h[16]; int k = 0; v[0] = 0;
  int lh = lv_font_get_line_height(&ms_font_11), W = lv_obj_get_width(pv_panel) - 16, most = ((portrait() ? 5 : 4) - (pv_full ? 0 : pv_less)) * lh;
  lv_point_t t; auto measure = [&] { lv_text_get_size(&t, v, &ms_font_11, 0, 0, W, LV_TEXT_FLAG_NONE); };
  if (pv_sel >= 0) {
    const Path& p = V->rec.p[pv_sel];
    hops_text(p, h, sizeof(h)); k = snprintf(v, WORDS, "%s · ", h);
    facts_text(V->rec, pv_sel, v + k, WORDS - k); k = strlen(v);
    if (p.hops()) {
      k += snprintf(v + k, WORDS - k, "\n"); if (pv_sent) k += snprintf(v + k, WORDS - k, "You > ");
      for (int keep = p.hops(); keep >= 0; keep--) {   // too long for the panel: the middle is counted, the last name always shows
        names_text(p, v + k, WORDS - k - 40, keep); pv_kept = keep; int e = strlen(v);
        if (!pv_sent) snprintf(v + e, WORDS - e, " > you");
        measure(); if (pv_full || t.y <= most) break;
      }
    }
    else snprintf(v + k, WORDS - k, "\nHeard straight from the sender");
    bool line = false; for (int s = 0; s < V->ns && !line; s++) line = V->seg[s].path == pv_sel;
    k = strlen(v); if (!line && p.hops()) snprintf(v + k, WORDS - k, " · no line to draw");
  } else {
    int gone = 0; for (int i = 1; i < V->nn; i++) gone += !placed(i);
    k = snprintf(v, WORDS, "%s%d paths, ", V->rec.more ? "Over " : "", V->rec.n);   // one line: the map needs the room
    if (gone) snprintf(v + k, WORDS - k, "%d repeater%s with no position", gone, gone == 1 ? "" : "s");
    else snprintf(v + k, WORDS - k, "heard %d times", copies(V->rec));
  }
  lbl_set(pv_text, v); measure();
  int th = t.y < most ? t.y : most; pv_h = th + 9;   // whole lines; more than that scrolls
  lv_obj_t* in = lv_obj_get_parent(pv_text); lv_obj_set_size(in, W, th); lv_obj_set_width(pv_text, W); lv_obj_set_height(pv_panel, pv_h); lv_obj_scroll_to_y(in, 0, LV_ANIM_OFF);
  lv_obj_align(pv_panel, LV_ALIGN_BOTTOM_LEFT, 0, 0);
  map_bottom_changed();
}
static void chip_cb(lv_event_t* e);
static void chips() {
  lv_obj_clean(pv_chips); lv_obj_clean(pv_all); lv_obj_t* on = nullptr; bool many = V->rec.n > 1;
  lv_obj_set_width(pv_all, many ? 52 : 0); lv_obj_set_x(pv_chips, many ? 98 : 46); lv_obj_set_width(pv_chips, SW - (many ? 98 : 46));
  for (int i = many ? -1 : 0; i < V->rec.n; i++) {   // All stands still at the left, the numbers scroll
    char t[8]; if (i < 0) strcpy(t, "All"); else snprintf(t, sizeof(t), many ? "%d" : "Path %d", i + 1);
    lv_obj_t* b = button(i < 0 ? pv_all : pv_chips, i < 0 ? 46 : many ? 34 : LV_SIZE_CONTENT, lv_obj_get_height(pv_chips) - 8, i < 0 ? C_SURF_HI : path_color(i), i < 0 ? C_TEXT : number_color(i), t, chip_cb, (void*)(intptr_t)i);
    if (i < 0) lv_obj_set_pos(b, 2, 4);
    if (!many) lv_obj_set_style_pad_hor(b, 12, 0);
    lv_obj_set_style_radius(b, 9, 0); lv_obj_set_ext_click_area(b, 5);
    lv_obj_set_style_border_width(b, i == pv_sel ? 3 : i < 0 ? 1 : 0, 0);
    lv_obj_set_style_border_color(b, C(i == pv_sel ? C_TEXT : C_OUTLINE_V), 0);
    if (i == pv_sel) on = b;
  }
  lv_obj_update_layout(pv_bar);
  if (!on || pv_sel < 0) return;
  lv_obj_scroll_to_view(on, LV_ANIM_OFF);
  if (pv_sel > 1 && lv_obj_get_scroll_right(pv_chips) > 0) lv_obj_scroll_by_bounded(pv_chips, -26, 0, LV_ANIM_OFF);   // the next one looks in
}
static void pick(int sel) { pv_sel = sel; pv_full = false; pv_less = 0; chips(); say();
  if (pv_sel >= 0) {   // one or two lines of names less, when that shows the path a zoom step bigger (a touch still shows every name)
    int z = fit(true), best = 0;
    for (int l = 1; l <= 2; l++) { pv_less = l; say(); int q = fit(true); if (q > z && pv_kept) { z = q; best = l; } }
    pv_less = best; say();
  }
  fit();
}
static void chip_cb(lv_event_t* e) {
  int sel = (int)(intptr_t) lv_event_get_user_data(e);
  if (sel == pv_sel) { fit(); return; }
  pv_sel = sel; lv_async_call([](void*) { if (pv_on && V && pv_sel < V->rec.n) pick(pv_sel); }, nullptr);   // the chips are made again: not inside their own touch
}

// another map page is opened over the paths (the Map key, a tab): they end there, nothing goes back
void paths_drop() { pv_from = P_COUNT; paths_close(); }
void paths_close() {
  if (!pv_on) return;
  pv_on = false;
  if (pv_bar) lv_obj_delete_async(pv_bar);
  if (pv_panel) lv_obj_delete_async(pv_panel);
  pv_bar = pv_all = pv_chips = pv_panel = pv_text = nullptr;
  if (map_host()) lv_obj_move_to_index(map_host(), pv_below);
  drive_dock_show(true);
  map_paths_changed();
  if (cur_page == P_MAP && pv_from == P_THREAD) { showPage(P_CHATS); showPage(P_THREAD); }   // back to the message it was opened from
  else if (cur_page == P_MAP && pv_from == P_RFMON) { showPage(P_TOOLS); showPage(P_RFMON); }
}

// the bar in place of the page's title and tabs, and the text at the foot in place of the drive controls. Also after the pages are
// made again (rotation, text size, theme).
void paths_build() {
  pv_bar = pv_all = pv_chips = pv_panel = pv_text = nullptr;
  lv_obj_t *host = map_host(), *page = pages[P_MAP];
  if (!pv_on || !V || !host || !page) return;
  drive_dock_show(false);
  pv_below = lv_obj_get_index(host); lv_obj_move_foreground(host);   // above the page's title and tabs, where the map now reaches
  const int BAR = KEYSZ(38, 30);   // one row: Back and the numbers. The map gets the rest of the page.
  map_set_viewport(0, BAR, SW, CH() - BAR);
  pv_bar = box(page, SW, BAR, C_BG);
  lv_obj_add_flag(pv_bar, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_t* b = button(pv_bar, KEYSZ(44, 32), BAR, C_BG, C_TEXT, LV_SYMBOL_LEFT, [](lv_event_t*) { paths_close(); }, nullptr);
  lv_obj_set_pos(b, 0, 0);
  pv_all = box(pv_bar, 52, BAR, NONE); lv_obj_set_pos(pv_all, 46, 0); lv_obj_remove_flag(pv_all, LV_OBJ_FLAG_SCROLLABLE);
  pv_chips = box(pv_bar, SW - 46, BAR, NONE); lv_obj_set_pos(pv_chips, 46, 0);
  flex(pv_chips, LV_FLEX_FLOW_ROW, 6, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_hor(pv_chips, 2, 0);
  lv_obj_add_flag(pv_chips, LV_OBJ_FLAG_SCROLLABLE); lv_obj_set_scroll_dir(pv_chips, LV_DIR_HOR); lv_obj_set_scrollbar_mode(pv_chips, LV_SCROLLBAR_MODE_OFF);
  lv_obj_update_layout(pv_bar);
  pv_panel = box(host, SW, 40, C_BG); lv_obj_set_style_pad_hor(pv_panel, 8, 0); lv_obj_set_style_pad_ver(pv_panel, 4, 0);
  lv_obj_set_style_border_side(pv_panel, LV_BORDER_SIDE_TOP, 0); lv_obj_set_style_border_width(pv_panel, 1, 0); lv_obj_set_style_border_color(pv_panel, C(C_OUTLINE_V), 0);
  lv_obj_add_flag(pv_panel, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_t* in = box(pv_panel, SW - 16, 30, NONE); lv_obj_add_flag(in, LV_OBJ_FLAG_CLICKABLE); lv_obj_add_flag(in, LV_OBJ_FLAG_SCROLLABLE); lv_obj_set_scroll_dir(in, LV_DIR_VER);
  lv_obj_add_event_cb(in, [](lv_event_t*) { if (pv_sel >= 0) { pv_full = !pv_full; say(); } }, LV_EVENT_CLICKED, nullptr);
  pv_text = label(in, &ms_font_11, C_TEXT, ""); lv_label_set_long_mode(pv_text, LV_LABEL_LONG_WRAP);
  lv_obj_update_layout(pv_panel);
  rebuild(); pick(pv_sel);
}

bool paths_open(const Rec& r, int sel, bool sent) {
  if (!V) V = (View*) heap_caps_calloc(1, sizeof(View), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!V) { toast("Map", "Not enough memory", -1); return false; }
  bool was = pv_on;
  if (was) paths_close();
  V->rec = r; pv_sent = sent; pv_sel = r.n > 1 ? sel : 0;
  rebuild();
  bool any = false;
  for (int p = 0; p < r.n; p++) if (shown(p)) for (int i = 0; i < r.p[p].hops(); i++) any |= placed(V->hop[p][i]);
  if (!any) { toast("Map", pv_sel >= 0 && !r.p[pv_sel].hops() ? "Heard straight from the sender: no line to draw" : "No line to draw: no repeater here has a known position", -1); return false; }
  pv_from = cur_page; pv_seen = false; pv_on = true;
  map_paths_changed();
  if (cur_page != P_MAP) showPage(P_MAP);
  paths_build();
  return true;
}

// another copy of the message came in while its paths are on the map: the list grows, what is picked stays
void paths_loop() {
  if (!pv_on || !V) return;
  if (cur_page != P_MAP) { if (pv_seen) pv_from = P_COUNT; return; }   // left by a tab: Back stays on the map from here on
  pv_seen = true;
  static uint32_t at = 0;
  if (millis() - at < 1000 || !pv_panel) return;
  at = millis();
  double la, lo; PNode& me = V->node[0];
  if (me.at == AT_SURE && my_position(la, lo)) {   // this radio moves
    float x, y; map_norm(la, lo, x, y);
    if (fabsf(x - me.nx) + fabsf(y - me.ny) > 2e-7f) { me.nx = x; me.ny = y; map_redraw(); }
  }
  const Rec* r = V->rec.id ? T->paths(T->idNow(V->rec.id)) : nullptr;
  if (!r || copies(*r) == copies(V->rec)) return;
  bool more = r->n != V->rec.n;
  V->rec = *r; rebuild();
  if (more) chips();
  say(); map_redraw();
}

// ---- drawing
static bool clip_line(double& x1, double& y1, double& x2, double& y2, double L, double Tp, double R, double B) {   // Liang-Barsky
  double t0 = 0, t1 = 1, dx = x2 - x1, dy = y2 - y1, p[4] = { -dx, dx, -dy, dy }, q[4] = { x1 - L, R - x1, y1 - Tp, B - y1 };
  for (int i = 0; i < 4; i++) {
    if (p[i] == 0) { if (q[i] < 0) return false; continue; }
    double t = q[i] / p[i];
    if (p[i] < 0) { if (t > t1) return false; if (t > t0) t0 = t; } else { if (t < t0) return false; if (t < t1) t1 = t; }
  }
  x2 = x1 + t1 * dx; y2 = y1 + t1 * dy; x1 += t0 * dx; y1 += t0 * dy;
  return true;
}
// where a stretch lies on the glass: beside the other shown paths that use it, clipped to the map
static bool seg_line(int s, Ln& o) {
  const PSeg& S = V->seg[s]; int rank = 0, many = 0;
  for (int k = 0; k < V->ns; k++) {
    const PSeg& K = V->seg[k];
    if (K.a != S.a || K.b != S.b || !shown(K.path)) continue;
    bool again = false; for (int j = 0; j < k && !again; j++) again = V->seg[j].a == K.a && V->seg[j].b == K.b && V->seg[j].path == K.path;
    if (again) continue;
    if (K.path < S.path) rank++;
    many++;
  }
  double x1, y1, x2, y2; map_px(V->node[S.a].nx, V->node[S.a].ny, x1, y1); map_px(V->node[S.b].nx, V->node[S.b].ny, x2, y2);
  double dx = x2 - x1, dy = y2 - y1, len = sqrt(dx * dx + dy * dy);
  if (len < 1) return false;
  double off = (rank - (many - 1) / 2.0) * 5; x1 -= dy / len * off; x2 -= dy / len * off; y1 += dx / len * off; y2 += dx / len * off;
  if (!clip_line(x1, y1, x2, y2, -6, -6, map_w() + 6, map_h() - pv_h + 6)) return false;
  o = { (int)lround(x1), (int)lround(y1), (int)lround(x2), (int)lround(y2) };
  return true;
}
// on = length of a dash, 0 = a whole line
static void draw_line(lv_layer_t* L, const lv_area_t& oa, const Ln& l, uint32_t col, int w, int on, int every) {
  lv_draw_line_dsc_t d; lv_draw_line_dsc_init(&d); d.color = C(col); d.width = w; d.round_start = d.round_end = !on;
  double dx = l.x2 - l.x1, dy = l.y2 - l.y1, len = sqrt(dx * dx + dy * dy), step = on ? every : len;   // LVGL dashes level and upright lines only
  if (len < 1) return;
  for (double t = 0; t < len; t += step) {
    double e = on ? (t + on < len ? t + on : len) : len;
    d.p1.x = oa.x1 + l.x1 + dx * t / len; d.p1.y = oa.y1 + l.y1 + dy * t / len; d.p2.x = oa.x1 + l.x1 + dx * e / len; d.p2.y = oa.y1 + l.y1 + dy * e / len;
    lv_draw_line(L, &d);
  }
}
// Amber night has one color, so there each path's line also has its own make: 1 wide, 2 hollow, 3 narrow, 4 beads, 5 cross marks, 6 hollow beads
static void amber_marks(lv_layer_t* L, const lv_area_t& oa, const Ln& l, int path, uint32_t col) {
  if (path == 1) { draw_line(L, oa, l, 0x000000, 2, 0, 0); return; }
  if (path < 3 || path > 5) return;
  double dx = l.x2 - l.x1, dy = l.y2 - l.y1, len = sqrt(dx * dx + dy * dy);
  for (double t = 9; t < len - 5; t += 13) {
    int x = lround(l.x1 + dx * t / len), y = lround(l.y1 + dy * t / len), ox = lround(-dy / len * 5), oy = lround(dx / len * 5);
    if (path == 4) { draw_line(L, oa, { x - ox, y - oy, x + ox, y + oy }, col, 2, 0, 0); continue; }
    lv_draw_rect_dsc_t d; lv_draw_rect_dsc_init(&d); d.bg_color = C(path == 3 ? col : 0x000000); d.radius = LV_RADIUS_CIRCLE; d.border_color = C(col); d.border_width = 2;
    lv_area_t a = { oa.x1 + x - 4, oa.y1 + y - 4, oa.x1 + x + 4, oa.y1 + y + 4 }; lv_draw_rect(L, &d, &a);
  }
}
static void draw_disc(lv_layer_t* L, int x, int y, int r, uint32_t col, uint32_t edge, const char* txt, uint32_t ink) {
  lv_draw_rect_dsc_t d; lv_draw_rect_dsc_init(&d); d.bg_color = C(col); d.radius = LV_RADIUS_CIRCLE; d.border_color = C(edge); d.border_width = 2;
  lv_area_t a = { x - r, y - r, x + r, y + r }; lv_draw_rect(L, &d, &a);
  if (!txt) return;
  const lv_font_t* f = font11_normal(); int lh = lv_font_get_line_height(f);
  lv_draw_label_dsc_t t; lv_draw_label_dsc_init(&t); t.font = f; t.color = C(ink); t.align = LV_TEXT_ALIGN_CENTER; t.text = txt; t.text_local = 1;
  lv_area_t b = { x - r - 4, y - lh / 2, x + r + 4, y - lh / 2 + lh - 1 }; lv_draw_label(L, &t, &b);
}
static bool meets(const lv_area_t& a, const lv_area_t& b) { return a.x2 >= b.x1 && a.x1 <= b.x2 && a.y2 >= b.y1 && a.y1 <= b.y2; }

void paths_draw(lv_layer_t* L, const lv_area_t& oa) {
  if (!pv_on || !V) return;
  const uint32_t EDGE = theme_id == MSTheme::AMBER ? 0x000000 : 0x0A0E13;
  Ln* ln = V->ln; bool* ok = V->ok;
  for (int s = 0; s < V->ns; s++) ok[s] = shown(V->seg[s].path) && seg_line(s, ln[s]);
  const bool amber = theme_id == MSTheme::AMBER;
  auto width = [&](const PSeg& S) {
    if (S.gap || (S.path >= COLORS && pv_sel < 0)) return 1;
    static const uint8_t AW[COLORS] = { 5, 6, 2, 2, 2, 2 };
    return amber && pv_sel < 0 ? (int)AW[S.path] : S.last ? 2 : 3;
  };
  for (int s = 0; s < V->ns; s++) if (ok[s] && !V->seg[s].gap) draw_line(L, oa, ln[s], EDGE, width(V->seg[s]) + 4, 0, 0);
  for (int s = V->ns - 1; s >= 0; s--) if (ok[s]) {
    const PSeg& S = V->seg[s]; uint32_t col = path_color(S.path);
    if (S.gap) { draw_line(L, oa, ln[s], EDGE, 6, 5, 9); draw_line(L, oa, ln[s], col, 3, 4, 9); continue; }
    draw_line(L, oa, ln[s], col, width(S), S.likely ? 7 : 0, 12);
    if (amber && pv_sel < 0) amber_marks(L, oa, ln[s], S.path, col);
  }

  // this radio: white, since a color is always a path here; below the repeaters, so that one next door keeps its number
  if (V->node[0].at == AT_SURE) {
    double x, y; map_px(V->node[0].nx, V->node[0].ny, x, y);
    if (x > -300 && y > -300 && x < 700 && y < 700) draw_disc(L, oa.x1 + (int)lround(x), oa.y1 + (int)lround(y), pv_sel >= 0 ? 11 : 9, amber ? C_TEXT : 0xFFFFFF, EDGE, nullptr, C_TEXT);
  }
  // the repeaters: a dot; in one path alone its place in the order
  lv_area_t* taken = V->taken; int nt = map_things(taken, 20);
  int bottom = map_h() - pv_h - 2; bool used[NODES] = {}; int nth[NODES] = {}; int order[NODES], no = 0;
  for (int p = 0; p < V->rec.n; p++) if (shown(p)) for (int i = 0; i < V->rec.p[p].hops(); i++) {
    int k = V->hop[p][i]; if (k == 0xFF || !placed(k) || used[k]) continue;
    used[k] = true; nth[k] = i + 1; order[no++] = k;
  }
  int pins = nt; int *nx = V->nx, *ny = V->ny; int r = pv_sel >= 0 ? 9 : 5;
  for (int j = 0; j < no; j++) {
    double x, y; map_px(V->node[order[j]].nx, V->node[order[j]].ny, x, y);
    bool far = x < -300 || y < -300 || x > 700 || y > 700; nx[j] = far ? -300 : (int)lround(x); ny[j] = far ? -300 : (int)lround(y);
    char t[4]; snprintf(t, sizeof(t), "%d", nth[order[j]]);
    if (!far) draw_disc(L, oa.x1 + nx[j], oa.y1 + ny[j], r, pv_sel >= 0 ? C_BG : amber ? C_TEXT : 0xFFFFFF, pv_sel >= 0 ? path_color(pv_sel) : EDGE, pv_sel >= 0 ? t : nullptr, C_TEXT);
    taken[nt++] = { nx[j] - r, ny[j] - r, nx[j] + r, ny[j] + r };
  }
  // the path's number on its line: on a stretch only it uses if there is one, the longest, clear of the dots. One path alone
  // has the repeaters' own numbers there; its number stands in the bar.
  const int NUM_R = amber ? 11 : 9;
  auto open_at = [&](int x, int y) {
    lv_area_t b = { x - NUM_R, y - NUM_R, x + NUM_R, y + NUM_R };
    if (b.x1 < 0 || b.y1 < 0 || b.x2 >= map_w() || b.y2 > bottom) return false;
    for (int k = 0; k < nt; k++) if (meets(b, taken[k])) return false;
    return true;
  };
  for (int p = V->rec.n - 1; p >= 0 && pv_sel < 0; p--) {
    int x = 0, y = 0, ax = -1000, ay = 0; double score = -1e9;   // the place found; a place on the line, if none is open
    for (int s = 0; s < V->ns; s++) {
      if (!ok[s] || V->seg[s].path != p) continue;
      bool alone = true; for (int k = 0; k < V->ns && alone; k++) alone = !(ok[k] && V->seg[k].path != p && V->seg[k].a == V->seg[s].a && V->seg[k].b == V->seg[s].b);
      double dx = ln[s].x2 - ln[s].x1, dy = ln[s].y2 - ln[s].y1, len = sqrt(dx * dx + dy * dy);
      if (ax == -1000) { ax = lround(ln[s].x1 + dx / 2); ay = lround(ln[s].y1 + dy / 2); }
      for (double t = 6; t < len - 5; t += 3) {   // slide along the line
        int cx = lround(ln[s].x1 + dx * t / len), cy = lround(ln[s].y1 + dy * t / len);
        double sc = (alone ? 1000 : 0) + (V->seg[s].gap ? -500 : 0) + (len < 150 ? len : 150) - fabs(t - len / 2);
        if (sc > score && open_at(cx, cy)) { score = sc; x = cx; y = cy; }
      }
    }
    if (ax == -1000) continue;
    uint32_t col = path_color(p);
    if (score < -1e8) {   // no room on the line: beside it, with a thin line to it
      bool found = false;
      for (int d = 14; d < 90 && !found; d += 6) for (int a = 0; a < 16 && !found; a++) {
        x = ax + lround(d * cos(a * M_PI / 8)); y = ay + lround(d * sin(a * M_PI / 8)); found = open_at(x, y);
      }
      if (!found) continue;                       // the bar above has every number
      draw_line(L, oa, { ax, ay, x, y }, EDGE, 4, 0, 0); draw_line(L, oa, { ax, ay, x, y }, col, 1, 0, 0);
    }
    char t[4]; snprintf(t, sizeof(t), "%d", p + 1);
    draw_disc(L, oa.x1 + x, oa.y1 + y, NUM_R, col, EDGE, t, number_color(p));
    taken[nt++] = { x - NUM_R, y - NUM_R, x + NUM_R, y + NUM_R };
  }
  // names beside the dots, never over each other; a name with no room is left out (the text below has it)
  if (V->node[0].at == AT_SURE) {   // this radio's own dot, where the lines end
    double x, y; map_px(V->node[0].nx, V->node[0].ny, x, y); int w, h; MSMapLook::labelSize("", "You", w, h);
    int at[4][2] = { { (int)x + 12, (int)y - h / 2 }, { (int)x - 12 - w, (int)y - h / 2 }, { (int)x - w / 2, (int)y + 12 }, { (int)x - w / 2, (int)y - 12 - h } };
    for (int c = 0; c < 4; c++) {
      lv_area_t b = { at[c][0], at[c][1], at[c][0] + w, at[c][1] + h }; bool clash = b.x1 < 2 || b.y1 < 2 || b.x2 > map_w() - 2 || b.y2 > bottom;
      for (int k = 0; k < nt && !clash; k++) clash = meets(b, taken[k]);
      if (clash) continue;
      taken[nt++] = b; MSMapLook::drawLabel(L, oa.x1 + b.x1, oa.y1 + b.y1, "", "You", MSMapLook::ST_PLAIN); break;
    }
  }
  for (int j = 0; j < no && nt < THINGS; j++) {
    char nh[4], nm[64]; MSMapLook::labelText(V->node[order[j]].key, V->node[order[j]].name, nh, sizeof(nh), nm, sizeof(nm));   // shortened as on the map
    if (!nm[0]) snprintf(nm, sizeof(nm), "%s", V->node[order[j]].name);
    int w, h; MSMapLook::labelSize("", nm, w, h);
    int x = nx[j], y = ny[j], g = r + 3;
    int at[6][2] = { { x + g, y - h / 2 }, { x - g - w, y - h / 2 }, { x - w / 2, y - g - h }, { x - w / 2, y + g }, { x - r, y - g - h }, { x + r - w, y + g } };
    for (int c = 0; c < 6; c++) {
      lv_area_t b = { at[c][0], at[c][1], at[c][0] + w, at[c][1] + h };
      if (b.x1 < 2 || b.y1 < 2 || b.x2 > map_w() - 2 || b.y2 > bottom) continue;
      bool clash = false; for (int t = 0; t < nt && !clash; t++) clash = t != pins + j && meets(b, taken[t]);
      if (clash) continue;
      taken[nt++] = b; MSMapLook::drawLabel(L, oa.x1 + b.x1, oa.y1 + b.y1, "", nm, MSMapLook::ST_PLAIN);
      break;
    }
  }
}

// a touch on a line: that path alone
bool paths_tap(int x, int y) {
  if (!pv_on || !V || pv_sel >= 0 || V->rec.n < 2) return false;
  int best = -1; double bd = 14 * 14;
  for (int s = 0; s < V->ns; s++) {
    Ln l; if (!seg_line(s, l)) continue;
    double dx = l.x2 - l.x1, dy = l.y2 - l.y1, q = dx * dx + dy * dy, t = q > 0 ? ((x - l.x1) * dx + (y - l.y1) * dy) / q : 0;
    if (t < 0) t = 0;
    if (t > 1) t = 1;
    double ex = l.x1 + t * dx - x, ey = l.y1 + t * dy - y, d = ex * ex + ey * ey;
    if (d < bd) { bd = d; best = V->seg[s].path; }
  }
  if (best < 0) return false;
  pick(best);
  return true;
}

}  // namespace MSUI
