// V4-R8 only, included by MSUI.cpp: the touch test (Settings > Advanced > Touch test, console "ttest"). 15 crosses to
// press one after the other, edges and corners too, in two rounds: with the touch controller as it starts, and with the
// setup write other drivers send it (MSTouch::SETUP). Each round is judged with and without the built-in correction
// (MSTouchEdge.h). The best of the four is used from then on, and the screen shows all of it for one photo.
// The numbers go to USB as well, with the controller's own reports and the straight-line correction that fits them best.
#pragma once
#include "../board/MSTouchEdge.h"

static const int TT_N = 15;
static lv_obj_t *tt_ov = nullptr, *tt_txt = nullptr;
static lv_obj_t *tt_h = nullptr, *tt_v = nullptr;
static int tt_i = 0, tt_round = 0;
static MSTouch::Tap tt_raw[2][TT_N];
static MSTouch::Chip tt_chip;
static float tt_fit[6]; static bool tt_fit_ok = false;

bool taptest_on() { return tt_ov != nullptr; }
static void tt_target(int i, int& x, int& y) {   // first the middle, then row by row
  static const uint8_t ORDER[TT_N] = { 7, 0, 1, 2, 3, 4, 5, 6, 8, 9, 10, 11, 12, 13, 14 };
  int k = ORDER[i], c = k % 3, r = k / 3;
  x = c == 0 ? 12 : c == 1 ? DW / 2 : DW - 13;
  y = r == 0 ? 9 : r == 1 ? 42 : r == 2 ? SH / 2 : r == 3 ? SH - 43 : SH - 10;
}
static void tt_cross(int x, int y, uint32_t col, int len, lv_obj_t** h, lv_obj_t** v) {
  lv_obj_t* a = box(tt_ov, len * 2 + 1, 1, col); lv_obj_t* b = box(tt_ov, 1, len * 2 + 1, col);
  lv_obj_set_pos(a, x - len, y); lv_obj_set_pos(b, x, y - len);
  lv_obj_remove_flag(a, LV_OBJ_FLAG_CLICKABLE); lv_obj_remove_flag(b, LV_OBJ_FLAG_CLICKABLE);
  if (h) *h = a; if (v) *v = b;
}
static void tt_close() { if (tt_ov) { lv_obj_delete(tt_ov); tt_ov = nullptr; } }
static void tt_next();
static void tt_result();

// Where a press counts, in the pixels of the turned screen: the first report, with or without the correction
static void tt_place(const MSTouch::Tap& t, bool plain, int& x, int& y) {
  float ex = t.fx, ey = t.fy;
  if (!plain) MSTouchEdge::fix(t.fx, t.fy, ex, ey);
  base_to_ui(constrain((int)lroundf(319 - ey), 0, 319), constrain((int)lroundf(ex), 0, 239), x, y);
}
static float tt_judge(int round, bool plain, int& worst) {   // average distance from the crosses
  float sum = 0; worst = 0;
  for (int i = 0; i < TT_N; i++) {
    int x, y, px, py; tt_target(i, x, y); tt_place(tt_raw[round][i], plain, px, py);
    float d = hypotf(px - x, py - y);
    sum += d; if ((int)lroundf(d) > worst) worst = lroundf(d);
  }
  return sum / TT_N;
}
// The best of the four ways; another than the usual one (0) has to be clearly better, 15 presses are not exact
static uint8_t tt_choose(const float avg[4]) {
  uint8_t b = 0;
  for (uint8_t m = 1; m < 4; m++) if (avg[m] < avg[b] && avg[m] < avg[0] - 2) b = m;
  return b;
}
static void tt_chip_start(uint8_t mode) {   // the controller forgets the setup write only with a reset
  TOUCH.setMode(mode, false);
  D->waitIdle();
  D->reinit();
  TOUCH.reset(false);
  lv_obj_invalidate(lv_screen_active());
  lv_obj_invalidate(lv_layer_top());
}

static void tt_release(lv_event_t*) {
  if (tt_i >= TT_N) return;
  const MSTouch::Tap r = tt_raw[tt_round][tt_i] = TOUCH.lastTap();
  int x, y, px, py; tt_target(tt_i, x, y); tt_place(r, false, px, py);
  Serial.printf("TTEST %d.%d target=%d,%d corrected=%d,%d off=%+d,%+d raw first=%d,%d last=%d,%d range=%d-%d,%d-%d reports=%u\n", tt_round + 1, tt_i + 1, x, y,
                px, py, px - x, py - y, r.fx, r.fy, r.lx, r.ly, r.x0, r.x1, r.y0, r.y1, r.reports);
  if (++tt_i < TT_N) { tt_next(); return; }
  lv_async_call([](void*) {   // not from inside the press: both start the display and the controller anew
    if (!tt_ov) return;
    if (tt_round == 0) { tt_round = 1; tt_chip_start(MSTouch::SETUP); tt_i = 0; tt_next(); }
    else tt_result();
  }, nullptr);
}

static void tt_next() {
  int x, y; tt_target(tt_i, x, y);
  lv_obj_set_pos(tt_h, x - 9, y); lv_obj_set_pos(tt_v, x, y - 9);
  lv_label_set_text_fmt(tt_txt, "Press the middle of the cross\nRound %d of 2, %d of %d", tt_round + 1, tt_i + 1, TT_N);
  lv_obj_align(tt_txt, LV_ALIGN_CENTER, 0, -SH / 5);
}

