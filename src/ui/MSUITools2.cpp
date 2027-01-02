// MeshSonar Firmware (GPL-3.0). T-Deck: one page with five tools: link test, waypoints, files, backup, voice notes. Also the
// screenshot to the card. The card is only used from the screens' loop, a small piece in each pass (it shares the radio's bus).
#include "MSKit.h"
#include "MSUIAnalyze.h"
#include "MSUIFocus.h"
#include "MSMic.h"
#include "MSSd.h"
#include "MSCardLog.h"
#include "MSFsWriter.h"
#include "MSBackup.h"
#include "MSDrive.h"
#include "MSUnits.h"
#include <src/display/lv_display_private.h>
#include <src/core/lv_refr_private.h>
#include <src/core/lv_obj_draw_private.h>
#include <src/draw/lv_draw_private.h>
#include <FS.h>
#include <SPIFFS.h>
#include <esp_heap_caps.h>
#include <math.h>
#include <algorithm>

namespace MSUI {
static const char* const MN[T2_COUNT] = { "Link test", "Waypoints", "Files", "Backup", "Voice notes" };
static int mode = T2_LINK; static lv_obj_t *page = nullptr, *body = nullptr; static bool stale = true;
static void* big(size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
static uint32_t rtc() { return rtc_clock.getCurrentTime(); }
static void redraw() { stale = true; lv_async_call([](void*) { if (cur_page == P_TOOL2) refresh_tool2(); }, nullptr); }
static lv_obj_t* para(const char* t, uint32_t c = NONE) {
  lv_obj_t* l = label(body, &ms_font_11, c == NONE ? C_MUTED : c, t); lv_obj_set_width(l, SW); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP); lv_obj_set_style_pad_hor(l, 10, 0); lv_obj_set_style_pad_ver(l, 5, 0); return l;
}
static lv_obj_t* line(int gap = 6) { lv_obj_t* r = box(body, SW, LV_SIZE_CONTENT, NONE); lv_obj_set_style_pad_hor(r, 8, 0); lv_obj_set_style_pad_ver(r, 4, 0); flex(r, LV_FLEX_FLOW_ROW, gap); return r; }
static void need_card() {
  if (MSSd::unreadable()) {
    kit_empty(body, "The card needs formatting", "This radio reads FAT32. The card is new, or comes from a camera or a computer.", "Format the card", [](lv_event_t*) {
      askHold("Format the card?", "Everything on the card is erased. It takes up to a few minutes and the radio hears nothing meanwhile.", "format", [](void*) {
        toast("Card", "Formatting. Leave the radio on", -1);
        lv_timer_t* t = lv_timer_create([](lv_timer_t*) { bool ok = MSSd::format(); toast("Card", ok ? "Ready" : "This card does not work here", -1); redraw(); }, 400, nullptr); lv_timer_set_repeat_count(t, 1);
      }, nullptr); });
    return;
  }
  kit_empty(body, "Needs a card", "Put a microSD card in and restart the radio. It has to be formatted as FAT32.");
}

// ------------------------------------------------------------------ a file to the card, 8 KB in each pass, under a temporary name
static struct { uint8_t* b; size_t n, at; char path[72], tmp[76], dir[72]; File f; void (*done)(bool); bool on; } wj;
static bool card_write(const char* dir, const char* name, uint8_t* b, size_t n, void (*done)(bool)) {   // takes b
  if (wj.on || !MSSd::mounted()) { heap_caps_free(b); return false; }
  wj.b = b; wj.n = n; wj.at = 0; wj.done = done; snprintf(wj.dir, sizeof(wj.dir), "%s", dir); snprintf(wj.path, sizeof(wj.path), "%s/%s", dir, name); snprintf(wj.tmp, sizeof(wj.tmp), "%s.tmp", wj.path); wj.on = true; return true;
}
static bool mk_dir(const char* d) { fs::FS* c = MSSd::fs(); if (!c) return false; if (strcmp(d, "/meshsonar") && !c->exists("/meshsonar")) c->mkdir("/meshsonar"); return c->exists(d) || c->mkdir(d); }
static void card_step() {
  if (!wj.on) return; fs::FS* c = MSSd::fs(); bool ok = c != nullptr;
  MSSd::lock();
  if (ok && wj.at == 0) { mk_dir(wj.dir); wj.f = c->open(wj.tmp, "w"); ok = (bool)wj.f; }
  if (ok) { size_t k = LV_MIN((size_t)8192, wj.n - wj.at); ok = wj.f.write(wj.b + wj.at, k) == k; wj.at += k; }
  bool end = !ok || wj.at >= wj.n;
  if (end) { if (wj.f) wj.f.close(); wj.f = File(); if (ok) { if (c->exists(wj.path)) c->remove(wj.path); ok = c->rename(wj.tmp, wj.path); } else if (c) c->remove(wj.tmp); }
  MSSd::unlock();
  if (end) { heap_caps_free(wj.b); wj.b = nullptr; wj.on = false; if (wj.done) wj.done(ok); }
}
static void stamp(char* o, size_t n) { time_t t = rtc(); struct tm l; localtime_r(&t, &l); strftime(o, n, "%Y%m%d-%H%M%S", &l); }
// "20270101-164512..." as a day and a time; false = another name
static bool stamp_text(const char* n, char* o, size_t cap) {
  int y, mo, d, h, m, sc; if (sscanf(n, "%4d%2d%2d-%2d%2d%2d", &y, &mo, &d, &h, &m, &sc) != 6) return false;
  struct tm l = {}; l.tm_year = y - 1900; l.tm_mon = mo - 1; l.tm_mday = d; l.tm_hour = h; l.tm_min = m; l.tm_isdst = -1; time_t u = mktime(&l); char c[12]; fmt_clock_ampm(c, sizeof(c), u); strftime(o, cap, "%b %e, ", &l); strlcat(o, c, cap); return true;
}

// ------------------------------------------------------------------ screenshot: a 16-bit BMP, drawn in strips as MSUI::screenshot()
void screenshot_card() {
  if (!MSSd::mounted()) { toast("Screenshot", "Needs a card", -1); return; }
  if (wj.on) { toast("Screenshot", "The last file is still being saved", -1); return; }
  lv_display_t* d = lv_display_get_default(); lv_refr_now(d); lv_obj_t* t = lv_screen_active();
  const int w = DW, h = SH, ST = 24, HEAD = 66; size_t n = HEAD + w * 2 * h; uint8_t* f = (uint8_t*)big(n);
  lv_draw_buf_t* b = f ? lv_draw_buf_create(w, ST, LV_COLOR_FORMAT_RGB565, LV_STRIDE_AUTO) : nullptr;
  if (!b) { if (f) heap_caps_free(f); toast("Screenshot", "Not enough free memory", -1); return; }
  memset(f, 0, HEAD); auto p32 = [&](int o, uint32_t v) { memcpy(f + o, &v, 4); };
  f[0] = 'B'; f[1] = 'M'; p32(2, n); p32(10, HEAD); p32(14, 40); p32(18, w); p32(22, h); f[26] = 1; f[28] = 16; p32(30, 3); p32(34, w * 2 * h); p32(54, 0xF800); p32(58, 0x07E0); p32(62, 0x001F);
  lv_display_t* od = lv_refr_get_disp_refreshing();
  for (int y = 0; y < h; y += ST) {
    int rows = LV_MIN(ST, h - y); lv_draw_buf_clear(b, NULL); lv_area_t a = { 0, y, w - 1, y + rows - 1 };
    lv_layer_t ly; lv_memzero(&ly, sizeof(ly)); ly.draw_buf = b; ly.buf_area = { 0, y, w - 1, y + ST - 1 }; ly.color_format = LV_COLOR_FORMAT_RGB565; ly._clip_area = a; ly.phy_clip_area = a;
#if LV_DRAW_TRANSFORM_USE_MATRIX
    lv_matrix_identity(&ly.matrix);
#endif
    lv_layer_t* ol = d->layer_head; d->layer_head = &ly; lv_refr_set_disp_refreshing(d); lv_obj_redraw(&ly, t); lv_obj_redraw(&ly, lv_layer_top());
    while (ly.draw_task_head) { lv_draw_dispatch_wait_for_request(); lv_draw_dispatch(); }
    d->layer_head = ol;
    for (int r = 0; r < rows; r++) memcpy(f + HEAD + (size_t)(h - 1 - y - r) * w * 2, b->data + r * b->header.stride, w * 2);
  }
  lv_refr_set_disp_refreshing(od); lv_draw_buf_destroy(b);
  char nm[40]; stamp(nm, 32); strcat(nm, ".bmp");
  card_write("/meshsonar/shots", nm, f, n, [](bool ok) { toast("Screenshot", ok ? "Saved on the card in meshsonar/shots" : "The card did not take it", -1); });
}

// ------------------------------------------------------------------ link test: one trace there and back every N seconds
struct Try { int8_t out4, in4; uint16_t ms; uint8_t st; };   // st 0 waiting, 1 answered, 2 no answer
static struct { uint8_t pub[32]; char name[32]; bool have, on, flying; uint8_t hops; uint16_t count, every; int n; uint32_t last, mine; Try t[50]; } lt = {};
static lv_obj_t *lt_v[9], *lt_bar[50], *lt_note, *lt_btn, *lt_w, *lt_box; static const int LT_H = 44;
static const uint16_t EV[4] = { 10, 20, 30, 60 }, CN[3] = { 10, 20, 50 };
static uint8_t (*pk_k)[32] = nullptr; static char (*pk_n)[40] = nullptr;
static void lt_pick() {
  static const char* rows[60]; static uint32_t at[60]; int n = 0;
  if (!pk_k) { pk_k = (uint8_t (*)[32])big(60 * 32); pk_n = (char (*)[40])big(60 * 40); } if (!pk_k || !pk_n) return;
  ContactsIterator it = the_mesh.startContactsIterator(); ContactInfo c;
  while (it.hasNext(&the_mesh, c)) {
    if (c.type != ADV_TYPE_REPEATER) continue;
    int i = n < 60 ? n++ : 60; while (i > 0 && at[i - 1] < c.lastmod) { if (i < 60) { at[i] = at[i - 1]; memcpy(pk_k[i], pk_k[i - 1], 32); memcpy(pk_n[i], pk_n[i - 1], 40); } i--; }
    if (i < 60) { at[i] = c.lastmod; memcpy(pk_k[i], c.id.pub_key, 32); char s[26]; utf8_copy(s, c.name, sizeof(s)); int h = c.out_path_len == 0xFF ? -1 : c.out_path_len & 63; if (h < 0) snprintf(pk_n[i], 40, "%s · no path", s); else if (!h) snprintf(pk_n[i], 40, "%s · direct", s); else snprintf(pk_n[i], 40, "%s · %d hop%s", s, h, h == 1 ? "" : "s"); }
  }
  for (int i = 0; i < n; i++) rows[i] = pk_n[i];
  if (!n) { toast("Link test", "No repeaters in your contacts yet. Use Discover first.", -1); return; }
  pickList("Test the link to", rows, n, -1, [](int i) { if (i >= 0) linktest_open(pk_k[i]); });
}
void linktest_open(const uint8_t* pub) {
  ContactInfo* c = the_mesh.lookupContactByPubKey(pub, 32); if (!c) return;
  if (c->type != ADV_TYPE_REPEATER) { toast("Link test", "Only a repeater sends the test back", -1); return; }
  uint16_t cn = lt.count ? lt.count : 20, ev = lt.every ? lt.every : 10; memset(&lt, 0, sizeof(lt)); lt.count = cn; lt.every = ev;
  memcpy(lt.pub, c->id.pub_key, 32); utf8_copy(lt.name, c->name, sizeof(lt.name)); lt.have = true; tool2_open(T2_LINK);
}
static bool lt_send() {
  ContactInfo* c = the_mesh.lookupContactByPubKey(lt.pub, 32); if (!c) return false;
  int h = c->out_path_len == 0xFF ? 0 : c->out_path_len & 63, sz = (c->out_path_len >> 6) + 1; if (c->out_path_len == 0xFF) sz = 1;   // no path known: straight to it
  if (2 * h + 1 > UITask::TRACE_MAX) return false; uint8_t p[UITask::TRACE_MAX]; int n = 0;
  for (int i = 0; i < h; i++) p[n++] = c->out_path[i * sz]; p[n++] = c->id.pub_key[0]; for (int i = h - 1; i >= 0; i--) p[n++] = c->out_path[i * sz];
  lt.hops = h; return T->startTrace(p, n, lt.pub);
}
static void lt_start(lv_event_t*) {
  if (!lt.have) { lt_pick(); return; }
  if (lt.on) { lt.on = false; redraw(); return; }
  lt.n = 0; lt.flying = false; lt.on = true; lt.last = millis() - lt.every * 1000; redraw();
}
static void lt_loop(uint32_t now) {
  if (!lt.on && !lt.flying) return;
  if (lt.flying) {
    const UITask::TraceResult& r = T->lastTrace(); Try& t = lt.t[lt.n - 1];
    bool mine = r.started_ms == lt.mine && memcmp(r.key, lt.pub, 6) == 0;
    if (mine && r.at_ms && r.len > lt.hops) { t.out4 = r.snrs[lt.hops]; t.in4 = r.snrs[r.len]; t.ms = (uint16_t)LV_MIN(65000u, r.at_ms - r.started_ms); t.st = 1; lt.flying = false; }
    else if (!mine || !T->traceWaiting()) { t.st = 2; lt.flying = false; }
    if (!lt.flying) { if (lt.n >= lt.count) lt.on = false; if (cur_page == P_TOOL2 && mode == T2_LINK) refresh_tool2(); }
    return;
  }
  if (now - lt.last < lt.every * 1000UL || T->traceWaiting()) return;
  lt.last = now;
  if (lt_send()) { lt.mine = T->lastTrace().started_ms; lt.t[lt.n] = {}; lt.n++; lt.flying = true; }   // radio busy: not counted, tried again after the same time
}
static void lt_build() {
  kit_row(body, MSI_TOWER, C_AREA_RADIO, lt.have ? lt.name : "Choose a repeater", lt.have ? "Tap to choose another" : "It sends each test back", nullptr, [](lv_event_t*) { if (lt.on) toast("Link test", "Stop the test first", -1); else lt_pick(); });
  lv_obj_t* r = line(); int w = (SW - 28) / 3; static char b[16];
  if (!lt.count) { lt.count = 20; lt.every = 10; }
  snprintf(b, sizeof(b), "Every %u s", lt.every); lt_w = kit_btn(r, w, nullptr, "Every 60 s", K_NORMAL, [](lv_event_t* e) { int i = 0; while (i < 3 && EV[i] != lt.every) i++; lt.every = EV[(i + 1) % 4]; char b[16]; snprintf(b, sizeof(b), "Every %u s", lt.every); kit_btn_text((lv_obj_t*)lv_event_get_current_target(e), b); }); kit_btn_text(lt_w, b);
  snprintf(b, sizeof(b), "%u times", lt.count); lv_obj_t* c = kit_btn(r, w, nullptr, "50 times", K_NORMAL, [](lv_event_t* e) { if (lt.on) return; int i = 0; while (i < 2 && CN[i] != lt.count) i++; lt.count = CN[(i + 1) % 3]; char b[16]; snprintf(b, sizeof(b), "%u times", lt.count); kit_btn_text((lv_obj_t*)lv_event_get_current_target(e), b); }); kit_btn_text(c, b);
  lt_btn = kit_btn(r, w, nullptr, "Start", lt.on ? K_DANGER : K_MAIN, lt_start); kit_btn_text(lt_btn, lt.on ? "Stop" : "Start");
  static const char* const SN[6] = { "Came back", "It hears you", "You hear it", "Tests", "Out, range", "In, range" };
  for (int q = 0; q < 2; q++) { lv_obj_t* g = line(4); lv_obj_set_style_pad_ver(g, 2, 0); for (int i = 0; i < 3; i++) lt_v[q * 3 + i] = kit_stat(g, (SW - 24) / 3, SN[q * 3 + i], q ? &ms_font_13 : nullptr); }
  lt_box = box(body, SW, LT_H + 4, NONE); lv_obj_t* base = box(lt_box, SW - 20, 1, C_OUTLINE_V); lv_obj_set_pos(base, 10, LT_H + 2);
  int n = lt.count, step = (SW - 20) / n; for (int i = 0; i < 50; i++) { lt_bar[i] = nullptr; if (i < n) { lt_bar[i] = box(lt_box, LV_MIN(step - 2, 10), 2, C_SURF_HI, 1); lv_obj_set_pos(lt_bar[i], 10 + i * step, LT_H); } }
  lt_note = para("");
}
static void lt_refresh() {
  int ok = 0, dn = 0, o = 0, in = 0, ol = 127, oh = -128, il = 127, ih = -128; uint32_t ms = 0; char b[40];
  for (int i = 0; i < lt.n; i++) { Try& t = lt.t[i]; if (t.st) dn++; if (t.st == 1) { ok++; o += t.out4; in += t.in4; ms += t.ms; ol = LV_MIN(ol, (int)t.out4); oh = LV_MAX(oh, (int)t.out4); il = LV_MIN(il, (int)t.in4); ih = LV_MAX(ih, (int)t.in4); } }
  if (dn) { snprintf(b, sizeof(b), "%d%%", ok * 100 / dn); lbl_set(lt_v[0], b); lbl_color(lt_v[0], ok * 10 >= dn * 9 ? C_GOOD : ok * 2 >= dn ? C_BEACON : C_DANGER); } else { lbl_set(lt_v[0], "-"); lbl_color(lt_v[0], C_TEXT); }
  if (ok) { snprintf(b, sizeof(b), "%+.1f", o / 4.0 / ok); lbl_set(lt_v[1], b); snprintf(b, sizeof(b), "%+.1f", in / 4.0 / ok); lbl_set(lt_v[2], b); snprintf(b, sizeof(b), "%+.1f to %+.1f", ol / 4.0, oh / 4.0); lbl_set(lt_v[4], b); snprintf(b, sizeof(b), "%+.1f to %+.1f", il / 4.0, ih / 4.0); lbl_set(lt_v[5], b); }
  else for (int i : { 1, 2, 4, 5 }) lbl_set(lt_v[i], "-");
  snprintf(b, sizeof(b), "%d of %u", dn, lt.count); lbl_set(lt_v[3], b);
  for (int i = 0; i < 50 && i < lt.count; i++) {
    lv_obj_t* l = lt_bar[i]; if (!l) continue; int h = 2; uint32_t c = C_SURF_HI;
    if (i < lt.n && lt.t[i].st == 1) { int w = LV_MIN(lt.t[i].out4, lt.t[i].in4); h = LV_CLAMP(4, (w + 80) * LT_H / 128, LT_H); c = w >= 20 ? C_GOOD : w >= -20 ? C_ACCENT : C_BEACON; } else if (i < lt.n && lt.t[i].st == 2) { h = LT_H / 3; c = C_DANGER; }
    lv_obj_set_height(l, h); lv_obj_set_y(l, LT_H + 2 - h); lv_obj_set_style_bg_color(l, C(c), 0);
  }
  if (!lt.have) lbl_set(lt_note, "Sends one trace at a time to a repeater, which sends it back with how well it heard you.");
  else if (lt.on) { int s = (int)((lt.last + lt.every * 1000UL - millis()) / 1000); if (lt.flying) snprintf(b, sizeof(b), "Waiting for test %d", lt.n); else snprintf(b, sizeof(b), "Next test in %d s", LV_CLAMP(0, s, 99)); lbl_set(lt_note, b); }
  else if (ok) { snprintf(b, sizeof(b), "Done. There and back in %.1f s.", ms / 1000.0 / ok); lbl_set(lt_note, b); }
  else if (dn) lbl_set(lt_note, "No test came back. Get higher or nearer, or send a message first so the radio learns a path.");
  else lbl_set(lt_note, "Bars: the weaker of both directions. Red: no answer.");
}

// ------------------------------------------------------------------ waypoints
struct Wp { char name[24]; int32_t lat, lon; uint32_t ts; };
static const int WMAX = 60; static const char* WPATH = "/waypoints.bin"; static Wp* W = nullptr; static int nw = 0, w_sel = -1; static Wp w_gone; static int w_gone_at = 0;
static void w_load() {
  if (W) return; W = (Wp*)big(WMAX * sizeof(Wp)); if (!W) return;
  File f = SPIFFS.open(WPATH, "r"); if (!f) return; size_t n = f.size(); if (n % sizeof(Wp) == 0 && n <= WMAX * sizeof(Wp) && f.read((uint8_t*)W, n) == n) nw = n / sizeof(Wp); f.close();
  for (int i = 0; i < nw; i++) W[i].name[23] = 0;
}
static void w_save() { if (nw) MSFs::replace(WPATH, W, nw * sizeof(Wp)); else MSFs::remove(WPATH); }
int waypoint_count() { w_load(); return nw; }
static double bearing(double a, double b, double c, double d) { double y = (c - a), x = (d - b) * cos(a * M_PI / 180); return atan2(x, y); }
static double metres(double a, double b, double c, double d) { double y = (c - a) * 111200, x = (d - b) * 111200 * cos(a * M_PI / 180); return sqrt(x * x + y * y); }
static const char* compass(double r) { static const char* const D[8] = { "N", "NE", "E", "SE", "S", "SW", "W", "NW" }; return D[((int)floor(r * 4 / M_PI + 0.5) + 16) % 8]; }
static void arrow_draw(lv_event_t* e) {   // an arrow to that side; up = north
  lv_obj_t* o = lv_event_get_target_obj(e); double r = (double)(intptr_t)lv_obj_get_user_data(o) / 1000; lv_area_t a; lv_obj_get_coords(o, &a); double cx = (a.x1 + a.x2) / 2.0, cy = (a.y1 + a.y2) / 2.0, s = sin(r), c = cos(r);
  lv_draw_line_dsc_t d; lv_draw_line_dsc_init(&d); d.color = C(C_ACCENT); d.width = 2; d.round_start = d.round_end = 1;
  auto ln = [&](double x1, double y1, double x2, double y2) { d.p1.x = cx + x1 * c - y1 * s; d.p1.y = cy + x1 * s + y1 * c; d.p2.x = cx + x2 * c - y2 * s; d.p2.y = cy + x2 * s + y2 * c; lv_draw_line(lv_event_get_layer(e), &d); };
  ln(0, 7, 0, -7); ln(0, -7, -5, -1); ln(0, -7, 5, -1);
}
static void arrow(lv_obj_t* row, double r) {
  lv_obj_t* ib = lv_obj_get_child(row, 0); if (lv_obj_get_child_count(ib)) lv_obj_add_flag(lv_obj_get_child(ib, 0), LV_OBJ_FLAG_HIDDEN);
  lv_obj_t* o = box(ib, 20, 20, NONE); lv_obj_center(o); lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE); lv_obj_set_user_data(o, (void*)(intptr_t)(r * 1000)); lv_obj_add_event_cb(o, arrow_draw, LV_EVENT_DRAW_MAIN, nullptr);
}
static void w_add(const char* t) {
  double la, lo; if (!my_position(la, lo)) return; w_load(); if (!W) return; if (nw >= WMAX) { toast("Waypoints", "The list is full (60). Delete one first.", -1); return; }
  Wp& w = W[nw++]; memset(&w, 0, sizeof(w)); utf8_copy(w.name, *t ? t : "Waypoint", sizeof(w.name)); w.lat = (int32_t)(la * 1e6); w.lon = (int32_t)(lo * 1e6); w.ts = rtc(); w_save(); redraw();
}
static void w_here(lv_event_t*) {
  double la, lo; if (!my_position(la, lo)) { toast("Waypoints", "No position yet. Turn the GPS on and wait for a fix.", -1); return; }
  static char n[24]; snprintf(n, sizeof(n), "Waypoint %d", nw + 1); promptText("Name of this place", n, w_add);
}
static void w_menu(lv_event_t* e) {
  w_sel = (int)(intptr_t)lv_event_get_user_data(e); if (w_sel >= nw) return; char s[40]; snprintf(s, sizeof(s), "%.5f, %.5f", W[w_sel].lat / 1e6, W[w_sel].lon / 1e6);
  static const KAct A[] = { { 1, MSI_MAP, "On the map", K_MAIN }, { 2, LV_SYMBOL_EDIT, "Rename", K_NORMAL }, { 3, LV_SYMBOL_TRASH, "Delete", K_DANGER } };
  kit_sheet(W[w_sel].name, s, A, 3, [](int k) {
    if (w_sel >= nw) return; Wp& w = W[w_sel];
    if (k == 1) map_show_point(w.lat / 1e6, w.lon / 1e6, w.name);
    else if (k == 2) promptText("Name of this place", w.name, [](const char* t) { if (w_sel < nw && *t) { memset(W[w_sel].name, 0, 24); utf8_copy(W[w_sel].name, t, 24); w_save(); redraw(); } });
    else { kit_undo_flush(); w_gone = w; w_gone_at = w_sel; memmove(W + w_sel, W + w_sel + 1, (nw - w_sel - 1) * sizeof(Wp)); nw--; redraw();
      kit_undo("Waypoint deleted", 5, [](void*) { w_save(); }, [](void*) { if (nw < WMAX) { memmove(W + w_gone_at + 1, W + w_gone_at, (nw - w_gone_at) * sizeof(Wp)); W[w_gone_at] = w_gone; nw++; redraw(); } }, nullptr); }
  });
}
static void w_build() {
  w_load(); double la, lo; bool pos = my_position(la, lo); char s[64], d[16], v[24];
  MSDrive::Point p, st; int n = MSDrive::pointCount();
  if (pos && n > 1 && MSDrive::state() == MSDrive::IDLE && MSDrive::point(0, st)) {   // the way back: the nearest point of the last drive, then on towards its start
    int bi = 0; double bd = 1e12; for (int i = 0; i < n; i += 1 + n / 2000) if (MSDrive::point(i, p)) { double m = metres(la, lo, p.lat_e6 / 1e6, p.lon_e6 / 1e6); if (m < bd) { bd = m; bi = i; } }
    int k = bi; if (bd < 60) while (k > 0) { k--; if (MSDrive::point(k, p) && metres(la, lo, p.lat_e6 / 1e6, p.lon_e6 / 1e6) > 60) break; }
    MSDrive::point(k, p); double m = metres(la, lo, p.lat_e6 / 1e6, p.lon_e6 / 1e6), r = bearing(la, lo, p.lat_e6 / 1e6, p.lon_e6 / 1e6); fmt_dist_m(d, sizeof(d), m); snprintf(v, sizeof(v), "%s · %s", d, compass(r));
    fmt_dist_m(d, sizeof(d), metres(la, lo, st.lat_e6 / 1e6, st.lon_e6 / 1e6)); snprintf(s, sizeof(s), "Along the last drive. Its start is %s away", d);
    arrow(kit_row(body, MSI_TRACE, C_ACCENT, "Way back", s, v, [](lv_event_t*) { MSDrive::Point q; if (MSDrive::point(0, q)) map_show_point(q.lat_e6 / 1e6, q.lon_e6 / 1e6, "Start of the last drive"); }), r);
  }
  if (!nw) { kit_empty(body, "No waypoints yet", "Save where you are now, then find your way back to it.", "Save this place", w_here); return; }
  for (int i = nw - 1; i >= 0; i--) {
    Wp& w = W[i]; char a[16]; fmt_age(a, sizeof(a), w.ts); snprintf(s, sizeof(s), "Saved %s ago", a); *v = 0; double r = 0;
    if (pos) { r = bearing(la, lo, w.lat / 1e6, w.lon / 1e6); fmt_dist_m(d, sizeof(d), metres(la, lo, w.lat / 1e6, w.lon / 1e6)); snprintf(v, sizeof(v), "%s · %s", d, compass(r)); }
    lv_obj_t* q = kit_row(body, MSI_GPS, C_ACCENT, w.name, s, v, w_menu, (void*)(intptr_t)i); if (pos) arrow(q, r);
  }
}

