// Firmware updates for MeshSonar Firmware.
//
// Three ways in, one write path (the inactive app slot only: settings, contacts, messages and maps are never touched):
//  1. Over Wi-Fi from MeshSonar: a small JSON feed per channel (stable / beta) names the newest build; the radio
//     downloads it over HTTPS (ESP-IDF certificate bundle) straight into the other app slot, checks size, image header,
//     the MeshSonar marker and SHA-256, then asks to restart.
//  2. From a computer on the same Wi-Fi: POST /update on the radio's web page (multipart .bin), protected by the 6-digit
//     code shown on the radio's screen, the same way the map upload is. The radio restarts into it once it is checked.
//  3. Over USB from the web flasher (web/flasher, ESP Web Tools): not handled here.
//
// Rollback: the bootloader's app rollback is on in this Arduino-ESP32 build (CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE).
// A new image boots as "pending verify"; this module marks it valid after the UI has run for 60 s. If it crashes,
// hangs into a watchdog reset or is power-cycled before that, the bootloader starts the previous firmware again and
// the Updates page says so.
#pragma once
#include <Arduino.h>
#include <WebServer.h>

namespace MSOta {
  void registerRoutes(WebServer& server);   // called by MSWeb::begin()
  void loop();                              // called from the UI loop

  enum State { IDLE, CHECKING, DOWNLOADING, RECEIVING, READY, REBOOTING };
  State state();
  bool busy();                 // checking, downloading or receiving
  int  progress();             // 0..100 while downloading / receiving
  const char* stateText();     // one plain line for the screen
  const char* lastResult();    // last finished check / install / boot outcome (kept in NVS)

  struct Offer {
    bool valid;                // a feed was read
    bool newer;                // newer than this firmware
    bool allowed;              // this firmware is at least min_version (else: use the USB web flasher)
    char channel[8];
    char version[24];
    uint32_t build;
    uint32_t size;
    char sha256[65];
    char min_version[24];
    char url[192];
    char notes[512];
    uint32_t checked_at;       // millis() of the check
  };
  const Offer& offer();

  // channel and daily check (NVS "msota")
  bool beta();
  void setBeta(bool on);
  bool autoCheck();
  void setAutoCheck(bool on);
  const char* feedUrl();       // the feed for the current channel (or the test override)
  void setFeedOverride(const char* url);   // "" = MeshSonar's feed

  bool checkNow(bool quiet = false);       // false if busy or no Wi-Fi; quiet: banner only when newer
  bool install(bool force = false);        // download the offered build; force: also when not newer
  void restartNow();
  bool takeBanner();           // true once after a daily check found a newer build
  bool takeReady();            // true once after an over-Wi-Fi install finished (ask to restart)
  bool takeReceiveStart();     // true once when a computer starts sending firmware (show the Updates page)

  // this firmware
  const char* runningSlot();   // "app0" / "app1"
  bool pendingVerify();        // new image not yet marked good
  uint32_t validInSeconds();   // seconds until it is marked good (0 when not pending)

  // Bluetooth upload (MSHandoff file transfer, docs/handoff-protocol.md): the same writer and checks as POST /update.
  // Arduino loop task only. err gets a plain line on false.
  bool bleBegin(uint32_t size, const uint8_t sha256[32], char* err, size_t n);
  bool bleWrite(const uint8_t* b, size_t len, char* err, size_t n);
  bool bleFinish(bool restart, char* err, size_t n);   // checks, selects it for the next boot; restart in 3 s or ask on screen
  void bleAbort();
  const char* readyVersion();  // version of the build waiting for a restart (READY)

  void console(const char* arg);   // "ota status|check|install [force]|channel stable|beta|auto on|off|feed URL|restart"
}
