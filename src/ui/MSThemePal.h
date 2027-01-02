// MeshSonar colour themes (Settings > Theme), pure data and maths (no LVGL, no Arduino), so the native unit tests can
// check every theme's contrast (test/test_theme). MSTheme.cpp copies the chosen palette into the MSUI colour variables.
//
//   Dark          the default. 2.1.0: graphite ground, panels, ink and status colours from the platform tokens
//                 (meshcore-insights docs/design/tokens.json). v2 (2026-12-06): deeper page colour and lighter cards with a visible outline, so the
//                 layers read apart (Andy: "monochrome looking, no definition between stuff"). Oranges, greens
//                 and blues only (Andy: "the teal and purple is ugly"): orange accent, blue chats and rooms, green
//                 map and good signal, amber repeaters
//   Amber night   amber and red on black with no blue at all, for night driving (keeps night vision, no glare)
//   High contrast white on black, bright orange accent, white 2 px outlines on cards and buttons (bright sun, weak eyes)
//
// Contrast rule (WCAG 2.x relative luminance): body text pairs >= 4.5:1, the deliberately dim "old" colour >= 3:1.
#pragma once
#include <stdint.h>
#include <math.h>

namespace MSTheme {

enum Id : uint8_t { DARK = 0, AMBER = 1, CONTRAST = 2, LIGHT = 3, RED = 4, COUNT = 5 };

struct Pal {
  const char* name;
  uint32_t bg, surf, surf_hi, surf_hst, outline, text, muted;
  uint32_t accent, on_accent, accent_ct, on_accent_ct;
  uint32_t danger, beacon, heard, good, dim;
  uint32_t chat, room, sensor, ack, chan;   // map marker and pulse kinds (MSUIMap)
  uint32_t chart_bar;                       // sonar chart bars that are not the current hour
  uint8_t border;                           // card / button outline width in px
};

static const Pal PALS[COUNT] = {
  { "Dark",
    0x0A0E13, 0x11161D, 0x18202A, 0x222B36, 0x222A35, 0xE3E8EE, 0x8D98A6,   // platform tokens v2: paper, surface, hairline, ink, slate
    0xFF7A00, 0x1A0B00, 0x4A2400, 0xFFD0A8,   // signal orange and its text (tokens v2)
    0xF2545B, 0xE8B10C, 0x2FC27D, 0x2FC27D, 0x5E6B7A,   // bad, warn, ok, ok, dim (status tokens v2)
    0x6AAEE0, 0x8EC5FF, 0xC9D84A, 0x8FC35A, 0x5EA67A,   // info blue and the continuous ramp
    0x2F5C9E, 1 },
  { "Amber night",
    0x000000, 0x140A00, 0x1F1000, 0x2E1800, 0x5A3000, 0xFFB000, 0xD08800,
    0xFF8000, 0x000000, 0x4A2200, 0xFFC800,
    0xFF3000, 0xFFD000, 0xE6C200, 0xF0D000, 0xA06A00,
    0xFFC000, 0xFF7000, 0xE0E000, 0xE0E000, 0xFF9800,
    0x5A3000, 1 },
  { "High contrast",
    0x000000, 0x000000, 0x141414, 0x2A2A2A, 0xFFFFFF, 0xFFFFFF, 0xE0E0E0,
    0xFF9A1F, 0x000000, 0x5A2E00, 0xFFFFFF,
    0xFF6060, 0xFFD000, 0x50FF70, 0x50FF70, 0xB8B8B8,
    0x60B8FF, 0xA8D8FF, 0xD8F060, 0x90FF80, 0xFFE9A0,
    0x707070, 2 },
  { "Light",                                  // for daylight: paper and dark ink, a deeper orange so text on it reads
    0xF2F4F7, 0xFFFFFF, 0xE6EAEF, 0xD5DBE3, 0xB9C2CD, 0x141A21, 0x505C69,
    0xA04300, 0xFFFFFF, 0xFFDDBF, 0x5A2600,
    0xC2222A, 0x825F00, 0x117342, 0x117342, 0x6F7A86,
    0x1D68A5, 0x2C689D, 0x5E6B00, 0x3A711A, 0x2A714A,
    0x8FA9C9, 1 },
  { "Red night",                              // red only: keeps night vision
    0x000000, 0x120000, 0x200202, 0x320404, 0x641010, 0xFF5A4A, 0xE85244,
    0xFF3B2A, 0x000000, 0x4A0A06, 0xFF9488,
    0xFF7A6A, 0xFF6A50, 0xFF6A50, 0xFF6A50, 0xA83A30,
    0xFF6050, 0xFF7868, 0xFF7868, 0xFF6050, 0xE85040,
    0x6A1810, 1 },
};

inline const char* name(int t) { return (t >= 0 && t < COUNT) ? PALS[t].name : "?"; }

// WCAG 2.x relative luminance of 0xRRGGBB, 0..1
inline double channel_lin(uint32_t c8) {
  double c = c8 / 255.0;
  return c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4);
}
inline double luminance(uint32_t rgb) {
  return 0.2126 * channel_lin((rgb >> 16) & 0xFF) + 0.7152 * channel_lin((rgb >> 8) & 0xFF) + 0.0722 * channel_lin(rgb & 0xFF);
}
// contrast ratio 1..21 (order does not matter)
inline double contrast(uint32_t a, uint32_t b) {
  double la = luminance(a), lb = luminance(b);
  if (la < lb) { double t = la; la = lb; lb = t; }
  return (la + 0.05) / (lb + 0.05);
}