// ------------------------------------------------------------------ files on the card
struct Fe { char name[48]; uint32_t size; bool dir; }; static const int FMAX = 120; static Fe* F = nullptr; static int nf = 0, f_sel = 0; static bool f_more = false; static char f_dir[96] = "/"; static uint32_t f_lag = 0;
static void size_text(char* o, size_t n, uint32_t v) { if (v >= 1048576) snprintf(o, n, "%.1f MB", v / 1048576.0); else if (v >= 1024) snprintf(o, n, "%lu KB", (unsigned long)(v / 1024)); else snprintf(o, n, "%lu B", (unsigned long)v); }
static void f_read(const char* dir) {
  if (!F) F = (Fe*)big(FMAX * sizeof(Fe)); nf = 0; f_more = false; fs::FS* c = MSSd::fs(); if (!F || !c) return;
  uint32_t t0 = millis(); MSSd::lock(); File d = c->open(dir); bool top = !dir[1];
  if (top && c->exists("/meshsonar")) { Fe& q = F[nf++]; strcpy(q.name, "meshsonar"); q.dir = true; q.size = 0; }   // on a card with many other things it is still there
  if (d && d.isDirectory()) for (;;) {
    File f = d.openNextFile(); if (!f) break; if (nf == FMAX || millis() - t0 > 500) { f.close(); f_more = true; break; }
    const char* n = strrchr(f.name(), '/'); n = n ? n + 1 : f.name(); if (*n != '.' && !(top && !strcmp(n, "meshsonar"))) { Fe& q = F[nf++]; utf8_copy(q.name, n, sizeof(q.name)); q.dir = f.isDirectory(); q.size = q.dir ? 0 : f.size(); } f.close();
  }
  if (d) d.close(); MSSd::unlock();
  std::sort(F, F + nf, [](const Fe& a, const Fe& b) { return a.dir != b.dir ? a.dir : strcasecmp(a.name, b.name) < 0; });
}
static void f_path(char* o, size_t n, int i) { snprintf(o, n, "%s%s%s", f_dir, f_dir[1] ? "/" : "", F[i].name); }
static bool ext(const char* n, const char* l) { const char* d = strrchr(n, '.'); if (!d) return false; for (const char* p = l; *p; ) { const char* e = strchr(p, ' '); size_t k = e ? e - p : strlen(p); if (strlen(d + 1) == k && strncasecmp(d + 1, p, k) == 0) return true; p += k; if (*p) p++; } return false; }
static void voice_play(const char* path);
static void f_view(const char* path, const char* name) {
  static const int MX = 6000; char* b = (char*)big(MX + 1); if (!b) return; MSSd::lock(); File f = MSSd::fs()->open(path, "r"); size_t n = f ? f.read((uint8_t*)b, MX) : 0, all = f ? f.size() : 0; if (f) f.close(); MSSd::unlock();
  for (size_t i = 0; i < n; i++) if ((uint8_t)b[i] < 32 && b[i] != '\n') b[i] = b[i] == '\t' ? ' ' : b[i] == '\r' ? '\n' : '.'; b[n] = 0; for (int k = 0; k < 3 && n && (uint8_t)b[n - 1] >= 0x80; k++) b[--n] = 0;
  char s[40], z[16]; size_text(z, sizeof(z), all); snprintf(s, sizeof(s), all > MX ? "%s, the first 6 KB" : "%s", z);
  lv_obj_t* l = kit_sheet_open(name, s, 200); lv_obj_t* t = label(l, &ms_font_11, C_TEXT, n ? b : "Empty"); lv_obj_set_width(t, kit_sheet_w() - 6); lv_label_set_long_mode(t, LV_LABEL_LONG_WRAP); heap_caps_free(b);
}
static void f_menu(lv_event_t* e) {
  f_sel = (int)(intptr_t)lv_event_get_user_data(e); if (f_sel >= nf) return; Fe& q = F[f_sel];
  if (q.dir) { char p[150]; f_path(p, sizeof(p), f_sel); if (strlen(p) < sizeof(f_dir)) { strcpy(f_dir, p); redraw(); } return; }
  KAct a[3]; int n = 0; char z[16]; size_text(z, sizeof(z), q.size);
  if (ext(q.name, "txt csv json gpx kml log md xml cfg ini")) a[n++] = { 1, LV_SYMBOL_EYE_OPEN, "View", K_MAIN }; if (ext(q.name, "wav")) a[n++] = { 2, MSI_PLAY, "Play", K_MAIN }; a[n++] = { 3, LV_SYMBOL_TRASH, "Delete", K_DANGER };
  kit_sheet(q.name, z, a, n, [](int k) {
    static char p[150]; if (f_sel >= nf) return; f_path(p, sizeof(p), f_sel);
    if (k == 1) f_view(p, F[f_sel].name); else if (k == 2) voice_play(p);
    else askHold("Delete this file?", F[f_sel].name, "delete", [](void*) { MSSd::lock(); bool ok = MSSd::fs() && MSSd::fs()->remove(p); MSSd::unlock(); toast("Files", ok ? "Deleted" : "The card refused it", -1); redraw(); }, nullptr);
  });
}
static void f_build() {
  if (!MSSd::mounted()) { need_card(); return; }
  f_read(f_dir);
  if (f_dir[1]) kit_row(body, LV_SYMBOL_UP, C_MUTED, "Up one folder", f_dir, nullptr, [](lv_event_t*) { char* p = strrchr(f_dir, '/'); if (p == f_dir) f_dir[1] = 0; else if (p) *p = 0; redraw(); });
  else {
    static const struct { MSCardLog::What w; const char *ic, *t, *s; } K[3] = { { MSCardLog::DRIVES, MSI_MAP, "Save drives", "CSV and GPX when a drive ends" }, { MSCardLog::MESSAGES, MSI_CHATS, "Save messages", "Plain text. Keep the card safe" }, { MSCardLog::PACKETS, MSI_PACKETS, "Save packets", "Everything heard, a file a day" } };
    kit_caption(body, "Kept on the card by itself");
    for (auto& k : K) kit_switch_row(body, k.ic, k.t, k.s, MSCardLog::on(k.w), [](lv_event_t* e) { MSCardLog::What w = (MSCardLog::What)(intptr_t)lv_event_get_user_data(e); MSCardLog::set(w, !MSCardLog::on(w)); redraw(); }, (void*)(intptr_t)k.w);
    kit_caption(body, MSSd::stateText());
  }
  for (int i = 0; i < nf; i++) { char z[16] = ""; if (!F[i].dir) size_text(z, sizeof(z), F[i].size); kit_row(body, F[i].dir ? LV_SYMBOL_DIRECTORY : ext(F[i].name, "wav mp3") ? LV_SYMBOL_AUDIO : ext(F[i].name, "bmp png jpg") ? LV_SYMBOL_IMAGE : MSI_PACKETS, F[i].dir ? C_ACCENT : C_MUTED, F[i].name, nullptr, z, f_menu, (void*)(intptr_t)i); }
  if (!nf) kit_empty(body, "Empty folder", nullptr); if (f_more) para("There are more files here than this list shows.");
}

