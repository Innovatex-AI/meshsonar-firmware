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
  // joins (pass may be "" for an open network); the network is saved only once it has connected. Same as join(s, p).
  void connectTo(const char* ssid, const char* pass);
  void connectSaved(const char* ssid);   // a saved network, now (also ends a Disconnect)
  void forget(const char* ssid);
  int  savedCount();
  const char* savedSsid(int i);

  // ---- for the Wi-Fi screen (MSUIWifi.cpp)
  static const int MAX_SAVED = 5;
  // why the last try on a network failed, as words (errText); kept per network until it connects
  enum Err : uint8_t { E_NONE = 0, E_WRONG_PASSWORD, E_NOT_FOUND, E_NO_ANSWER };
  const char* errText(uint8_t e);        // "Wrong password", "Network not found", "No answer from the router", ""
  struct SavedInfo { char ssid[33]; bool hidden; bool inRange; bool secure; int8_t rssi; uint8_t err; };
  bool savedInfo(int i, SavedInfo& out); // most recently connected first; inRange/rssi/secure from the last scan
  uint8_t lastError(const char* ssid);   // saved or just tried; E_NONE when none
  // join a network that is not saved yet (or a saved one with a new password). It is saved only after it connects;
  // replace = a saved network to forget then (the list is full: MAX_SAVED); hidden = not in scans (auto-join tries it blind)
  void join(const char* ssid, const char* pass, bool hidden = false, const char* replace = nullptr);
  bool connecting();                     // a try is under way
  const char* connectingSsid();
  // the outcome of the last join(), once: 0 = nothing new, 1 = connected and saved, 2 = connected but not saved (list
  // full), -Err = failed. ssid_out (33 bytes) gets the network's name.
  int  takeJoinResult(char* ssid_out);
  void disconnect();                     // drop the network and stay off it until a network is tapped or Wi-Fi is turned on
  bool userDisconnected();
  uint32_t lastScanMs();                 // millis() when the last scan finished (0 = never)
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
