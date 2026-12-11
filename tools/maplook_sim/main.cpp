// LVGL 9.2.2 host render of the firmware's MSMapLook drawing (the real src/ui/MSMapLook.cpp), for a check without the radio.
// Built and run by tools/maplook_sim/build.sh.
#include <lvgl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>
#include "MSMapLook.h"
#include "MSUIPriv.h"

namespace MSUI { lv_color_t C(uint32_t hex) { return lv_color_hex(hex); } uint8_t theme_id = 0; }
using namespace MSMapLook;

static int W, H;
static std::vector<uint32_t> fb;
static void flush(lv_display_t* d, const lv_area_t* a, uint8_t* px) {
  int w = lv_area_get_width(a);
  for (int y = a->y1; y <= a->y2; y++) memcpy(&fb[y * W + a->x1], px + (size_t)(y - a->y1) * w * 4, w * 4);
  lv_display_flush_ready(d);
}
static uint32_t ticks = 0;
static uint32_t tick() { return ticks += 5; }

typedef void (*Scene)(lv_layer_t*, const lv_area_t&);
static Scene scene;
static void draw_cb(lv_event_t* e) { lv_area_t a; lv_obj_get_coords((lv_obj_t*)lv_event_get_target(e), &a); scene(lv_event_get_layer(e), a); }

static void text(lv_layer_t* L, int x, int y, const char* t, uint32_t col = 0x9AA8B5) {
  lv_draw_label_dsc_t d; lv_draw_label_dsc_init(&d); d.text = t; d.font = &ms_font_11; d.color = lv_color_hex(col);
  lv_area_t ar = { x, y, x + 300, y + 16 }; lv_draw_label(L, &d, &ar);
}

// a fake map: graphite land, a lighter road grid and a water patch, so contrast reads as on the radio
static void fake_map(lv_layer_t* L, const lv_area_t& a) {
  lv_draw_rect_dsc_t r; lv_draw_rect_dsc_init(&r); r.bg_color = lv_color_hex(0x1A2129); lv_draw_rect(L, &r, &a);
  r.bg_color = lv_color_hex(0x16324A); lv_area_t w = { a.x1 + W * 2 / 3, a.y1 + H / 2, a.x2, a.y2 }; lv_draw_rect(L, &r, &w);
  lv_draw_line_dsc_t ld; lv_draw_line_dsc_init(&ld); ld.color = lv_color_hex(0x3A4552); ld.width = 3;
  for (int x = 40; x < W; x += 70) { ld.p1.x = a.x1 + x; ld.p1.y = a.y1; ld.p2.x = a.x1 + x + 30; ld.p2.y = a.y2; lv_draw_line(L, &ld); }
  for (int y = 30; y < H; y += 55) { ld.p1.x = a.x1; ld.p1.y = a.y1 + y; ld.p2.x = a.x2; ld.p2.y = a.y1 + y + 10; lv_draw_line(L, &ld); }
}

// grid: one row per set, columns repeater active / degraded / silent / mine / room / companion / sensor, at size M
static uint8_t g_icon = SIZE_M;
static void grid(lv_layer_t* L, const lv_area_t& a) {
  fake_map(L, a);
  struct C { uint8_t role, st, ring; bool mine; const char* t; };
  C cols[] = { { ROLE_REPEATER, ST_ACTIVE, RING_SOLID, false, "today" }, { ROLE_REPEATER, ST_DEGRADED, RING_DASHED, false, "week" },
               { ROLE_REPEATER, ST_SILENT, RING_NONE, false, "older" }, { ROLE_REPEATER, ST_ACTIVE, RING_SOLID, true, "mine" },
               { ROLE_ROOM, ST_ACTIVE, RING_SOLID, false, "room" }, { ROLE_COMPANION, ST_PLAIN, RING_SOLID, false, "person" },
               { ROLE_SENSOR, ST_PLAIN, RING_SOLID, false, "sensor" }, { ROLE_OBSERVER, ST_ACTIVE, RING_SOLID, false, "observer" } };
  for (int s = 0; s < 3; s++) {
    look.set = s; look.icon = g_icon;
    float sc = scale();
    int rowh = H / 3, y = a.y1 + s * rowh + rowh * 2 / 3;
    text(L, a.x1 + 4, a.y1 + s * rowh + 2, setName(s), 0xF0F4F7);
    for (int c = 0; c < 8; c++) {
      int x = a.x1 + 30 + c * ((W - 40) / 8);
      drawSymbol(L, x, y - (headLift(cols[c].role, sc) ? 0 : headRadius(cols[c].role, sc)), cols[c].role, cols[c].st, cols[c].ring, sc, cols[c].mine);
      if (s == 2) text(L, x - 14, a.y2 - 14, cols[c].t);
    }
  }
}