// ------------------------------------------------------------------ backup and restore
static const char* BDIR = "/meshsonar/backup"; static uint8_t bk = 0; static char bk_msg[96] = ""; static int bk_ch, bk_ct, bk_set; static char bk_path[96]; static File bk_f; static char* bk_b = nullptr; static size_t bk_n = 0, bk_at = 0;   // bk 1 saving, 2 reading, 3 restoring
static void bk_say(const char* t) { snprintf(bk_msg, sizeof(bk_msg), "%s", t); redraw(); }
static void bk_save(lv_event_t*) { if (bk || wj.on) return; if (!MSBackup::cardSaveBegin()) { toast("Backup", "The radio is busy, try again", -1); return; } bk = 1; bk_say("Collecting"); }
static void bk_restore(void*) {
  if (bk) return; MSSd::lock(); bk_f = MSSd::fs()->open(bk_path, "r"); bk_n = bk_f ? bk_f.size() : 0; MSSd::unlock();
  if (bk_n < 20 || bk_n > 1500000 || !(bk_b = (char*)big(bk_n + 1))) { if (bk_f) bk_f.close(); toast("Restore", "That file cannot be read", -1); return; } bk_at = 0; bk = 2; bk_say("Reading the file");
}
static void bk_loop() {
  char s[96];
  if (bk == 1) {
    char* f; size_t n; int r = MSBackup::cardSaveStep(&f, &n, &bk_ch, &bk_ct); if (r == 0) return; bk = 0; if (r < 0) { bk_say("Not enough free memory"); return; }
    char nm[40]; strcpy(nm, "backup-"); stamp(nm + 7, 24); strcat(nm, ".json"); bk_say("Writing to the card");
    if (!card_write(BDIR, nm, (uint8_t*)f, n, [](bool ok) { char s[96]; if (ok) snprintf(s, sizeof(s), "Saved: settings, %d channels, %d contacts", bk_ch, bk_ct); else strcpy(s, "The card did not take the file"); bk_say(s); })) bk_say("The card is busy, try again");
  } else if (bk == 2) {
    MSSd::lock(); size_t k = LV_MIN((size_t)16384, bk_n - bk_at), g = bk_f.read((uint8_t*)bk_b + bk_at, k); MSSd::unlock(); bk_at += g;
    if (g == k && bk_at < bk_n) return; MSSd::lock(); bk_f.close(); bk_f = File(); MSSd::unlock(); bk_b[bk_at] = 0;
    if (g != k || !MSBackup::cardRestoreBegin(bk_b, bk_n)) { heap_caps_free(bk_b); bk_b = nullptr; bk = 0; bk_say("That file is not a MeshSonar backup"); return; } bk_b = nullptr; bk = 3; bk_say("Restoring");
  } else if (bk == 3) {
    int r = MSBackup::cardRestoreStep(&bk_set, &bk_ch, &bk_ct); if (!r) return; bk = 0; if (r < 0) { bk_say("Restore failed"); return; }
    snprintf(s, sizeof(s), "Restored %d settings, %d channels, %d contacts.%s", bk_set, bk_ch, bk_ct, bk_set ? " The radio restarts in 10 seconds." : ""); bk_say(s);
  }
}
static void bk_build() {
  if (!MSSd::mounted()) { need_card(); return; }
  para("Contacts, channels and settings in one file on the card. This radio's private key, passwords and PINs are never in it. Channel keys are: keep the file private.");
  lv_obj_t* r = line(); kit_btn(r, 150, MSI_UPDATES, "Back up now", bk || wj.on ? K_NORMAL : K_MAIN, bk_save); if (*bk_msg) para(bk_msg, C_TEXT);
  f_read(BDIR); int n = 0;
  for (int i = nf - 1; i >= 0; i--) {
    if (F[i].dir || !ext(F[i].name, "json")) continue; if (!n++) kit_caption(body, "On the card. Tap one to restore it"); char z[16]; size_text(z, sizeof(z), F[i].size);
    char t[40]; if (strncmp(F[i].name, "backup-", 7) || !stamp_text(F[i].name + 7, t, sizeof(t))) utf8_copy(t, F[i].name, sizeof(t));
    kit_row(body, MSI_PACKETS, C_MUTED, t, nullptr, z, [](lv_event_t* e) { int i = (int)(intptr_t)lv_event_get_user_data(e); if (i >= nf || bk) return; snprintf(bk_path, sizeof(bk_path), "%s/%s", BDIR, F[i].name);
      askHold("Restore this backup?", "Settings and channels in the file replace the ones here. Contacts are added or updated, none are removed. Then the radio restarts.", "restore", bk_restore, nullptr); }, (void*)(intptr_t)i);
  }
}

