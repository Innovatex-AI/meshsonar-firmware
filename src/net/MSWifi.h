// Wi-Fi for MeshSonar Firmware: saved networks (NVS, up to 5), auto-join, async scan, internet time (sets the
// MeshCore RTC), and a small web page on the radio for loading map packs (MSWeb). Runs alongside Bluetooth.
#pragma once
#include <Arduino.h>

namespace MSWifi {
  struct Net { char ssid[33]; int8_t rssi; bool secure; bool saved; };

  void begin();
  void loop();

  bool enabled();
  void setEnabled(bool on);
  bool connected();
  const char* ssid();          // current network
  String ip();
  int  rssi();
  const char* stateText();     // "Off", "Searching", "Connecting to X", "Connected to X", "Wrong password?"...
  bool timeSynced();

  void startScan();
  bool scanning();
  int  scanResults(Net* out, int max);   // sorted strongest first; marks saved ones

  bool isSaved(const char* ssid);
  void connectTo(const char* ssid, const char* pass);   // saves and connects; pass may be "" for open networks
  void connectSaved(const char* ssid);
  void forget(const char* ssid);
  int  savedCount();
  const char* savedSsid(int i);
}

namespace MSWeb {
  void begin();                // starts the web server task (once Wi-Fi is up)
  const char* code();          // 6-digit code shown on the screen; required to upload
  bool busy();                 // true while a map pack is being written
  int  progress();             // 0..100 while busy
  bool takePackChanged();      // true once after a pack upload finished (map should reopen the pack)
  const char* lastResult();
}