static void tt_open(lv_event_t*) {
  tt_close();
  tt_i = tt_round = 0; tt_fit_ok = false;
  tt_ov = box(lv_layer_top(), DW, SH, C_BG);
  lv_obj_add_flag(tt_ov, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(tt_ov, tt_release, LV_EVENT_RELEASED, nullptr);
  tt_txt = label(tt_ov, &ms_font_13, C_TEXT, "Starting");
  lv_obj_set_style_text_align(tt_txt, LV_TEXT_ALIGN_CENTER, 0);
  tt_cross(0, 0, C_ACCENT, 9, &tt_h, &tt_v);
  tt_chip = TOUCH.readChip();
  tt_chip_start(0);
  Serial.printf("TTEST start %dx%d rotation %d chip ok=%d boot=%04X settings=%u panel=%02X_%02X\n", DW, SH, rot, tt_chip.ok, tt_chip.boot, tt_chip.cfg, tt_chip.vendor, tt_chip.project);
  tt_next();
}

static void tt_result() {
  lv_obj_delete(tt_h); lv_obj_delete(tt_v);
  float avg[4]; int worst[4];
  bool set = TOUCH.setupOk();   // did the controller take the setup write?
  for (int m = 0; m < 4; m++) avg[m] = tt_judge(m & MSTouch::SETUP ? 1 : 0, m & MSTouch::PLAIN, worst[m]);
  if (!set) avg[1] = avg[3] = 1000;
  uint8_t best = tt_choose(avg);
  int k = best & MSTouch::SETUP ? 1 : 0;
  static int t[TT_N][2]; static float r[TT_N][2];
  for (int i = 0; i < TT_N; i++) {
    int x, y, px, py; tt_target(i, x, y); tt_place(tt_raw[k][i], best & MSTouch::PLAIN, px, py);
    tt_cross(x, y, C_MUTED, 6, nullptr, nullptr);
    lv_obj_t* dot = box(tt_ov, 7, 7, C_ACCENT, 4);
    lv_obj_set_pos(dot, px - 3, py - 3);
    lv_obj_remove_flag(dot, LV_OBJ_FLAG_CLICKABLE);
    ui_to_base(x, y, t[i][0], t[i][1]);
    r[i][0] = tt_raw[k][i].fx; r[i][1] = tt_raw[k][i].fy;
  }
  tt_fit_ok = TOUCH.solveCal(t, r, TT_N);
  const MSTouchCal& c = TOUCH.cal();
  if (tt_fit_ok) { const float m[6] = { c.a, c.b, c.c, c.d, c.e, c.f }; memcpy(tt_fit, m, sizeof(m)); }
  Serial.printf("TTEST fit ok=%d %.4f %.4f %.1f %.4f %.4f %.1f\n", tt_fit_ok, c.a, c.b, c.c, c.d, c.e, c.f);
  Serial.printf("TTEST end round1 plain=%.1f/%d corrected=%.1f/%d round2 taken=%d plain=%.1f/%d corrected=%.1f/%d use=%u\n",
                avg[2], worst[2], avg[0], worst[0], set, avg[3], worst[3], avg[1], worst[1], best);
  // For the photo a tester sends. "off 18, corrected 9 (26)": average distance in pixels as the panel says it, then corrected, then the worst corrected
  char s2[40], s4[40];
  if (set) snprintf(s2, sizeof(s2), "off %d, corrected %d (%d)", (int)lroundf(avg[3]), (int)lroundf(avg[1]), worst[1]);
  else snprintf(s2, sizeof(s2), "refused by the chip");
  if (tt_chip.ok) snprintf(s4, sizeof(s4), "Chip %04X.%u, panel %02X_%02X", tt_chip.boot, tt_chip.cfg, tt_chip.vendor, tt_chip.project);
  else snprintf(s4, sizeof(s4), "Chip %04X, not read", tt_chip.boot);
  lv_label_set_text_fmt(tt_txt, "Round 1: off %d, corrected %d (%d)\nRound 2: %s\nIn use: round %d, %s\n%s", (int)lroundf(avg[2]), (int)lroundf(avg[0]), worst[0], s2,
                        k + 1, best & MSTouch::PLAIN ? "plain" : "corrected", s4);
  lv_obj_align(tt_txt, LV_ALIGN_CENTER, 0, -SH / 5);
  TOUCH.setMode(best, true);
  tt_chip_start(best);
  lv_obj_t* a = button(tt_ov, 74, 34, C_SURF_HI, C_TEXT, "Again", tt_open, nullptr);
  lv_obj_t* b = button(tt_ov, 74, 34, C_SURF_HI, C_ACCENT, "Close", [](lv_event_t*) { tt_close(); }, nullptr);
  lv_obj_align(a, LV_ALIGN_CENTER, -42, SH / 6); lv_obj_align(b, LV_ALIGN_CENTER, 42, SH / 6);
}

void taptest_open() { wake(); tt_open(nullptr); }
// console: tfix 0 = the built-in edge correction (MSTouchEdge.h), 1 = the last test's fit, or six numbers
// (0 -1 319 1 0 0 = exactly as the controller reports)
void taptest_fix(const char* arg) {
  float m[6];
  if (arg && sscanf(arg, "%f %f %f %f %f %f", m, m + 1, m + 2, m + 3, m + 4, m + 5) == 6) TOUCH.setFix(m);
  else if (arg && *arg == '1' && tt_fit_ok) TOUCH.setFix(tt_fit);
  else if (arg && *arg == '0') TOUCH.setFix(nullptr);
  else { Serial.println("ERR tfix 0 | 1 (after a full ttest) | six numbers"); return; }
  Serial.printf("OK tfix %d\n", TOUCH.fixOn());
}
