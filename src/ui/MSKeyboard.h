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
