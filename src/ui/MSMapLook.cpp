// The Map look on the screen map: see MSMapLook.h. Drawing is a port of the website's src/components/map/symbols.ts drawSymbol
// (and the app's lib/ui/map/icon_set_painter.dart) to LVGL's draw primitives, so a repeater reads the same on all of them.
#include "MSMapLook.h"

#include <Arduino.h>
#include <Preferences.h>
#include <math.h>
#include <string.h>

#include "MSThemePal.h"
#include "MSUIPriv.h"

LV_FONT_DECLARE(ms_plex_sans_11);
LV_FONT_DECLARE(ms_plex_sans_13);
LV_FONT_DECLARE(ms_plex_sans_15);
LV_FONT_DECLARE(ms_plex_mono_11);
LV_FONT_DECLARE(ms_plex_mono_13);
LV_FONT_DECLARE(ms_plex_mono_15);

using namespace MSUI;

namespace MSMapLook {

// ---- the website's Map Definition (symbols.set.sets): sprite points
struct SetDef { float w, h, headFromTip, headR, dotR; bool bottom; uint8_t style, font; };
static const SetDef SETS[SET_COUNT] = {
  { 35, 46, 30, 14.6f, 8.4f, true, STYLE_PILL, FONT_PLEX_SANS },     // Beacon
  { 35, 35, 0, 13.4f, 7.4f, false, STYLE_CAPS, FONT_PLEX_MONO },     // Chart
  { 42, 42, 0, 13.4f, 6.6f, false, STYLE_OUTLINE, FONT_PLEX_SANS },  // Pulse
};
// the look colours on the dark map (labels.spec.look, symbols.set look)
static const uint32_t ACCENT = 0xFF7A00, ON_ACCENT = 0x1A0B00, PAPER = 0x11161D, RIM = 0xFFFFFF, INK = 0xE3E8EE, PLAIN = 0xAEB8C4;
static const uint32_t ST_RGB[4] = { PLAIN, 0x5AB0EE, 0xF0B440, 0x8B95A3 };   // plain, active, degraded, silent
static const uint32_t INKS[INK_COUNT] = { 0xF4F6F8, 0xC3CCD6, 0xFFD9B3, 0xF4F6F8 };
static const uint32_t HASH = 0xFF7A00, HALO = 0x0B0F14;
static const float SIZES[SIZE_COUNT] = { 0.85f, 1.0f, 1.25f, 1.5f };
// the site's sprite points to this screen's pixels at size M: a Beacon pin is 32 px tall, a hexagon 25 px across (checked in an
// LVGL 9.2.2 render of this file: at 0.6 the tower glyph lost its waves on a 2.8" screen)
#ifdef MS_NO_TOUCH   // nobody has to hit a pin with a finger: smaller ones leave more of the map to see
static const float BASE = 0.55f;
#else
static const float BASE = 0.7f;
#endif

Look look = { BEACON, SIZE_M, SHOW_BOTH, STYLE_PILL, FONT_PLEX_SANS, INK_WHITE, SIZE_M };

static uint8_t clampu(uint8_t v, uint8_t n, uint8_t def) { return v < n ? v : def; }

void load() {
  Preferences p;
  if (!p.begin("msmap", true)) return;
  look.set = clampu(p.getUChar("lset", BEACON), SET_COUNT, BEACON);
  look.icon = clampu(p.getUChar("licon", SIZE_M), SIZE_COUNT, SIZE_M);
  look.show = clampu(p.getUChar("lshow", SHOW_BOTH), SHOW_COUNT, SHOW_BOTH);
  look.style = clampu(p.getUChar("lstyle", SETS[look.set].style), STYLE_COUNT, STYLE_PILL);
  look.font = clampu(p.getUChar("lfont", SETS[look.set].font), FONT_COUNT, FONT_PLEX_SANS);
  look.ink = clampu(p.getUChar("link", INK_WHITE), INK_COUNT, INK_WHITE);
  look.name = clampu(p.getUChar("lname", SIZE_M), SIZE_XL, SIZE_M);
  p.end();
}
void save() {
  Preferences p;
  if (!p.begin("msmap", false)) return;
  p.putUChar("lset", look.set); p.putUChar("licon", look.icon); p.putUChar("lshow", look.show); p.putUChar("lstyle", look.style);
  p.putUChar("lfont", look.font); p.putUChar("link", look.ink); p.putUChar("lname", look.name);
  p.end();
}
void reset() { look = { BEACON, SIZE_M, SHOW_BOTH, STYLE_PILL, FONT_PLEX_SANS, INK_WHITE, SIZE_M }; }
void pickSet(uint8_t s) {
  if (s >= SET_COUNT) return;
  look.set = s; look.style = SETS[s].style; look.font = SETS[s].font;
}

const char* setName(uint8_t s) { static const char* n[] = { "Beacon", "Chart", "Pulse" }; return s < SET_COUNT ? n[s] : "?"; }
const char* setHint(uint8_t s) {
  static const char* n[] = { "Pins, outline is status",
                             "Flight-chart symbols",
                             "Discs in the status color" };
  return s < SET_COUNT ? n[s] : "";
}
const char* showName(uint8_t s) { static const char* n[] = { "Name + hash", "Name", "Hash" }; return s < SHOW_COUNT ? n[s] : "?"; }
const char* styleName(uint8_t s) { static const char* n[] = { "Pill", "Outline", "Caps" }; return s < STYLE_COUNT ? n[s] : "?"; }
const char* fontName(uint8_t s) { static const char* n[] = { "Plex Sans", "Plex Mono", "Standard" }; return s < FONT_COUNT ? n[s] : "?"; }
const char* inkName(uint8_t s) { static const char* n[] = { "White", "Gray", "Warm", "Status" }; return s < INK_COUNT ? n[s] : "?"; }
const char* sizeName(uint8_t s) { static const char* n[] = { "S", "M", "L", "XL" }; return s < SIZE_COUNT ? n[s] : "?"; }

static int find(const char* v, const char* const* names, int n) {
  for (int i = 0; i < n; i++) if (strcasecmp(v, names[i]) == 0) return i;
  return -1;
}
bool parse(const char* args, char* err, int errn) {
  static const char* sets[] = { "beacon", "chart", "pulse" };
  static const char* shows[] = { "both", "name", "hash" };
  static const char* styles[] = { "pill", "outline", "caps" };
  static const char* fonts[] = { "plex-sans", "plex-mono", "standard" };
  static const char* inks[] = { "white", "grey", "warm", "status" };
  static const char* sizes[] = { "s", "m", "l", "xl" };
  char buf[160]; strncpy(buf, args, sizeof(buf) - 1); buf[sizeof(buf) - 1] = 0;
  Look nl = look;
  for (char* tok = strtok(buf, " "); tok; tok = strtok(nullptr, " ")) {
    if (strcmp(tok, "reset") == 0) { Look d = { BEACON, SIZE_M, SHOW_BOTH, STYLE_PILL, FONT_PLEX_SANS, INK_WHITE, SIZE_M }; nl = d; continue; }
    char* eq = strchr(tok, '=');
    if (!eq) { snprintf(err, errn, "expected key=value: %s", tok); return false; }
    *eq = 0; const char* k = tok; const char* v = eq + 1; int i;
    if (strcmp(k, "set") == 0 && (i = find(v, sets, 3)) >= 0) { nl.set = i; nl.style = SETS[i].style; nl.font = SETS[i].font; }
    else if (strcmp(k, "icon") == 0 && (i = find(v, sizes, 4)) >= 0) nl.icon = i;
    else if (strcmp(k, "show") == 0 && (i = find(v, shows, 3)) >= 0) nl.show = i;
    else if (strcmp(k, "style") == 0 && (i = find(v, styles, 3)) >= 0) nl.style = i;
    else if (strcmp(k, "font") == 0 && (i = find(v, fonts, 3)) >= 0) nl.font = i;
    else if (strcmp(k, "ink") == 0 && (i = find(v, inks, 4)) >= 0) nl.ink = i;
    else if (strcmp(k, "name") == 0 && (i = find(v, sizes, 3)) >= 0) nl.name = i;
    else { snprintf(err, errn, "unknown %s=%s", k, v); return false; }
  }
  look = nl;
  return true;
}
void describe(char* out, int n) {
  snprintf(out, n, "set=%s icon=%s show=%s style=%s font=%s ink=%s name=%s", setName(look.set), sizeName(look.icon), showName(look.show),
           styleName(look.style), fontName(look.font), inkName(look.ink), sizeName(look.name));
}

float scale() { return BASE * SIZES[look.icon < SIZE_COUNT ? look.icon : SIZE_M]; }

static bool is_dot(uint8_t role) { return role == ROLE_COMPANION || role == ROLE_SENSOR || role == ROLE_UNKNOWN; }
int headLift(uint8_t role, float sc) { const SetDef& s = SETS[look.set]; return s.bottom && !is_dot(role) ? (int)lroundf(s.headFromTip * sc) : 0; }
int headRadius(uint8_t role, float sc) { const SetDef& s = SETS[look.set]; return (int)lroundf((is_dot(role) ? s.dotR : s.headR) * sc); }

uint32_t rgb(uint32_t c) {
  if (theme_id != MSTheme::AMBER) return c;
  int r = (c >> 16) & 0xFF, g = (c >> 8) & 0xFF, b = c & 0xFF;
  int y = (r * 54 + g * 183 + b * 19) >> 8;
  return ((uint32_t)y << 16) | ((uint32_t)((y * 141) >> 8) << 8);
}
uint32_t statusRgb(uint8_t st) { return rgb(ST_RGB[st < 4 ? st : 0]); }

// ---- primitives
static lv_opa_t g_opa = LV_OPA_COVER;
static lv_opa_t mul(lv_opa_t a) { return (lv_opa_t)((a * g_opa) / 255); }

static void disc(lv_layer_t* L, float cx, float cy, float r, uint32_t fill, lv_opa_t a = LV_OPA_COVER, int bw = 0, uint32_t border = 0) {
  if (r < 0.5f) return;
  lv_draw_rect_dsc_t d; lv_draw_rect_dsc_init(&d);
  d.radius = LV_RADIUS_CIRCLE; d.bg_color = C(rgb(fill)); d.bg_opa = mul(a);
  if (bw > 0) { d.border_width = bw; d.border_color = C(rgb(border)); d.border_opa = mul(LV_OPA_COVER); }
  lv_area_t ar = { (int32_t)lroundf(cx - r), (int32_t)lroundf(cy - r), (int32_t)lroundf(cx + r) - 1, (int32_t)lroundf(cy + r) - 1 };
  lv_draw_rect(L, &d, &ar);
}
static void ring(lv_layer_t* L, float cx, float cy, float r, uint32_t col, int bw, lv_opa_t a = LV_OPA_COVER) {
  lv_draw_rect_dsc_t d; lv_draw_rect_dsc_init(&d);
  d.radius = LV_RADIUS_CIRCLE; d.bg_opa = LV_OPA_TRANSP; d.border_width = bw; d.border_color = C(rgb(col)); d.border_opa = mul(a);
  lv_area_t ar = { (int32_t)lroundf(cx - r), (int32_t)lroundf(cy - r), (int32_t)lroundf(cx + r) - 1, (int32_t)lroundf(cy + r) - 1 };
  lv_draw_rect(L, &d, &ar);
}
static void square(lv_layer_t* L, float cx, float cy, float s, int rad, uint32_t fill, lv_opa_t fa, int bw, uint32_t border) {
  lv_draw_rect_dsc_t d; lv_draw_rect_dsc_init(&d);
  d.radius = rad; d.bg_color = C(rgb(fill)); d.bg_opa = mul(fa);
  if (bw > 0) { d.border_width = bw; d.border_color = C(rgb(border)); d.border_opa = mul(LV_OPA_COVER); }
  lv_area_t ar = { (int32_t)lroundf(cx - s / 2), (int32_t)lroundf(cy - s / 2), (int32_t)lroundf(cx + s / 2) - 1, (int32_t)lroundf(cy + s / 2) - 1 };
  lv_draw_rect(L, &d, &ar);
}
static void tri(lv_layer_t* L, float x1, float y1, float x2, float y2, float x3, float y3, uint32_t col, lv_opa_t a = LV_OPA_COVER) {
  lv_draw_triangle_dsc_t d; lv_draw_triangle_dsc_init(&d);
  d.bg_color = C(rgb(col)); d.bg_opa = mul(a);
  d.p[0].x = lroundf(x1); d.p[0].y = lroundf(y1); d.p[1].x = lroundf(x2); d.p[1].y = lroundf(y2); d.p[2].x = lroundf(x3); d.p[2].y = lroundf(y3);
  lv_draw_triangle(L, &d);
}
static void line(lv_layer_t* L, float x1, float y1, float x2, float y2, uint32_t col, int w, int dash = 0, int gap = 0) {
  lv_draw_line_dsc_t d; lv_draw_line_dsc_init(&d);
  d.color = C(rgb(col)); d.width = w < 1 ? 1 : w; d.opa = mul(LV_OPA_COVER); d.round_start = 1; d.round_end = 1;
  if (dash) { d.dash_width = dash; d.dash_gap = gap; d.round_start = 0; d.round_end = 0; }
  d.p1.x = lroundf(x1); d.p1.y = lroundf(y1); d.p2.x = lroundf(x2); d.p2.y = lroundf(y2);
  lv_draw_line(L, &d);
}
static void arc(lv_layer_t* L, float cx, float cy, float r, int a0, int a1, uint32_t col, int w) {
  lv_draw_arc_dsc_t d; lv_draw_arc_dsc_init(&d);
  d.color = C(rgb(col)); d.width = w < 1 ? 1 : w; d.opa = mul(LV_OPA_COVER); d.rounded = 1;
  d.center.x = lroundf(cx); d.center.y = lroundf(cy); d.radius = (uint16_t)lroundf(r);
  d.start_angle = (a0 + 360) % 360; d.end_angle = (a1 + 360) % 360;
  lv_draw_arc(L, &d);
}
// a dashed look on a circle outline: short gaps in [col] every 45 degrees
static void dash_circle(lv_layer_t* L, float cx, float cy, float r, uint32_t col, int w) {
  for (int i = 0; i < 8; i++) arc(L, cx, cy, r, i * 45, i * 45 + 14, col, w);
}

// the role glyphs (the site's 24 x 24 glyph paths), in a square of side g with its top left at (x, y)
static void glyph(lv_layer_t* L, uint8_t role, uint32_t col, float x, float y, float g, float sw) {
  float u = g / 24.0f; int w = (int)lroundf(sw * u); if (w < 1) w = 1;
  auto X = [&](float v) { return x + v * u; };
  auto Y = [&](float v) { return y + v * u; };
  if (role == ROLE_REPEATER) {
    line(L, X(9), Y(19), X(12), Y(10.6f), col, w); line(L, X(12), Y(10.6f), X(15), Y(19), col, w);
    line(L, X(10.1f), Y(16), X(13.9f), Y(16), col, w);
    disc(L, X(12), Y(8.3f), 1.6f * u + 0.3f, col);
    if (g >= 11) { arc(L, X(12), Y(8.3f), 3.6f * u, 140, 220, col, w); arc(L, X(12), Y(8.3f), 3.6f * u, 320, 40, col, w); }
    if (g >= 15) { arc(L, X(12), Y(8.3f), 6.4f * u, 145, 215, col, w); arc(L, X(12), Y(8.3f), 6.4f * u, 325, 35, col, w); }
  } else if (role == ROLE_ROOM) {
    lv_draw_rect_dsc_t d; lv_draw_rect_dsc_init(&d);
    d.bg_opa = LV_OPA_TRANSP; d.radius = (int)lroundf(1.2f * u) + 1; d.border_width = w; d.border_color = C(rgb(col)); d.border_opa = mul(LV_OPA_COVER);
    lv_area_t ar = { (int32_t)lroundf(X(6)), (int32_t)lroundf(Y(8.5f)), (int32_t)lroundf(X(18)), (int32_t)lroundf(Y(15)) };
    lv_draw_rect(L, &d, &ar);
    tri(L, X(8.6f), Y(14.4f), X(12.6f), Y(14.4f), X(8.2f), Y(18.4f), col);   // the speech-bubble tail, a touch larger than the site's so it shows at 12 px
  } else if (role == ROLE_OBSERVER) {
    disc(L, X(12), Y(16.5f), 1.9f * u + 0.3f, col);
    arc(L, X(12), Y(16.5f), 4.4f * u, 220, 320, col, w);
    if (g >= 13) arc(L, X(12), Y(16.5f), 7.6f * u, 220, 320, col, w);
  }
}

static void hexagon(float cx, float cy, float r, float* px, float* py) {
  for (int i = 0; i < 6; i++) { float a = (float)M_PI / 6 + i * (float)M_PI / 3; px[i] = cx + r * cosf(a); py[i] = cy + r * sinf(a); }
}

void drawSymbol(lv_layer_t* L, int x, int y, uint8_t role, uint8_t status, uint8_t rng, float sc, bool mine, lv_opa_t opa) {
  const SetDef& S = SETS[look.set < SET_COUNT ? look.set : BEACON];
  g_opa = rng == RING_NONE ? (lv_opa_t)((opa * 180) / 255) : opa;   // older than a week: faded, as on the site
  const bool obs = role == ROLE_OBSERVER;
  const uint32_t st = ST_RGB[status < 4 ? status : 0];
  int bw = (int)lroundf(2.4f * sc * 1.25f); if (bw < 2) bw = 2;   // outlines a touch heavier than the site: a small screen read at arm's length
  if (is_dot(role)) {
    float r = S.dotR * sc;
    uint32_t fill = status == ST_PLAIN ? INK : st;
    if (look.set == CHART) { disc(L, x, y, r, PAPER); disc(L, x, y, r * 0.66f, fill); }
    else disc(L, x, y, r, fill, LV_OPA_COVER, bw > 2 ? 2 : 1, PAPER);
    if (mine) ring(L, x, y, r + 3, INK, 2);
    g_opa = LV_OPA_COVER;
    return;
  }
  if (look.set == BEACON) {
    float r = S.headR * sc, cy = y - S.headFromTip * sc, tip = y - 1.0f;
    float ro = r + bw / 2.0f, ri = r - bw / 2.0f;
    const float ca = 0.7902f, sa = 0.6129f;   // cos / sin of 0.21 pi: where the pin's sides leave the head
    uint32_t outline = obs ? RIM : st, fill = obs ? ACCENT : PAPER;
    disc(L, x, cy, ro, outline);
    tri(L, x - ro * ca, cy + ro * sa, x + ro * ca, cy + ro * sa, x, tip, outline);
    tri(L, x - ri * ca, cy + ri * sa, x + ri * ca, cy + ri * sa, x, tip - bw * 1.7f, fill);
    disc(L, x, cy, ri, fill);
    if (rng == RING_DASHED && !obs) dash_circle(L, x, cy, r, PAPER, bw > 2 ? 2 : 1);
    float g = r * 1.36f;
    glyph(L, role, obs ? ON_ACCENT : (role == ROLE_REPEATER ? ACCENT : INK), x - g / 2, cy - g / 2 - 0.6f * sc, g, 2.4f);
    if (mine) ring(L, x, cy, ro + 3, INK, 2);
  } else if (look.set == CHART) {
    float r = S.headR * sc;
    if (obs || role == ROLE_ROOM) {
      float s = r * 1.5f;
      square(L, x, y, s + bw, role == ROLE_ROOM ? (int)lroundf(6 * sc) + 1 : (int)lroundf(3.2f * sc) + 1, PAPER, LV_OPA_90, bw, obs ? ACCENT : st);
      glyph(L, role, obs ? ACCENT : INK, x - s * 0.43f, y - s * 0.46f, s * 0.86f, 2.4f);
    } else {
      float hx[6], hy[6];
      hexagon(x, y, r, hx, hy);
      // the paper inside: the middle band and the two caps (a pointy-top hexagon)
      tri(L, hx[1], hy[1], hx[0], hy[0], hx[2], hy[2], PAPER, LV_OPA_90);
      tri(L, hx[4], hy[4], hx[3], hy[3], hx[5], hy[5], PAPER, LV_OPA_90);
      lv_draw_rect_dsc_t d; lv_draw_rect_dsc_init(&d); d.bg_color = C(rgb(PAPER)); d.bg_opa = mul(LV_OPA_90);
      lv_area_t ar = { (int32_t)lroundf(hx[2]), (int32_t)lroundf(hy[3]), (int32_t)lroundf(hx[0]) - 1, (int32_t)lroundf(hy[0]) - 1 };
      lv_draw_rect(L, &d, &ar);
      for (int i = 0; i < 6; i++) line(L, hx[i], hy[i], hx[(i + 1) % 6], hy[(i + 1) % 6], st, bw);
      if (rng == RING_SOLID) {
        for (int i = 0; i < 6; i++) {
          float a = (float)M_PI / 6 + i * (float)M_PI / 3;
          line(L, x + (r + 1.5f * sc + bw / 2) * cosf(a), y + (r + 1.5f * sc + bw / 2) * sinf(a), x + (r + 4.4f * sc + bw / 2) * cosf(a),
               y + (r + 4.4f * sc + bw / 2) * sinf(a), st, bw > 2 ? 2 : 1);
        }
      } else if (rng == RING_DASHED) {
        float ox[6], oy[6]; hexagon(x, y, r + 2.6f * sc + bw, ox, oy);
        for (int i = 0; i < 6; i++) line(L, ox[i], oy[i], ox[(i + 1) % 6], oy[(i + 1) % 6], st, 1, 3, 2);
      }
      disc(L, x, y, r * 0.24f + 0.5f, INK);
      ring(L, x, y, r * 0.52f, INK, 1);
    }
    if (mine) ring(L, x, y, r + bw + 4, INK, 2);
  } else {   // Pulse
    float r = S.headR * sc;
    uint32_t fill = obs ? ACCENT : st;
    if (rng == RING_SOLID) { disc(L, x, y, r + 6.2f * sc, fill, (lv_opa_t)56); disc(L, x, y, r + 3.2f * sc, fill, (lv_opa_t)46); }
    int rimw = (int)lroundf(2.2f * sc * 1.25f); if (rimw < 2) rimw = 2;
    if (role == ROLE_ROOM) square(L, x, y, r * 2, (int)lroundf(7 * sc), fill, LV_OPA_COVER, rimw, RIM);
    else disc(L, x, y, r, fill, LV_OPA_COVER, rimw, RIM);
    if (rng == RING_DASHED) dash_circle(L, x, y, r - rimw / 2.0f, fill, rimw);
    float g = r * 1.5f;
    glyph(L, role, obs ? ON_ACCENT : PAPER, x - g / 2, y - g / 2, g, 2.4f);
    if (mine) ring(L, x, y, r + 4, INK, 2);
  }
  g_opa = LV_OPA_COVER;
}

// ---- names
static const lv_font_t* name_font() {
  uint8_t s = look.name > SIZE_L ? SIZE_L : look.name;
#ifdef MS_NO_TOUCH
  if (s != SIZE_S) s = s == SIZE_L ? SIZE_M : SIZE_S;   // one step smaller, as the pins are
#endif
  switch (look.font) {
    case FONT_PLEX_MONO: return s == SIZE_S ? &ms_plex_mono_11 : s == SIZE_M ? &ms_plex_mono_13 : &ms_plex_mono_15;
    case FONT_STANDARD: return s == SIZE_S ? &ms_font_11 : s == SIZE_M ? &ms_font_13 : &ms_font_15b;
    default: return s == SIZE_S ? &ms_plex_sans_11 : s == SIZE_M ? &ms_plex_sans_13 : &ms_plex_sans_15;
  }
}
static const lv_font_t* hash_font() { return look.name >= SIZE_L ? &ms_plex_mono_13 : &ms_plex_mono_11; }
static int spacing() { return look.style == STYLE_CAPS ? 1 : 0; }
static bool pill() { return look.style == STYLE_PILL; }

static const int MAX_NAME_W = 120;
// cuts a name that is wider than MAX_NAME_W, with an ellipsis (U+2026 is in every name font)
static void fit(char* nm) {
  const lv_font_t* f = name_font();
  lv_point_t p; lv_text_get_size(&p, nm, f, spacing(), 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
  if (p.x <= MAX_NAME_W) return;
  int n = strlen(nm);
  while (n > 1) {
    n--;
    while (n > 0 && (nm[n] & 0xC0) == 0x80) n--;   // whole UTF-8 characters
    char t[64]; snprintf(t, sizeof(t), "%.*s\xE2\x80\xA6", n, nm);
    lv_text_get_size(&p, t, f, spacing(), 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    if (p.x <= MAX_NAME_W) { strcpy(nm, t); return; }
  }
}

void labelText(const uint8_t* key, const char* name, char* hash, int hn, char* nm, int nn) {
  hash[0] = 0; nm[0] = 0;
  if (look.show != SHOW_NAME && key) snprintf(hash, hn, "%02X", key[0]);
  if (look.show != SHOW_HASH || !key) {
    snprintf(nm, nn, "%s", name ? name : "");
    if (look.style == STYLE_CAPS) for (char* p = nm; *p; p++) if (*p >= 'a' && *p <= 'z') *p -= 32;
  }
  if (!nm[0] && !hash[0] && name) snprintf(nm, nn, "%s", name);
  fit(nm);
}

void labelSize(const char* hash, const char* name, int& w, int& h) {
  lv_point_t a = { 0, 0 }, b = { 0, 0 };
  const lv_font_t* f = name_font();
  if (name[0]) lv_text_get_size(&b, name, f, spacing(), 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
  if (hash[0]) lv_text_get_size(&a, hash, hash_font(), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
  int gap = hash[0] && name[0] ? 4 : 0;
  int bw = b.x > MAX_NAME_W ? MAX_NAME_W : b.x;
  int padx = pill() ? 5 : 2, pady = pill() ? 1 : 1;
  w = a.x + gap + bw + padx * 2;
  h = lv_font_get_line_height(f) + pady * 2;
}

static void text_at(lv_layer_t* L, const char* t, const lv_font_t* f, uint32_t col, int x, int y, int w, int sp, lv_opa_t a = LV_OPA_COVER) {
  lv_draw_label_dsc_t d; lv_draw_label_dsc_init(&d);
  d.text = t; d.font = f; d.color = C(rgb(col)); d.opa = a; d.letter_space = sp;
  d.flag = LV_TEXT_FLAG_NONE;
  lv_area_t ar = { x, y, x + w - 1, y + lv_font_get_line_height(f) - 1 };
  lv_draw_label(L, &d, &ar);
}

void drawLabel(lv_layer_t* L, int x, int y, const char* hash, const char* name, uint8_t status) {
  int w, h; labelSize(hash, name, w, h);
  const lv_font_t* f = name_font();
  const lv_font_t* hf = hash_font();
  int padx = pill() ? 5 : 2, pady = 1;
  if (pill()) {
    lv_draw_rect_dsc_t d; lv_draw_rect_dsc_init(&d);
    d.bg_color = C(rgb(HALO)); d.bg_opa = (lv_opa_t)224; d.radius = h / 2 > 7 ? 7 : h / 2;
    lv_area_t ar = { x, y, x + w - 1, y + h - 1 };
    lv_draw_rect(L, &d, &ar);
  }
  uint32_t ink = look.ink == INK_STATUS && status != ST_PLAIN ? ST_RGB[status] : INKS[look.ink < INK_COUNT ? look.ink : 0];
  int cx = x + padx, ty = y + pady;
  int lh = lv_font_get_line_height(f);
  if (hash[0]) {
    lv_point_t a; lv_text_get_size(&a, hash, hf, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    int hy = ty + (lh - lv_font_get_line_height(hf)) / 2 + (lh - lv_font_get_line_height(hf) > 1 ? 1 : 0);
    if (!pill()) for (int dx = -1; dx <= 1; dx++) for (int dy = -1; dy <= 1; dy++) if (dx || dy) text_at(L, hash, hf, HALO, cx + dx, hy + dy, a.x + 2, 0);
    text_at(L, hash, hf, HASH, cx, hy, a.x + 2, 0);
    cx += a.x + 4;
  }
  if (name[0]) {
    int nw = x + w - padx - cx;
    if (!pill()) for (int dx = -1; dx <= 1; dx++) for (int dy = -1; dy <= 1; dy++) if (dx || dy) text_at(L, name, f, HALO, cx + dx, ty + dy, nw, spacing());
    // one line, cut with an ellipsis past MAX_NAME_W
    lv_draw_label_dsc_t d; lv_draw_label_dsc_init(&d);
    d.text = name; d.font = f; d.color = C(rgb(ink)); d.letter_space = spacing(); d.flag = LV_TEXT_FLAG_NONE;
    lv_area_t ar = { cx, ty, cx + nw - 1, ty + lh - 1 };
    lv_draw_label(L, &d, &ar);
  }
}

}  // namespace MSMapLook
