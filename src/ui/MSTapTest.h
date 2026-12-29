// V4-R8 only, included by MSUI.cpp: the touch test (Settings > Advanced > Touch test, console "ttest"). 19 crosses to
// press one after the other, edges and corners too; then the screen shows where each press landed and how far off it was.
// The numbers go to USB as well, with the controller's own reports and the straight-line correction that fits them best.
// While a cross is held, the controller's 12 sensors are read (MSTouchSense.h). The last page is a square code with all of it and
// the controller's settings, so one photo is enough to work with: tools/touchcode.py reads it.
#pragma once

static const int TT_N = 19;
static lv_obj_t *tt_ov = nullptr, *tt_txt = nullptr;
static lv_obj_t *tt_h = nullptr, *tt_v = nullptr;
static int tt_i = 0, tt_at[TT_N][2];      // where the press landed, in the pixels of the turned screen
static MSTouch::Tap tt_raw[TT_N];
static float tt_fit[6]; static bool tt_fit_ok = false;
static MSTouchSense::Press tt_sense[TT_N];
static uint8_t tt_miss = 0;                // 1: this cross was missed once, 2: twice, so presses count as they are
static int16_t* tt_ram = nullptr;          // the controller's memory with no finger there, then at each press
static lv_timer_t* tt_timer = nullptr;
static bool tt_ready = false, tt_feel = false, tt_down = false, tt_took = false;   // settings asked; sensors can be read; finger on; this press is taken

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
static void tt_close() {
  if (tt_timer) { lv_timer_delete(tt_timer); tt_timer = nullptr; }
  TOUCH.senseAsk(0);
  if (tt_ram) { TOUCH.senseRoom(nullptr); heap_caps_free(tt_ram); tt_ram = nullptr; }
  if (tt_ov) { lv_obj_delete(tt_ov); tt_ov = nullptr; }
}
static void tt_next(bool again = false);
static void tt_result();
static void tt_codes();

static void tt_take() {   // this cross is done
  tt_raw[tt_i] = TOUCH.lastTap();
  int x, y; tt_target(tt_i, x, y);
  const MSTouch::Tap& r = tt_raw[tt_i];
  Serial.printf("TTEST %d target=%d,%d landed=%d,%d off=%+d,%+d raw first=%d,%d last=%d,%d range=%d-%d,%d-%d reports=%u\n", tt_i + 1, x, y,
                tt_at[tt_i][0], tt_at[tt_i][1], tt_at[tt_i][0] - x, tt_at[tt_i][1] - y, r.fx, r.fy, r.lx, r.ly, r.x0, r.x1, r.y0, r.y1, r.reports);
  if (tt_feel) {
    tt_sense[tt_i] = TOUCH.sense().last();
  }
  tt_took = true; tt_i++;
  if (tt_i < TT_N) { if (tt_feel) TOUCH.senseAsk(2, tt_i); tt_next(); }
  else if (tt_feel) tt_codes(); else tt_result();
}
static void tt_look() {   // has the controller answered?
  if (tt_i >= TT_N || !TOUCH.sense().got()) return;
  if (!tt_ready) { tt_ready = true; tt_feel = TOUCH.sense().ok(); if (tt_feel) TOUCH.senseAsk(2, tt_i); return; }
  if (!tt_feel) return;
  // Not ok: lifted too soon, the same cross once more. Missed again: this controller may lose the finger whenever its memory was read, so
  // from here on every press counts as it is (the code says which ones were not ok). Nobody gets stuck on a cross.
  if (TOUCH.sense().last().ok || tt_miss >= 1) { if (!TOUCH.sense().last().ok) tt_miss = 2; else if (tt_miss == 1) tt_miss = 0; tt_take(); }
  else { tt_miss = 1; TOUCH.senseAsk(2, tt_i); }
}
static void tt_press(lv_event_t*) {
  if (tt_i >= TT_N || !tt_ready) return;
  lv_point_t p; lv_indev_get_point(lv_indev_active(), &p);
  tt_at[tt_i][0] = p.x; tt_at[tt_i][1] = p.y; tt_down = true; tt_took = false;
}
static void tt_release(lv_event_t*) {
  if (tt_i >= TT_N || !tt_down) return;
  tt_look();
  if (tt_i < TT_N && !tt_took) { if (!tt_feel) tt_take(); else if (tt_miss < 2) tt_next(true); }
  tt_down = false;
}

