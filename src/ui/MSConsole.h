// Development console on the USB serial port (115200). Commands:
//   shot              dump the current screen (RGB565) for tools/shot.py
//   tap X Y [ms]      inject a touch at screen pixel X,Y
//   page NAME         home | chats | thread | nodes | map | more | info
//   touch on|off      log raw touch reports
//   cal               run touch calibration
//   rot 0..3 | auto   lock rotation (quarter turns) or auto-rotate
//   rmap A B C D      IMU direction (+Y -X -Y +X) to quarter turns
//   imu on|off        log accelerometer
//   i2c               scan the touch bus
//   stats             heap, PSRAM, uptime, contacts
//   web               web server: URL, running, the map/firmware upload code shown on the screen
//   drive start [label]|stop|now|status|list|upload|key [new]|set interval|dist|listen|live|every N   drive engine (MSDrive)
//   ota status|check|install [force]|channel stable|beta|auto on|off|feed URL|default|restart|valid   firmware updates
#pragma once
class UITask;
namespace MSConsole {
  void begin(UITask* t);
  void loop();
}