// a 320 x 240 map screen: symbols with names placed right of the head as the firmware does
struct Pt { int x, y; uint8_t role, st, ring; uint8_t key; const char* name; };
static const Pt pts[] = { { 60, 70, ROLE_REPEATER, ST_ACTIVE, RING_SOLID, 0xA1, "Columbus North Tower" },
                          { 150, 120, ROLE_REPEATER, ST_DEGRADED, RING_DASHED, 0x3F, "Clintonville" },
                          { 90, 180, ROLE_ROOM, ST_ACTIVE, RING_SOLID, 0x07, "OSU Room" },
                          { 220, 80, ROLE_REPEATER, ST_SILENT, RING_NONE, 0xE2, "Hilltop" },
                          { 200, 200, ROLE_COMPANION, ST_PLAIN, RING_SOLID, 0x55, "Andy V4" },
                          { 250, 150, ROLE_REPEATER, ST_ACTIVE, RING_SOLID, 0x9C, "Easton Rptr" } };
static void map_scene(lv_layer_t* L, const lv_area_t& a) {
  fake_map(L, a);
  float sc = scale();
  for (const Pt& p : pts) drawSymbol(L, a.x1 + p.x, a.y1 + p.y, p.role, p.st, p.ring, sc);
  for (const Pt& p : pts) {
    if (p.role == ROLE_SENSOR) continue;
    char hash[4], name[64]; uint8_t k[2] = { p.key, 0 };
    labelText(k, p.name, hash, sizeof(hash), name, sizeof(name));
    int w, h; labelSize(hash, name, w, h);
    int hy = p.y - headLift(p.role, sc), gap = headRadius(p.role, sc) + 3;
    int x = p.x + gap; if (x + w > W - 46) x = p.x - gap - w;
    drawLabel(L, a.x1 + x, a.y1 + hy - h / 2, hash, name, p.st);
  }
}

static void render(const char* out, int w, int h, Scene s) {
  W = w; H = h; fb.assign(w * h, 0); scene = s;
  static lv_display_t* d = nullptr;
  static std::vector<uint8_t> buf;
  if (d) lv_display_delete(d);
  d = lv_display_create(w, h);
  buf.assign((size_t)w * 40 * 4, 0);   // strips, like the radio's partial buffer
  lv_display_set_buffers(d, buf.data(), nullptr, buf.size(), LV_DISPLAY_RENDER_MODE_PARTIAL);
  lv_display_set_flush_cb(d, flush);
  lv_obj_t* scr = lv_obj_create(nullptr);
  lv_obj_set_style_bg_color(scr, lv_color_hex(0x0D1B26), 0);
  lv_obj_t* o = lv_obj_create(scr); lv_obj_remove_style_all(o); lv_obj_set_size(o, w, h); lv_obj_set_pos(o, 0, 0);
  lv_obj_add_event_cb(o, draw_cb, LV_EVENT_DRAW_MAIN_END, nullptr);
  lv_screen_load(scr);
  lv_refr_now(d);
  FILE* f = fopen(out, "wb"); fprintf(f, "P6\n%d %d\n255\n", w, h);
  for (uint32_t p : fb) { uint8_t c[3] = { (uint8_t)(p >> 16), (uint8_t)(p >> 8), (uint8_t)p }; fwrite(c, 1, 3, f); }
  fclose(f);
  lv_obj_delete(scr);
}

int main() {
  lv_init(); lv_tick_set_cb(tick);
  const char* sizes[] = { "s", "m", "l", "xl" };
  char fn[64];
  for (int i = 0; i < 4; i++) { g_icon = i; snprintf(fn, sizeof(fn), "out/grid-%s.ppm", sizes[i]); render(fn, 400, 240, grid); }
  struct V { const char* n; Look l; } vs[] = {
    { "beacon-default", { BEACON, SIZE_M, SHOW_BOTH, STYLE_PILL, FONT_PLEX_SANS, INK_WHITE, SIZE_M } },
    { "chart-default", { CHART, SIZE_M, SHOW_BOTH, STYLE_CAPS, FONT_PLEX_MONO, INK_WHITE, SIZE_M } },
    { "pulse-default", { PULSE, SIZE_M, SHOW_BOTH, STYLE_OUTLINE, FONT_PLEX_SANS, INK_WHITE, SIZE_M } },
    { "beacon-xl-l", { BEACON, SIZE_XL, SHOW_BOTH, STYLE_PILL, FONT_PLEX_SANS, INK_WHITE, SIZE_L } },
    { "beacon-s-s", { BEACON, SIZE_S, SHOW_BOTH, STYLE_PILL, FONT_PLEX_SANS, INK_WHITE, SIZE_S } },
    { "outline-warm-mono", { BEACON, SIZE_M, SHOW_BOTH, STYLE_OUTLINE, FONT_PLEX_MONO, INK_WARM, SIZE_M } },
    { "caps-status", { PULSE, SIZE_M, SHOW_BOTH, STYLE_CAPS, FONT_PLEX_SANS, INK_STATUS, SIZE_M } },
    { "hash-only", { CHART, SIZE_M, SHOW_HASH, STYLE_PILL, FONT_PLEX_SANS, INK_WHITE, SIZE_M } },
    { "standard-grey", { BEACON, SIZE_M, SHOW_NAME, STYLE_PILL, FONT_STANDARD, INK_GREY, SIZE_M } },
  };
  for (auto& v : vs) { look = v.l; snprintf(fn, sizeof(fn), "out/map-%s.ppm", v.n); render(fn, 320, 240, map_scene); }
  look.set = BEACON;
  // legend swatch size (sc 0.4)
  return 0;
}
