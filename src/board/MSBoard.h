// MeshSonar Firmware (GPL-3.0). Board facts in one place: identity, capabilities, the LoRa front end (FEM) and its
// TX power at the antenna, why the radio last restarted, and how slow the main loop gets. New boards add a row to the
// capability table in MSBoard.cpp instead of scattering #ifdefs through the UI.
#pragma once
#include <stdint.h>
#include <stddef.h>

namespace MSBoard {
  struct Caps {
    const char* id;          // feed / marker board id, e.g. "heltec_v4_touch"
    const char* model;       // human name for Device info
    bool has_sd;             // microSD slot
    bool has_buzzer_pin;     // a buzzer can be fitted
    bool has_fem_lna_ctl;    // front-end LNA can be switched (V4.3 KCT8103L)
    bool touch_shares_lcd_reset;
    uint32_t psram_bytes;    // detected at boot
  };
  enum Fem : uint8_t { FEM_NONE = 0, FEM_GC1109 = 1, FEM_KCT8103L = 2, FEM_OTHER = 3 };

  void begin();                         // once, early in UITask::begin
  const Caps& caps();
  Fem fem();
  const char* femName();                // "GC1109 (V4.2)", "KCT8103L (V4.3)", "none"
  // Estimated conducted power at the antenna for a chip (SX1262) setting, dBm x10; INT16_MIN when unknown for this FEM.
  int16_t antennaDbm10(int chip_dbm);
  // One-line advice for the TX setting, or nullptr (e.g. "Above 18 adds about 1 dB for about 140 mA more").
  const char* txAdvice(int chip_dbm);

  // Restarts: the reason for this boot, plus what the radio was doing just before an unexpected one.
  const char* resetReason();            // "power-on", "panic", "task watchdog", ...
  bool lastWasCrash();
  const char* lastCrashNote();          // "page chats, up 3 h 12 min, internal RAM 41 KB" or ""
  void breadcrumb(const char* where);   // cheap: stores a short tag in RTC memory (survives a crash, not power-off)

  // Main loop timing (UITask::loop calls tick() once per pass).
  void tick();
  uint32_t loopMaxMs();                 // slowest pass since boot
  uint32_t loopSlowCount();             // passes over 100 ms
  void loopResetStats();
  uint32_t usbStuckSeconds();
  // per-section timing of the main loop (console "prof"): slowest pass of each section and how many took > 100 ms
  enum Sec : uint8_t { SEC_MESH, SEC_CMD, SEC_UPLINK, SEC_TCP, SEC_DRIVE, SEC_SAVE, SEC_UI, SEC_UI_REFRESH, SEC_UI_DRAW, SEC_UI_MAP, SEC_N };
  void secAdd(Sec s, uint32_t ms);
  void secPrint();
  // finer timing inside a section (console "prof"): slowest pass and passes over 100 ms per named step
  void subAdd(const char* name, uint32_t ms);
  extern volatile const char* g_step;
  void stallPrint();
  void stacksPrint();
#define MS_PROF(name, stmt) do { MSBoard::g_step = name; uint32_t _pt = millis(); stmt; MSBoard::subAdd(name, millis() - _pt); } while (0)
  void secReset();          // seconds the USB TX ring sat full with no progress (keep-alive re-arms it)
}
