// Feeds controller frames to the real MSTouch and gives back what the screen gets, for the V4 and the V4-R8 tests.
#pragma once
#include <MSTouch.h>
#include <fstream>
#include <sstream>
#include <string>

struct Rig {
  MSTouch t; TwoWire& bus; uint32_t period; int x = 0, y = 0; bool down = false;
  Rig(TwoWire& b, uint32_t p) : bus(b), period(p) { host_ms = 1000; t.begin(); none(); }
  void set(int points, int ev, int rx, int ry, int id, bool good = true) {
    uint8_t* f = bus.frame; memset(f, 0, 16);
    f[2] = points;
    if (points) { f[3] = ev << 6 | rx >> 8; f[4] = rx; f[5] = id << 4 | ry >> 8; f[6] = ry; }
    for (int i = 0; i < 7; i++) f[7] += f[i];
    if (!good) f[7] ^= 0x55;
  }
  void second(int rx, int ry, int id) { uint8_t* f = bus.frame; f[2] = 2; f[9] = 0x80 | rx >> 8; f[10] = rx; f[11] = id << 4 | ry >> 8; f[12] = ry; f[7]++; }
  bool step() { host_ms += period; int nx = x, ny = y; down = t.read(nx, ny); if (down) { x = nx; y = ny; } return down; }
  bool at(int rx, int ry, int id = 0) { set(1, 2, rx, ry, id); return step(); }
  bool none() { set(0, 0, 0, 0, 0); return step(); }
  void lift() { for (int i = 0; i < 12; i++) none(); }
};

// The screen's own turn (LVGL 9 for the point, MSUI ui_to_base for the way back). Base frame = 320x240.
inline void to_ui(int rot, int x, int y, int& ux, int& uy) {
  switch (rot) {
    case 1: ux = 239 - y; uy = x; break;
    case 2: ux = 319 - x; uy = 239 - y; break;
    case 3: ux = y; uy = 319 - x; break;
    default: ux = x; uy = y;
  }
}
// where on the panel's glass (portrait pixels) a point of the turned screen is: what an exact controller reports
inline void ui_to_glass(int rot, int ux, int uy, int& rx, int& ry) {
  int x = ux, y = uy;
  if (rot == 1) { x = uy; y = 239 - ux; } else if (rot == 2) { x = 319 - ux; y = 239 - uy; } else if (rot == 3) { x = 319 - uy; y = ux; }
  rx = y; ry = 319 - x;
}
inline std::string file(const char* p) { std::ifstream f(p); std::stringstream s; s << f.rdbuf(); return s.str(); }
