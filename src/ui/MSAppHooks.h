// Small accessors the local app API (src/net/MSAppApi.cpp) uses to read and change settings that the touch UI owns.
// All of them run on the UI loop only (the app API hands its work to the UI loop, like the web console does).
#pragma once
#include <stdint.h>

namespace MSUI {
  // sounds and notifications (MSUINotify.cpp)
  struct NotifySettings {
    bool buzzer_fitted;      // the plug-in buzzer is fitted (else events flash the screen)
    bool buzzer_built;       // this firmware has a buzzer pin (read only)
    uint8_t volume;          // 1 quiet, 2 medium, 3 loud
    bool flash;              // also flash the screen
    uint8_t events;          // bit per NotifyEvent (0 DM, 1 channel, 2 mention, 3 delivered, 4 not delivered, 5 low battery)
    bool quiet_on;
    uint16_t quiet_start, quiet_end;   // minutes after local midnight
  };
  void notify_get(NotifySettings& s);
  bool notify_set(const NotifySettings& s);   // false if a value is out of range (nothing changed); saves

  // lock screen (MSUISettings.cpp)
  bool lock_is_set();                        // a PIN is set
  void lock_now();                           // locks at once (only when a PIN is set)
  bool lock_set_pin(const char* pin);        // only when no PIN is set; 4 to 8 digits
  int  lock_clear(const char* pin);          // 0 cleared, -1 wrong PIN, -2 no PIN set
}

// Spectrum bins for the app API. Weak: MSUIRf.cpp provides it (docs/APP-INTEGRATION.md, "Spectrum bins accessor");
// without it the API reports the scan state but no bins.
namespace MSRf {
  struct ScanView { float f0, f1, step; int n; uint32_t sweeps, seq; const int16_t* last; const int16_t* peak; };   // half-dB, INT16_MIN = no value
  bool scanView(ScanView& v) __attribute__((weak));
}