static void tt_next(bool again) {
  int x, y; tt_target(tt_i, x, y);
  lv_obj_set_pos(tt_h, x - 9, y); lv_obj_set_pos(tt_v, x, y - 9);
  if (again) lv_label_set_text(tt_txt, "Hold it a little longer,\nuntil the next cross shows");
  else lv_label_set_text_fmt(tt_txt, "Press and hold the middle\nof the cross until\nthe next one shows\n%d of %d", tt_i + 1, TT_N);
  lv_obj_align(tt_txt, LV_ALIGN_CENTER, 0, -SH / 5);
}

static void tt_open(lv_event_t*) {
  tt_close();
  tt_i = 0; tt_fit_ok = false; tt_ready = tt_feel = tt_down = tt_took = false; tt_miss = 0;
  tt_ov = box(lv_layer_top(), DW, SH, C_BG);
  lv_obj_add_flag(tt_ov, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(tt_ov, tt_press, LV_EVENT_PRESSED, nullptr);
  lv_obj_add_event_cb(tt_ov, tt_release, LV_EVENT_RELEASED, nullptr);
  tt_txt = label(tt_ov, &ms_font_13, C_TEXT, "");
  lv_obj_set_style_text_align(tt_txt, LV_TEXT_ALIGN_CENTER, 0);
  tt_cross(0, 0, C_ACCENT, 9, &tt_h, &tt_v);
  Serial.printf("TTEST start %dx%d rotation %d correction %d\n", DW, SH, rot, TOUCH.fixOn());
  tt_next();
  if (!tt_ram) tt_ram = (int16_t*)heap_caps_calloc((TT_N + 1) * MSTouchSense::WORDS + 2 * MSTouchSense::WORK, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  TOUCH.senseRoom(tt_ram);
  TOUCH.senseAsk(1);
  tt_timer = lv_timer_create([](lv_timer_t*) { tt_look(); }, 20, nullptr);
}

// The last two pages: a photo of each holds the whole test. Two, because one code of 97 squares is too fine for a photo that is a little out of focus.
static MSTouchCode tt_mt;
static void tt_code(int page) {
  lv_obj_clean(tt_ov); tt_h = tt_v = tt_txt = nullptr;
  uint8_t part[MSTouchCode::PART]; const int n = tt_mt.part(page, part);
  const int QS = 207, QF = QS + 18;   // 69 squares of 3 pixels and a white edge of 3 squares
  lv_obj_t* f = box(tt_ov, QF, QF, NONE, 4);
  lv_obj_set_style_bg_color(f, lv_color_white(), 0); lv_obj_set_style_bg_opa(f, LV_OPA_COVER, 0);
  lv_obj_t* q = lv_qrcode_create(f);
  lv_qrcode_set_size(q, QS); lv_qrcode_set_dark_color(q, lv_color_black()); lv_qrcode_set_light_color(q, lv_color_white());
  const bool ok = lv_qrcode_update(q, part, n) == LV_RESULT_OK;
  lv_obj_center(q);
  Serial.printf("TTEST code %d of 2, %d bytes ok=%d\n", page + 1, n, ok);
  if (!ok) { lv_obj_clean(tt_ov); tt_result(); return; }
  const bool tall = SH > DW;
  lv_obj_set_pos(f, tall ? (DW - QF) / 2 : 4, tall ? 4 : (SH - QF) / 2);
  tt_txt = label(tt_ov, &ms_font_13, C_TEXT, "");
  lv_obj_set_style_text_align(tt_txt, LV_TEXT_ALIGN_CENTER, 0);
  lv_label_set_text_fmt(tt_txt, tall ? "Send us a photo of this page\n%d of 2" : "Send us a\nphoto of\nthis page\n\n%d of 2", page + 1);
  lv_obj_t* s1 = page ? button(tt_ov, 80, 34, C_SURF_HI, C_TEXT, "Presses", [](lv_event_t*) { lv_obj_clean(tt_ov); tt_h = tt_v = nullptr; tt_result(); }, nullptr)
                      : button(tt_ov, 80, 34, C_SURF_HI, C_TEXT, "Next", [](lv_event_t*) { tt_code(1); }, nullptr);
  lv_obj_t* s2 = button(tt_ov, 80, 34, C_SURF_HI, C_ACCENT, "Close", [](lv_event_t*) { tt_close(); }, nullptr);
  if (tall) {
    lv_obj_align(tt_txt, LV_ALIGN_TOP_MID, 0, QF + 10);
    lv_obj_align(s1, LV_ALIGN_BOTTOM_MID, -45, -8); lv_obj_align(s2, LV_ALIGN_BOTTOM_MID, 45, -8);
  } else {
    const int mid = 4 + QF + (DW - 4 - QF) / 2 - DW / 2;   // the free strip beside the code
    lv_obj_align(tt_txt, LV_ALIGN_TOP_MID, mid, 14);
    lv_obj_align(s1, LV_ALIGN_BOTTOM_MID, mid, -54); lv_obj_align(s2, LV_ALIGN_BOTTOM_MID, mid, -12);
  }
}

static void tt_codes() {
  int a = 0, b = 0, c = 0; sscanf(MS_FW_VERSION, "%d.%d.%d", &a, &b, &c);
  MSTouchSense::Found f;
  if (tt_ram) f = MSTouchSense::find(tt_ram, TT_N, tt_sense, (float*)(tt_ram + (TT_N + 1) * MSTouchSense::WORDS));
  auto seen = [&](int i) -> const int16_t* {   // the 12, and two numbers more on each side
    static int16_t v[MSTouchSense::SEEN];
    for (int j = 0; j < MSTouchSense::SEEN; j++) v[j] = tt_ram[i * MSTouchSense::WORDS + f.at + (j - 2) * f.apart];
    return v;
  };
  const uint16_t where = f.at < 0 ? 0 : (MSTouchSense::RAM + 2 * (f.at - 2 * f.apart)) & (f.apart == 1 ? 0xFFFF : 0x7FFF);
  tt_mt.start(a, b, c, rot, TT_N, TOUCH.sense().version(), TOUCH.sense().bytes(), where, f.at < 0 ? nullptr : seen(0));
  for (int i = 0; i < TT_N; i++) {
    const int16_t* v = f.at < 0 ? nullptr : seen(i + 1);
    tt_mt.press(tt_at[i][0], tt_at[i][1], tt_sense[i], v);
    if (v) { Serial.printf("TTEST %d sensors", i + 1); for (int j = 2; j < 2 + MSTouchSense::SENSORS; j++) Serial.printf(" %d", v[j]); Serial.printf(" at %d,%d\n", tt_sense[i].rx, tt_sense[i].ry); }
  }
  tt_mt.finish();
  Serial.printf("TTEST sensors at 0x%04X, %d apart, off %.1f chip=%u.%u version %u\n", f.at < 0 ? 0 : MSTouchSense::RAM + 2 * f.at, f.apart, f.at < 0 ? 0 : f.off, TOUCH.sense().bytes()[0], TOUCH.sense().bytes()[1], TOUCH.sense().bytes()[3] >> 2);
  tt_code(0);
}

static void tt_result() {
  if (tt_h) { lv_obj_delete(tt_h); lv_obj_delete(tt_v); tt_h = tt_v = nullptr; }
  else { tt_txt = label(tt_ov, &ms_font_13, C_TEXT, ""); lv_obj_set_style_text_align(tt_txt, LV_TEXT_ALIGN_CENTER, 0); }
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
  lv_label_set_text_fmt(tt_txt, "Off by %d pixels on average,\n%d at most\nPanel: first %d, held %d", (int)lroundf(sum / TT_N), worst,
                        (int)lroundf(sum1 / TT_N), (int)lroundf(sumh / TT_N));
  lv_obj_align(tt_txt, LV_ALIGN_CENTER, 0, -SH / 5);
  lv_obj_t* a = button(tt_ov, 74, 34, C_SURF_HI, C_TEXT, "Again", tt_open, nullptr);
  lv_obj_t* b = button(tt_ov, 74, 34, C_SURF_HI, C_ACCENT, "Close", [](lv_event_t*) { tt_close(); }, nullptr);
  lv_obj_align(a, LV_ALIGN_CENTER, -42, SH / 6); lv_obj_align(b, LV_ALIGN_CENTER, 42, SH / 6);
}

void taptest_open() { wake(); tt_open(nullptr); }
void taptest_ram() {   // console "tram" while the test's result is up: all it read, one line for 32 numbers (block 0 = no finger there)
  if (!tt_ram) { Serial.println("OK tram: run ttest first"); return; }
  for (int p = 0; p <= TT_N; p++) for (int i = 0; i < MSTouchSense::WORDS; i += 32) {
    Serial.printf("TRAM %d %04X", p, MSTouchSense::RAM + 2 * i); for (int j = 0; j < 32; j++) Serial.printf(" %04X", (uint16_t)tt_ram[p * MSTouchSense::WORDS + i + j]); Serial.println();
  }
  Serial.println("OK tram");
}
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
