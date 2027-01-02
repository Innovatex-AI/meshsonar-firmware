// M5Stack CardKB I2C keyboard (address 0x5F): found automatically on the kit's sensor bus (Wire, GPIO4 SDA /
// GPIO3 SCL, the bus of the back-panel Sensor sockets and the DA217 accelerometer) or the touch bus (Wire1, GPIO47 /
// GPIO48). Plug-in at any time: the bus is probed every 3 s while no keyboard is present.
// Keys go to MSUI::keyInput (compose / prompt text field, Enter = send or OK, Esc = cancel or back).
#pragma once
#include <stdint.h>

namespace MSKbd {
  static const uint8_t ADDR = 0x5F;
  void poll(uint32_t now_ms);        // call from the UI loop (same task as touch, so the buses are not shared across tasks)
  bool present();
  const char* busName();             // "sensor bus (GPIO4/3)", "touch bus (GPIO47/48)" or "none"
  uint32_t keyCount();
  uint8_t lastKey();
  void rescan();                     // probe both buses now
}

// What only some keyboards can do. The pages ask here and never name a board: one set of screens for all four radios.
// MS_SHORTCUTS: a modifier and a letter opens something (T-Deck: Alt held, M9: Ctrl, then the letter).
#if defined(MS_BOARD_TDECK)
#include "MSKeysTDeck.h"
#define MS_SHORTCUTS
#define MS_MOD_PLUS "Alt + "
#define MS_MOD_TITLE "Alt + letter"
namespace MSKbd {
  inline int keysDown() { return MSKeysTDeck::keysDown(); }
  inline uint32_t spaceHeldMs() { return MSKeysTDeck::spaceHeldMs(); }
  inline bool rawKeys() { return MSKeysTDeck::rawKeys(); }
  inline const char* kind() { return MSKeysTDeck::keyboardKind(); }
  inline void light(uint8_t v) { MSKeysTDeck::keyLight(v); }
}
#elif defined(MS_BOARD_M9)
#include "MSKeysM9.h"
#define MS_SHORTCUTS
#define MS_MOD_PLUS "Ctrl, "
#define MS_MOD_TITLE "Ctrl, then a letter"
namespace MSKbd {
  inline int keysDown() { return 0; }            // its chip gives one key at a time and never says it was let go
  inline uint32_t spaceHeldMs() { return 0; }
  inline bool rawKeys() { return true; }
  inline const char* kind() { return MSKeysM9::address() == 0x6D ? "Newer hardware" : MSKeysM9::address() ? "Older hardware" : "No answer"; }
  inline void light(uint8_t v) { MSKeysM9::keyLight(v); }
}
#else
namespace MSKbd {
  inline int keysDown() { return 0; }
  inline uint32_t spaceHeldMs() { return 0; }
  inline bool rawKeys() { return false; }
  inline const char* kind() { return "None"; }
  inline void light(uint8_t) { }
}
#endif
