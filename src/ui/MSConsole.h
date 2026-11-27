// Development console on the USB serial port (115200). Commands:
//   shot              dump the current screen (RGB565) for tools/shot.py
//   tap X Y [ms]      inject a touch at screen pixel X,Y
//   page NAME         home | chats | thread | nodes | map | more | info
//   touch on|off      log raw touch reports
//   tmap S FX FY      touch mapping: swap XY, flip X, flip Y (0/1 each)
//   i2c               scan the touch bus
//   stats             heap, PSRAM, uptime, contacts
#pragma once
class UITask;
namespace MSConsole {
  void begin(UITask* t);
  void loop();
}