// ------------------------------------------------------------------ voice notes
#ifdef MS_HAS_MIC
static const char* VDIR = "/meshsonar/voice"; static lv_obj_t *v_btn, *v_time, *v_meter; static File v_f; static char v_tmp[80], v_name[80]; static uint32_t v_w = 0, v_load = 0, v_tot = 0, v_ui = 0; static uint8_t v_st = 0;   // 1 recording, 2 playing
static void wav_head(uint8_t* h, uint32_t n) { memset(h, 0, 44); auto p = [&](int o, uint32_t v, int k) { memcpy(h + o, &v, k); }; memcpy(h, "RIFF", 4); p(4, 36 + n * 2, 4); memcpy(h + 8, "WAVEfmt ", 8); p(16, 16, 4); p(20, 1, 2); p(22, 1, 2); p(24, MSMic::RATE, 4); p(28, MSMic::RATE * 2, 4); p(32, 2, 2); p(34, 16, 2); memcpy(h + 36, "data", 4); p(40, n * 2, 4); }
static void v_rec(lv_event_t*) {
  if (v_st == 1) { MSMic::recStop(); return; } if (v_st == 2) { MSMic::playStop(); return; } const char* why = ""; if (wj.on) return;
  char t[24]; stamp(t, sizeof(t)); double la, lo; int n = snprintf(v_name, sizeof(v_name), "%s/%s", VDIR, t); if (my_position(la, lo)) n += snprintf(v_name + n, sizeof(v_name) - n, "_%.4f_%.4f", la, lo); strcpy(v_name + n, ".wav"); snprintf(v_tmp, sizeof(v_tmp), "%s/rec.tmp", VDIR);
  MSSd::lock(); bool ok = mk_dir(VDIR); if (ok) { v_f = MSSd::fs()->open(v_tmp, "w"); ok = (bool)v_f; } uint8_t h[44]; wav_head(h, 0); if (ok) ok = v_f.write(h, 44) == 44; MSSd::unlock();
  if (!ok) { toast("Voice notes", "The card did not take the file", -1); return; }
  if (!MSMic::recStart(&why)) { MSSd::lock(); v_f.close(); v_f = File(); MSSd::fs()->remove(v_tmp); MSSd::unlock(); toast("Voice notes", why, -1); return; }
  v_w = 0; v_st = 1; redraw();
}
static void v_rec_end() {
  uint8_t h[44]; wav_head(h, v_w); MSSd::lock(); bool ok = v_f.seek(0) && v_f.write(h, 44) == 44; v_f.close(); v_f = File(); if (v_w < MSMic::RATE / 2) { MSSd::fs()->remove(v_tmp); ok = true; } else ok = ok && MSSd::fs()->rename(v_tmp, v_name); MSSd::unlock();
  MSMic::freeBuf(); v_st = 0; if (!ok) toast("Voice notes", "The card did not keep the note", -1); redraw();
}
static void voice_play(const char* path) {
  if (v_st) return; MSSd::lock(); v_f = MSSd::fs()->open(path, "r"); uint8_t h[44]; bool ok = v_f && v_f.read(h, 44) == 44 && !memcmp(h, "RIFF", 4) && !memcmp(h + 36, "data", 4) && h[22] == 1 && h[34] == 16 && *(uint16_t*)(h + 24) == MSMic::RATE; v_tot = ok ? (v_f.size() - 44) / 2 : 0; if (!ok && v_f) { v_f.close(); v_f = File(); } MSSd::unlock();
  if (!ok) { toast("Voice notes", "Only notes made on this radio can be played", -1); return; }
  if (!MSMic::playStart(v_tot)) { MSSd::lock(); v_f.close(); v_f = File(); MSSd::unlock(); toast("Voice notes", "Not enough free memory", -1); return; }
  v_load = 0; v_st = 2; redraw();
}
static void v_loop(uint32_t now) {
  if (v_st == 1) {
    if (cur_page != P_TOOL2 || mode != T2_VOICE) MSMic::recStop();      // leaving the page ends the note, and keeps it
    bool on = MSMic::recording(); uint32_t have = MSMic::samples() - v_w, k = LV_MIN(have, 4096u);
    if (k && (k == 4096 || !on)) { MSSd::lock(); bool ok = v_f.write((const uint8_t*)(MSMic::data() + v_w), k * 2) == k * 2; MSSd::unlock(); if (!ok) { MSMic::recStop(); if (!on) v_rec_end(); return; } v_w += k; }
    else if (!on) { v_rec_end(); return; }
  } else if (v_st == 2) {
    if (v_f && MSMic::playing()) { uint32_t k = LV_MIN(8192u, v_tot - v_load); MSSd::lock(); size_t g = v_f.read((uint8_t*)(MSMic::playBuf() + v_load), k * 2); v_load += g / 2; MSMic::playLoaded(v_load); if (!g || v_load >= v_tot) { v_f.close(); v_f = File(); } MSSd::unlock(); if (!g) MSMic::playStop(); }
    if (!MSMic::playing()) { if (v_f) { MSSd::lock(); v_f.close(); v_f = File(); MSSd::unlock(); } MSMic::freeBuf(); v_st = 0; redraw(); return; }
  } else return;
  if (now - v_ui > 200 && cur_page == P_TOOL2 && mode == T2_VOICE && v_time) { v_ui = now; refresh_tool2(); }
}
static int v_sel = 0;
static void v_build() {
  if (!MSSd::mounted()) { v_time = nullptr; need_card(); return; }
  lv_obj_t* r = line(10); v_btn = kit_btn(r, 110, v_st ? LV_SYMBOL_STOP : nullptr, v_st ? "Stop" : "Record", v_st == 1 ? K_DANGER : K_MAIN, v_rec);
  lv_obj_t* c = box(r, SW - 136, 30, NONE); v_time = label(c, &ms_font_13, C_TEXT, ""); lv_obj_set_pos(v_time, 0, 0); v_meter = kit_progress(c, SW - 140, 0, C_ACCENT); lv_obj_set_pos(v_meter, 0, 21);
  f_read(VDIR); int n = 0;
  for (int i = nf - 1; i >= 0; i--) {
    Fe& q = F[i]; if (q.dir || !ext(q.name, "wav")) continue; n++; char t[40], s[56], v[12]; int y, mo, d, h, m, sc; float la = 0, lo = 0; int g = sscanf(q.name, "%4d%2d%2d-%2d%2d%2d_%f_%f", &y, &mo, &d, &h, &m, &sc, &la, &lo);
    if (!stamp_text(q.name, t, sizeof(t))) utf8_copy(t, q.name, sizeof(t));
    if (g >= 8) snprintf(s, sizeof(s), "%.4f, %.4f", la, lo); else strcpy(s, "No position"); int z = q.size / (MSMic::RATE * 2); snprintf(v, sizeof(v), "%d:%02d", z / 60, z % 60);
    kit_row(body, LV_SYMBOL_AUDIO, C_ACCENT, t, s, v, [](lv_event_t* e) {
      v_sel = (int)(intptr_t)lv_event_get_user_data(e); if (v_sel >= nf || v_st) return; float la, lo; bool p = sscanf(F[v_sel].name, "%*d-%*d_%f_%f", &la, &lo) == 2; KAct a[3]; int n = 0; a[n++] = { 1, MSI_PLAY, "Play", K_MAIN }; if (p) a[n++] = { 2, MSI_MAP, "On the map", K_NORMAL }; a[n++] = { 3, LV_SYMBOL_TRASH, "Delete", K_DANGER };
      kit_sheet("Voice note", F[v_sel].name, a, n, [](int k) { if (v_sel >= nf) return; static char p[120]; snprintf(p, sizeof(p), "%s/%s", VDIR, F[v_sel].name); float la, lo;
        if (k == 1) voice_play(p); else if (k == 2) { if (sscanf(F[v_sel].name, "%*d-%*d_%f_%f", &la, &lo) == 2) map_show_point(la, lo, "Voice note"); } else askHold("Delete this note?", F[v_sel].name, "delete", [](void*) { MSSd::lock(); MSSd::fs()->remove(p); MSSd::unlock(); redraw(); }, nullptr); });
    }, (void*)(intptr_t)i);
  }
  if (!n && !v_st) para("No notes yet. A note is up to 60 seconds and stays on the card; nothing is sent.");
}
static void v_refresh() {
  if (!v_time) return; char b[32]; uint32_t s = v_st == 1 ? MSMic::samples() : v_st == 2 ? MSMic::played() : 0, t = v_st == 2 ? v_tot : (uint32_t)MSMic::MAX_S * MSMic::RATE;
  snprintf(b, sizeof(b), v_st == 1 ? "%lu:%02lu, up to 1:00" : v_st == 2 ? "Playing %lu:%02lu" : "Up to 60 seconds", (unsigned long)(s / MSMic::RATE / 60), (unsigned long)(s / MSMic::RATE % 60)); lbl_set(v_time, b);
  kit_progress_set(v_meter, v_st == 1 ? MSMic::level() : v_st == 2 && t ? (int)((uint64_t)s * 100 / t) : 0);
}
#else
static lv_obj_t* v_time = nullptr;
static void voice_play(const char*) { toast("Files", "This radio plays no sound files", -1); }
static void v_loop(uint32_t) { }
static void v_build() { }
static void v_refresh() { }
#endif

