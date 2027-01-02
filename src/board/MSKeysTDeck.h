// MeshSonar Firmware (GPL-3.0). LilyGo T-Deck: the keyboard (its own ESP32-C3, I2C 0x55) and the trackball.
// sample() runs in the touch task, so one task owns the I2C bus; MSKbd::poll() hands the keys to MSUI::keyInput on the main
// loop, with the same codes as the plug-in keyboard: Enter 0x0D, Backspace 0x08, arrows 0xB4 left, B5 up, B6 down, B7 right.
// Ball click = 0x0D while no text is being written, ball held = KEY_MENU.
#pragma once
#include <stdint.h>

namespace MSKeysTDeck {
  static const uint8_t ADDR = 0x55;
  static const uint8_t KEY_MENU = 0xB8;    // the same as holding a finger on the outlined control
  static const uint8_t KEY_OK = 0xB9;      // ball click: like Enter, but never sends a text

  void begin();
  void sample(uint32_t now_ms);
  bool next(uint8_t& c);
  bool present();                          // the keyboard answered
  uint8_t lastKey();                       // last code the keyboard sent
  uint32_t keyCount();
  uint32_t ballSteps(int dir);             // 0 left, 1 up, 2 down, 3 right: steps since start, for the hardware check
  uint32_t ballClicks();
  bool ballReversed();
  void setBallReversed(bool on);           // saved
  int keysDown();                          // how many keys are down (0 on an older keyboard, which cannot tell)
  uint32_t heldMs(); uint32_t spaceHeldMs();
  bool rawKeys();                          // Alt + letter works
  const char* keyboardKind();
  void keyLight(uint8_t v);                // 0..255
  void keyboardAsk();                      // find out again which keyboard it is
}
