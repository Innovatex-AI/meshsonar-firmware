// Native tests: every colour theme is readable (WCAG 2.x contrast) and Amber night has no blue (src/ui/MSThemePal.h).
#include <unity.h>
#include <stdio.h>
#include <initializer_list>
#include "MSThemePal.h"

using namespace MSTheme;
void setUp() {}
void tearDown() {}

static void need(const char* what, int t, uint32_t fg, uint32_t bg, double min) {
  double r = contrast(fg, bg);
  char m[96]; snprintf(m, sizeof(m), "%s: %s %06X on %06X = %.2f (min %.1f)", name(t), what, (unsigned)fg, (unsigned)bg, r, min);
  TEST_ASSERT_TRUE_MESSAGE(r >= min, m);
}

void test_formula_known_values() {
  TEST_ASSERT_TRUE(fabs((contrast(0xFFFFFF, 0x000000)) - (21.0)) <= 0.01);
  TEST_ASSERT_TRUE(fabs((contrast(0x777777, 0x777777)) - (1.0)) <= 0.01);
  TEST_ASSERT_TRUE(fabs((contrast(0x777777, 0xFFFFFF)) - (4.48)) <= 0.02);   // the classic "just fails 4.5" grey
  TEST_ASSERT_TRUE(fabs(contrast(0x112233, 0xAABBCC) - contrast(0xAABBCC, 0x112233)) <= 0.01);
}

// body text pairs >= 4.5:1 in every theme: text, muted text and the accent on every surface they are drawn on, the
// labels on filled buttons and chips, status colours on cards
void test_body_text_pairs() {
  for (int t = 0; t < COUNT; t++) {
    const Pal& p = PALS[t];
    const uint32_t surfaces[4] = { p.bg, p.surf, p.surf_hi, p.surf_hst };
    for (uint32_t s : surfaces) {
      need("text", t, p.text, s, 4.5);
      need("muted", t, p.muted, s, 4.5);
      need("accent", t, p.accent, s, 4.5);
    }
    need("on accent", t, p.on_accent, p.accent, 4.5);
    need("on accent container", t, p.on_accent_ct, p.accent_ct, 4.5);
    need("text on accent container", t, p.text, p.accent_ct, 4.5);
    for (uint32_t s : { p.bg, p.surf, p.surf_hi }) {
      need("danger", t, p.danger, s, 4.5);
      need("beacon", t, p.beacon, s, 4.5);
      need("good", t, p.good, s, 4.5);
      need("heard", t, p.heard, s, 4.5);
    }
  }
}

// the "old, heard > 3 days" colour is dim on purpose: it must still meet the 3:1 large-text / UI-part rule
void test_dim_still_visible() {
  for (int t = 0; t < COUNT; t++) { need("dim", t, PALS[t].dim, PALS[t].surf, 3.0); need("dim", t, PALS[t].dim, PALS[t].bg, 3.0); }
}

// card outlines are seen against the page: High contrast's must be strong
void test_outlines() {
  need("outline", CONTRAST, PALS[CONTRAST].outline, PALS[CONTRAST].bg, 7.0);
  TEST_ASSERT_TRUE(PALS[CONTRAST].border >= 2);
  for (int t = 0; t < COUNT; t++) TEST_ASSERT_TRUE(PALS[t].border >= 1);
}

// map markers drawn on the map background
void test_map_markers() {
  for (int t = 0; t < COUNT; t++) {
    const Pal& p = PALS[t];
    for (uint32_t c : { p.chat, p.room, p.sensor, p.ack, p.chan, p.accent, p.beacon, p.danger, p.heard }) need("map marker", t, c, map_bg(t), 4.5);
  }
}

// Amber night: no blue in any colour, and the offline map is recoloured with no blue either
void test_amber_has_no_blue() {
  const Pal& p = PALS[AMBER];
  const uint32_t all[] = { p.bg, p.surf, p.surf_hi, p.surf_hst, p.outline, p.text, p.muted, p.accent, p.on_accent, p.accent_ct,
                           p.on_accent_ct, p.danger, p.beacon, p.heard, p.good, p.dim, p.chat, p.room, p.sensor, p.ack, p.chan, p.chart_bar };
  for (uint32_t c : all) TEST_ASSERT_EQUAL_HEX32(0, c & 0xFF);
  TEST_ASSERT_EQUAL_HEX32(0, map_bg(AMBER) & 0xFF);
  for (uint32_t c = 0; c < 0x10000; c += 97) TEST_ASSERT_EQUAL_HEX16(0, map565(AMBER, (uint16_t)c) & 0x1F);
  // brightness order is kept: white stays the brightest, black stays black
  TEST_ASSERT_EQUAL_HEX16(0, map565(AMBER, 0x0000));
  TEST_ASSERT_TRUE((map565(AMBER, 0xFFFF) >> 11) == 31);
  // other themes leave the map alone
  TEST_ASSERT_EQUAL_HEX16(0x1234, map565(DARK, 0x1234));
  TEST_ASSERT_EQUAL_HEX16(0x1234, map565(CONTRAST, 0x1234));
}

// Dark: platform graphite tokens (2.1.0), accent still orange until the new one is chosen
void test_dark_is_the_app_palette() {
  const Pal& p = PALS[DARK];
  TEST_ASSERT_EQUAL_HEX32(0x0A0E13, p.bg); TEST_ASSERT_EQUAL_HEX32(0xE3E8EE, p.text); TEST_ASSERT_EQUAL_HEX32(0xFF8C42, p.accent);
  TEST_ASSERT_EQUAL_HEX32(0xF2545B, p.danger); TEST_ASSERT_EQUAL_HEX32(0x5E6B7A, p.dim); TEST_ASSERT_EQUAL(1, p.border);
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_formula_known_values);
  RUN_TEST(test_body_text_pairs);
  RUN_TEST(test_dim_still_visible);
  RUN_TEST(test_outlines);
  RUN_TEST(test_map_markers);
  RUN_TEST(test_amber_has_no_blue);
  RUN_TEST(test_dark_is_the_app_palette);
  return UNITY_END();
}
