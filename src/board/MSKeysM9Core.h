// MeshSonar Firmware (GPL-3.0). Which bytes from the ThinkNode M9's keyboard chip are key presses, and which key
// (tested in test/test_keys_m9). The chip gives the last key once and nothing about its release. It has no debounce: a
// slow or worn key comes twice. The rule for that is wadamesh's (variants/thinknode_m9/M9KeyGuard.h, GPL-3.0): the same
// letter again within three fifths of the writer's usual gap between letters is the same press.
#pragma once
#include <stdint.h>

namespace MSKeysM9 {

struct Guard {
  uint8_t last = 0; uint32_t at = 0;
  uint32_t pace = 0;          // usual gap between two different letters, 0 = not known yet
  uint8_t before = 0xFF;      // the byte read before this one
};
static const uint32_t SAME_MIN = 70, SAME_MAX = 250, PAUSE = 1500;
inline bool letter(uint8_t c) { return c >= 0x20 && c < 0x7F; }

inline bool pressed(Guard& g, uint8_t c, uint32_t now) {
  uint8_t before = g.before; g.before = c;
  if (c == 0x00 || c == 0xFF) return false;
  if (c == 0x88 && before != 0x00) return false;   // on some chips the empty value, on others the key in the middle of the arrows
  uint32_t gap = now - g.at;
  if (g.last && c == g.last) {
    uint32_t same = SAME_MIN;
    if (letter(c)) { same = g.pace ? g.pace * 3 / 5 : SAME_MAX; if (same < SAME_MIN) same = SAME_MIN; if (same > SAME_MAX) same = SAME_MAX; }
    if (gap < same) return false;
  } else if (g.last && letter(c) && letter(g.last) && gap < PAUSE) {
    if (!g.pace) g.pace = gap;
    else { uint32_t step = gap < g.pace * 2 ? gap : g.pace * 2; g.pace = (g.pace * 3 + step) / 4; }   // a pause to think counts as two letters at most
  }
  g.last = c; g.at = now;
  return true;
}

// the chip's code -> the key MSUI::keyInput knows (MSUIFocus.h); 0 = none
inline uint8_t key(uint8_t c) {
  if (letter(c)) return c;
  switch (c) {
    case 0x0D: case 0x08: case 0x89: case 0xB4: case 0xB5: case 0xB6: case 0xB7:   // OK, Del, held Del, arrows
    case 0x81: case 0x82: case 0x83: case 0x84: case 0x85: case 0x90: return c;    // Chat, Home, menu, Location, Map, Ctrl
    case 0x86: return 0x1B;                // Back
    case 0x87: return c;                   // held Location: the GPS page
    case 0x88: return 0x83;                // middle of the arrows on some chips: the menu key too
    case 0xA3: return c;                   // held OK: screen off and keys locked, as in the M9's own firmware
    default: return 0;
  }
}
}