// The offline map is 4-bit tiles with a 16-colour RGB565 palette (MSMapPack). Amber night recolours that palette:
// each colour's brightness becomes an amber of the same brightness (red = Y, green = 0.55 Y, no blue). Light turns it into paper.
// Other themes keep the map's own colours.
inline uint16_t map565(int theme, uint16_t c) {
  if (theme == RED) { int r = (c >> 11) * 8, g = (c >> 5 & 63) * 4, b = (c & 31) * 8, y = (r * 77 + g * 150 + b * 29) >> 8; return (uint16_t)((y >> 3) << 11 | (y / 6 >> 2) << 5 | (y / 8 >> 3)); }
  if (theme == LIGHT) {   // paper: dark land becomes light, roads and names dark, half of the colour stays
    int r = (c >> 11) * 255 / 31, g = (c >> 5 & 63) * 255 / 63, b = (c & 31) * 255 / 31, y = (r * 54 + g * 183 + b * 19) >> 8, n = 244 - y * 3 / 4;
    auto k = [&](int v) { v = n + (v - y) / 2; return v < 0 ? 0 : v > 255 ? 255 : v; };
    return (uint16_t)((k(r) >> 3) << 11 | (k(g) >> 2) << 5 | k(b) >> 3);
  }
  if (theme != AMBER) return c;
  int r = ((c >> 11) & 0x1F) * 255 / 31, g = ((c >> 5) & 0x3F) * 255 / 63, b = (c & 0x1F) * 255 / 31;
  int y = (r * 54 + g * 183 + b * 19) >> 8;            // Rec. 709 weights, 0..255
  int ar = y, ag = (y * 141) >> 8;                       // 0.55
  return (uint16_t)(((ar >> 3) << 11) | ((ag >> 2) << 5));
}
// Coverage squares: the site's and the apps' signal bands (map definition, Standard palette, dark), 0 = No reply,
// 1-5 = Edge, Weak, Fair, Good, Excellent, 6 = heard but no direct signal. Amber night has no blue and no green light,
// so there the same bands run from dark red to bright amber.
static const int COV_BANDS = 7;
inline uint32_t cov_color(int theme, int band) {
  static const uint32_t STD[COV_BANDS] = { 0xA6302F, 0xF63647, 0xFB8F41, 0xFCE738, 0x8DCE3C, 0x0AA349, 0x6E6E6E };
  static const uint32_t AMB[COV_BANDS] = { 0x601000, 0xA02800, 0xB85000, 0xD07800, 0xE8A000, 0xFFD000, 0x584000 };
  if (band < 0 || band >= COV_BANDS) band = COV_BANDS - 1;
  return theme == AMBER ? AMB[band] : STD[band];
}
inline const char* cov_name(int band) {
  static const char* const N[COV_BANDS] = { "No reply", "Edge", "Weak", "Fair", "Good", "Excellent", "Heard, no direct signal" };
  return band >= 0 && band < COV_BANDS ? N[band] : "?";
}
// the map view's background (no tile) as 0xRRGGBB
inline uint32_t map_bg(int theme) {
  if (theme == RED) return 0x0A0000;
  if (theme == LIGHT) return 0xDDE4EA;
  return theme == AMBER ? 0x0C0600 : (theme == CONTRAST ? 0x000000 : 0x0D1B26); }

}  // namespace MSTheme
