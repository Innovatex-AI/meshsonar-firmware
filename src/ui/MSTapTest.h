// V4-R8 only, included by MSUI.cpp: the touch test (Settings > Advanced > Touch test, console "ttest"). 19 crosses to
// press one after the other, edges and corners too; then the screen shows where each press landed and how far off it was.
// The numbers go to USB as well, with the controller's own reports and the straight-line correction that fits them best.
#pragma once

static const int TT_N = 19;
static lv_obj_t *tt_ov = nullptr, *tt_txt = nullptr;
static lv_obj_t *tt_h = nullptr, *tt_v = nullptr;
static int tt_i = 0, tt_at[TT_N][2];      // where the press landed, in the pixels of the turned screen
static MSTouch::Tap tt_raw[TT_N];
static float tt_fit[6]; static bool tt_fit_ok = false;

bool taptest_on() { return tt_ov != nullptr; }
static void tt_target(int i, int& x, int& y) {   // first the middle, then row by row
  if (i >= 15) {   // the strips between the columns, where the 2.4.24 correction was off (MSTouchEdge.h)
    x = i == 18 ? DW / 4 : DW * 3 / 4; y = i == 15 ? 9 : i == 16 ? 42 : SH - 10;
    return;
  }
  static const uint8_t ORDER[15] = { 7, 0, 1, 2, 3, 4, 5, 6, 8, 9, 10, 11, 12, 13, 14 };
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

static void tt_press(lv_event_t*) {
  if (tt_i >= TT_N) return;
  lv_point_t p; lv_indev_get_point(lv_indev_active(), &p);
  tt_at[tt_i][0] = p.x; tt_at[tt_i][1] = p.y;
}
static void tt_release(lv_event_t*) {
  if (tt_i >= TT_N) return;
  tt_raw[tt_i] = TOUCH.lastTap();
  int x, y; tt_target(tt_i, x, y);
  const MSTouch::Tap& r = tt_raw[tt_i];
  Serial.printf("TTEST %d target=%d,%d landed=%d,%d off=%+d,%+d raw first=%d,%d last=%d,%d range=%d-%d,%d-%d reports=%u\n", tt_i + 1, x, y,
                tt_at[tt_i][0], tt_at[tt_i][1], tt_at[tt_i][0] - x, tt_at[tt_i][1] - y, r.fx, r.fy, r.lx, r.ly, r.x0, r.x1, r.y0, r.y1, r.reports);
  tt_i++;
  if (tt_i < TT_N) tt_next(); else tt_result();
}

static void tt_next() {
  int x, y; tt_target(tt_i, x, y);
  lv_obj_set_pos(tt_h, x - 9, y); lv_obj_set_pos(tt_v, x, y - 9);
  lv_label_set_text_fmt(tt_txt, "Press the middle of the cross\n%d of %d", tt_i + 1, TT_N);
  lv_obj_align(tt_txt, LV_ALIGN_CENTER, 0, -SH / 5);
}

static void tt_open(lv_event_t*) {
  tt_close();
  tt_i = 0; tt_fit_ok = false;
  tt_ov = box(lv_layer_top(), DW, SH, C_BG);
  lv_obj_add_flag(tt_ov, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(tt_ov, tt_press, LV_EVENT_PRESSED, nullptr);
  lv_obj_add_event_cb(tt_ov, tt_release, LV_EVENT_RELEASED, nullptr);
  tt_txt = label(tt_ov, &ms_font_13, C_TEXT, "");
  lv_obj_set_style_text_align(tt_txt, LV_TEXT_ALIGN_CENTER, 0);
  tt_cross(0, 0, C_ACCENT, 9, &tt_h, &tt_v);
  Serial.printf("TTEST start %dx%d rotation %d correction %d\n", DW, SH, rot, TOUCH.fixOn());
  tt_next();
}

static void tt_result() {
  lv_obj_delete(tt_h); lv_obj_delete(tt_v);
  float sum = 0, sum1 = 0, sumh = 0; int worst = 0;   // sum1, sumh: the controller's own place, first report and finger held
  static int t[TT_N][2]; static float r[TT_N][2];
  for (int i = 0; i < TT_N; i++) {
    int x, y; tt_target(i, x, y);
    int dx = tt_at[i][0] - x, dy = tt_at[i][1] - y;
    float d = sqrtf((float)(dx * dx + dy * dy));
    sum += d; if ((int)lroundf(d) > worst) worst = lroundf(d);
    tt_cross(x, y, C_MUTED, 6, nullptr, nullptr);
    lv_obj_t* dot = box(tt_ov, 7, 7, C_ACCENT, 4);
    lv_obj_set_pos(dot, tt_at[i][0] - 3, tt_at[i][1] - 3);
    lv_obj_remove_flag(dot, LV_OBJ_FLAG_CLICKABLE);
    ui_to_base(x, y, t[i][0], t[i][1]);
    r[i][0] = tt_raw[i].fx; r[i][1] = tt_raw[i].fy;
    const MSTouch::Tap& w = tt_raw[i];                    // base frame: x = 319 - raw y, y = raw x
    float hx = w.held ? (float)w.sx / w.held : w.fx, hy = w.held ? (float)w.sy / w.held : w.fy;
    sum1 += hypotf(319 - w.fy - t[i][0], w.fx - t[i][1]);
    sumh += hypotf(319 - hy - t[i][0], hx - t[i][1]);
  }
  tt_fit_ok = TOUCH.solveCal(t, r, TT_N);
  const MSTouchCal& c = TOUCH.cal();
  if (tt_fit_ok) { const float m[6] = { c.a, c.b, c.c, c.d, c.e, c.f }; memcpy(tt_fit, m, sizeof(m)); }
  Serial.printf("TTEST end average=%.1f worst=%d fit ok=%d %.4f %.4f %.1f %.4f %.4f %.1f\n", sum / TT_N, worst, tt_fit_ok, c.a, c.b, c.c, c.d, c.e, c.f);
  Serial.printf("TTEST panel first=%.1f held=%.1f\n", sum1 / TT_N, sumh / TT_N);
  // the lines below are for the photo a tester sends: what the panel itself said, at the first report and with the finger held
  // third line: how far the controller's zero point was off before it was taken again (-1 = not read), and which settings it has
  const MSTouchZero::Seen& z = TOUCH.zero().seen();
  Serial.printf("TTEST zero asked=%d before=%d shifted=%d chip=%u.%u %u.%u\n", z.asked, z.before, z.shifted, z.id[0], z.id[1], z.id[2], z.id[3]);
  lv_label_set_text_fmt(tt_txt, "Off by %d pixels on average,\n%d at most\nPanel: first %d, held %d\nZero %d%s, chip %u.%u.%u", (int)lroundf(sum / TT_N), worst,
                        (int)lroundf(sum1 / TT_N), (int)lroundf(sumh / TT_N), z.before, z.asked ? " new" : "", z.id[0], z.id[2], z.id[3]);
  lv_obj_align(tt_txt, LV_ALIGN_CENTER, 0, -SH / 5);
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
