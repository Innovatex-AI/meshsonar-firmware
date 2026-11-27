// Buzzer on the Heltec V4 Expansion Kit (touch). The kit's buzzer is an optional plug-in module in one of the
// back-panel "Sensor" sockets; those sockets carry GPIO6 (Heltec expansion board schematic V0.7, sockets EXA1-EXA5,
// and Heltec's Meshtastic build for this kit uses PIN_BUZZER=6). The pin is set with -D MS_PIN_BUZZER in platformio.ini;
// without it every call here is a no-op and the UI falls back to screen flashes.
// Non-blocking: play() starts a pattern and an esp_timer steps through it (LEDC square wave, duty = volume).
#pragma once
#include <stdint.h>

namespace MSBuzzer {
  struct Step { uint16_t hz; uint16_t ms; };   // hz 0 = silence

  bool available();                  // compiled with a buzzer pin
  int  pin();                        // -1 when not available
  void begin();
  // volume 1 (quiet) .. 3 (loud); a new pattern replaces one that is playing
  void play(const Step* steps, uint8_t n, uint8_t volume);
  void tone(uint16_t hz, uint16_t ms, uint8_t volume);
  void stop();
  bool busy();
}
