// Hardware check (MS_HW_CHECK): one screen that shows whether every part of the radio answers, to be
// photographed, and the same as console text ("hwcheck"). No position, key or name is on it.
// Settings > Device > Hardware check. A board adds its own lines with msHwRows (MSUIHwCheck.h).
#ifdef MS_HW_CHECK
#include "MSUIPriv.h"
#include "MSUIHwCheck.h"
#include "MSBoard.h"
#include "MSBuzzer.h"
#include "MSGuard.h"
#include "MSKeyboard.h"
#include "MSRfTools.h"
#include "MSSd.h"
#include "MSTouch.h"
#include <esp_heap_caps.h>
#include <esp_ota_ops.h>

#ifndef MS_RADIO_CHIP
#define MS_RADIO_CHIP "SX1262"
#endif

namespace MSUI {

static const int MAX_ROWS = 24;
static MSHwRow add_cb = nullptr;
static void addf(const char* k, const char* fmt, ...) {
  char b[420]; va_list a; va_start(a, fmt); vsnprintf(b, sizeof(b), fmt, a); va_end(a);
  add_cb(k, b);
}

#if !defined(MS_BOARD_TDECK) && !defined(MS_BOARD_M9)
#define MS_NO_BOARD_ROWS
#endif
static void rows(MSHwRow add) {
  add_cb = add;
  add("Firmware", MS_MODEL_NAME " " MS_FW_VERSION);
  addf("Radio", MS_RADIO_CHIP ", %u packets heard, noise floor %d", (unsigned)radio_driver.getPacketsRecv(), (int)radio_driver.getNoiseFloor());
  MSTouch* t = touch();
#ifdef MS_NO_BOARD_ROWS
  if (t->isOk()) add("Touch", "found");
#else
  if (t->isOk()) addf("Touch", "found at 0x%02X, last at %d, %d", t->address(), t->lastRawX(), t->lastRawY());
#endif
#ifndef MS_NO_TOUCH
  else add("Touch", "not found");
#endif
  if (MSKbd::present()) {
    uint8_t c = MSKbd::lastKey();
    if (!c) add("Keyboard", "found, press a key");
    else if (c > 0x20 && c < 0x7F) addf("Keyboard", "found, last key %c (0x%02X), %u keys", c, c, (unsigned)MSKbd::keyCount());
    else addf("Keyboard", "found, last key 0x%02X, %u keys", c, (unsigned)MSKbd::keyCount());
  } else add("Keyboard", "not found");
#ifndef MS_NO_BOARD_ROWS
  msHwRows(add);
#endif
  add("Memory card", MSSd::stateText());
  LocationProvider* lp = T->sensors() ? T->sensors()->getLocationProvider() : nullptr;
  if (!lp) add("GPS", "not found");
  else if (!T->prefs()->gps_enabled) add("GPS", "found, off");
  else {
    char d[128] = ""; lp->formatDiagnostics(d, sizeof(d));
    const char* u = strstr(d, "ub:");
    addf("GPS", "found, %lu bytes read, %ld satellites%s", u ? strtoul(u + 3, nullptr, 10) : 0UL, lp->satellitesCount(), lp->isValid() ? ", fix" : "");
  }
  addf("Battery", "%.2f V", T->battMv() / 1000.0f);
  addf("Memory", "%u KB of %u KB free, %u KB of %u KB free", (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024), (unsigned)(heap_caps_get_total_size(MALLOC_CAP_INTERNAL) / 1024),
       (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024), (unsigned)(heap_caps_get_total_size(MALLOC_CAP_SPIRAM) / 1024));
  const esp_partition_t* run = esp_ota_get_running_partition();
  addf("Flash", "%u MB, running from %s", (unsigned)(ESP.getFlashChipSize() >> 20), run ? run->label : "?");
  addf("Last start", "%s%s%s", MSBoard::resetReason(), MSBoard::lastCrashNote()[0] ? ", " : "", MSBoard::lastCrashNote());
  addf("Slowest step", "%u ms, %u over 100 ms", (unsigned)MSBoard::loopMaxMs(), (unsigned)MSBoard::loopSlowCount());
#ifdef MS_DATA_GUARD
  add("Your data", MSGuard::report());
#endif
}

void hwcheck_print() {
  rows([](const char* k, const char* v) { Serial.printf("HW %s: ", k); for (; *v; v++) Serial.print(*v == '\n' ? '|' : *v); Serial.println(); });
  Serial.println("OK hwcheck");
}

static lv_obj_t *hw_ov = nullptr, *hw_body, *hw_val[MAX_ROWS];
static lv_timer_t* hw_tmr = nullptr;
static int hw_n;
static void hw_close() {
  if (hw_tmr) { lv_timer_delete(hw_tmr); hw_tmr = nullptr; }
  if (hw_ov) { lv_obj_delete(hw_ov); hw_ov = nullptr; }
}
bool hwcheck_back() { if (!hw_ov) return false; hw_close(); return true; }
static void hw_row(const char* k, const char* v) {
  if (hw_n >= MAX_ROWS) return;
  if (!hw_val[hw_n]) {
    int w = lv_obj_get_width(hw_body) - 12;
    lv_obj_t* r = box(hw_body, w, LV_SIZE_CONTENT, NONE);
    lv_obj_set_style_pad_ver(r, 2, 0);
    label(r, &ms_font_11, C_MUTED, k);
    hw_val[hw_n] = label(r, &ms_font_11, C_TEXT, "");
    lv_obj_set_width(hw_val[hw_n], w - 86); lv_label_set_long_mode(hw_val[hw_n], LV_LABEL_LONG_WRAP);
    lv_obj_set_x(hw_val[hw_n], 86);
  }
  lbl_set(hw_val[hw_n++], v);
}
static void hw_fill(lv_timer_t*) { hw_n = 0; rows(hw_row); }

void hwcheck_open() {
  hw_close();
  memset(hw_val, 0, sizeof(hw_val));
  hw_ov = box(lv_layer_top(), DW, SH, C_BG);
  lv_obj_add_flag(hw_ov, LV_OBJ_FLAG_CLICKABLE);   // nothing under it reacts
  lv_obj_t* x = button(hw_ov, KEYSZ(44, 32), KEYSZ(30, 24), C_SURF_HI, C_TEXT, LV_SYMBOL_LEFT, [](lv_event_t*) { hw_close(); }, nullptr);
  lv_obj_set_pos(x, 4, 3);
  lv_obj_t* t = label(hw_ov, &ms_font_15b, C_TEXT, DW < 300 ? "Hardware" : "Hardware check");
  lv_obj_set_pos(t, 56, 9);
  if (MSBuzzer::available()) {
    lv_obj_t* s = button(hw_ov, 92, KEYSZ(30, 24), C_SURF_HI, C_ACCENT, LV_SYMBOL_PLAY " Sound", [](lv_event_t*) {
      static const MSBuzzer::Step TUNE[] = { { 660, 160 }, { 0, 40 }, { 880, 160 }, { 0, 40 }, { 1320, 260 } };
      MSBuzzer::play(TUNE, 5, 3); }, nullptr);
    lv_obj_set_pos(s, DW - 96, 3);
  }
  hw_body = scroll_list(hw_ov, DW, SH - 36);
  lv_obj_set_pos(hw_body, 0, 36);
  lv_obj_set_style_pad_all(hw_body, 6, 0);
  lv_obj_set_style_pad_row(hw_body, 0, 0);
  lv_obj_update_layout(hw_ov);
  hw_fill(nullptr);
  hw_tmr = lv_timer_create(hw_fill, 500, nullptr);
}

}  // namespace MSUI
#endif