// ------------------------------------------------------------------ the page
static void head() {
  kit_bar(page, SW, MN[mode], true); lv_obj_t* h = lv_obj_get_child(page, lv_obj_get_child_count(page) - 1); lv_obj_move_to_index(h, 0);
  if (mode == T2_WAY) kit_bar_btn(h, LV_SYMBOL_PLUS, K_MAIN, w_here); if (mode == T2_FILES && MSSd::mounted()) kit_bar_btn(h, LV_SYMBOL_REFRESH, K_NORMAL, [](lv_event_t*) { redraw(); });
}
static int shown = -1;
void build_tool2() { page = pages[P_TOOL2] = make_page(false); body = scroll_list(page, SW, CH() - 30); lv_obj_set_pos(body, 0, 30); lv_obj_set_style_pad_row(body, 0, 0); shown = -1; stale = true; }
void tool2_release() { if (cur_page != P_TOOL2 && body && mode != T2_LINK && mode != T2_VOICE && lv_obj_get_child_count(body)) { lv_obj_clean(body); stale = true; } }
void refresh_tool2() {
  if (!page) return;
  if (shown != mode) { if (shown >= 0) lv_obj_delete(lv_obj_get_child(page, 0)); head(); shown = mode; stale = true; lv_obj_scroll_to_y(body, 0, LV_ANIM_OFF); }
  if (mode == T2_WAY && millis() - f_lag > 5000 && lv_obj_get_scroll_y(body) < 8 && !lv_indev_active() && !focus_on()) { f_lag = millis(); stale = true; }   // distances as you move
  if (stale) {
    stale = false; int y = lv_obj_get_scroll_y(body); v_time = nullptr; lv_obj_clean(body);
    switch (mode) { case T2_LINK: lt_build(); break; case T2_WAY: w_build(); break; case T2_FILES: f_build(); break; case T2_BACKUP: bk_build(); break; case T2_VOICE: v_build(); break; }
    lv_obj_update_layout(body); lv_obj_scroll_to_y(body, y, LV_ANIM_OFF);
  }
  if (mode == T2_LINK) lt_refresh(); if (mode == T2_VOICE) v_refresh();
}
void tool2_open(int m) { if (m < 0 || m >= T2_COUNT) return; if (m != mode || m == T2_LINK) stale = true; mode = m; if (m == T2_FILES) strcpy(f_dir, "/"); stale = true; if (cur_page == P_TOOL2) refresh_tool2(); else showPage(P_TOOL2); }
void tool2_loop(uint32_t now) {
  card_step(); MSCardLog::loop(now); lt_loop(now); if (bk) bk_loop(); v_loop(now);
  static uint32_t t = 0; if (lt.on && cur_page == P_TOOL2 && mode == T2_LINK && now - t > 1000) { t = now; refresh_tool2(); }
}
}
