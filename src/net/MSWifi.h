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
  bool passwordRefused(const char* ssid);   // this saved network refused its password 3 times in a row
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

class WebServer;
namespace MSWeb {
  void begin();                // registers the routes (no task, no socket); open() calls it
  // on demand: open for this many minutes with no request (0 = close now); the server listens while Wi-Fi is up
  void open(uint16_t minutes = 10);
  void close();
  bool isOpen();               // asked to be open (Wi-Fi may still be down)
  bool running();              // listening on port 80
  uint16_t minutesLeft();      // until it closes for being idle
  const char* code();          // 6-digit code shown on the screen; required to upload
  bool busy();                 // true while a map pack is being written (browser upload or MSMapDl download)
  int  progress();             // 0..100 while busy
  bool takePackChanged();      // true once after a pack upload finished (map should reopen the pack)
  const char* lastResult();
  void serviceUI();                    // UI loop: runs the app API's handed-over call (MSAppApi::serviceUI)
  bool authorized(WebServer& s);       // for other route owners (OTA): true when the current request has a paired app's token
  void consoleStatus();                // serial console "web": URL, running, screen code
}
