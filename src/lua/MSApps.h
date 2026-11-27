// MeshSonar app platform: small Lua 5.4 apps that run on the radio, one at a time, in a sandbox.
//
// Apps live in SPIFFS as /apps/<id>/main.lua + /apps/<id>/app.json. They come from three places: the apps built into
// the firmware (installed on first boot and when the firmware carries a newer version), the MeshSonar app catalog over
// Wi-Fi (each file checked against the SHA-256 in the catalog), and upload from a computer through the radio's web page
// (http://<radio>/apps, same 6-digit code as the map upload).
//
// Sandbox: no io, os, package/require, debug library or bytecode; `load` takes text only. Each app gets its own memory
// arena in PSRAM (app.json "memory_kb", 16-96 KB, default 64) and every call into it has a time budget (a count hook
// plus a wall-clock limit), so a bad app stops with its error on screen instead of hanging or crashing the radio.
// Closing the app frees the whole arena. Apps can read mesh data but can never transmit. API: docs/LUA-APPS.md.
#pragma once
#include <Arduino.h>

class WebServer;

namespace MSApps {
  struct Info {
    char id[11];          // [a-z0-9_], 1-10 characters (SPIFFS names are 31 characters at most)
    char name[24];
    char version[12];
    char icon[4];         // 1-3 characters shown on the app's tile
    char desc[64];
    char src[9];          // "builtin", "catalog", "upload"
    bool http;            // may use http.get
    uint8_t mem_kb;       // memory arena size
    uint32_t size;        // main.lua bytes
  };
  struct CatEntry {
    char id[11], name[24], version[12], icon[4], desc[64];
    char url[160];
    char sha256[65];
    uint32_t size;
    uint8_t mem_kb;
    bool http;
  };

  void begin();                         // once SPIFFS is up: installs or updates the built-in apps, reads the list
  void rescan();
  int  count();
  const Info* info(int i);
  const Info* find(const char* id);
  uint32_t changeSeq();                 // changes when the list, catalog, install or running state changes

  bool run(const char* id);             // stops the current app first; false (and lastError) if it cannot start
  void stop();                          // unloads the app and frees its memory
  bool running();
  const Info* current();                // the running (or last failed) app
  bool failed();                        // the app stopped with an error
  const char* errorText();              // "Line 12: attempt to index a nil value" or why it could not start
  const char* homeLine();               // the running app's home screen line, "" when none
  bool remove(const char* id);          // deletes an installed app's files (built-ins come back on the next boot)

  // memory and budget figures for `app mem`
  struct Mem { size_t cap, used, peak, free_now; uint32_t calls, slow_ms, stack_free, lua_stack_min; };
  void mem(Mem& m);

  // catalog
  const char* catalogUrl();
  void setCatalogUrl(const char* url);  // "" = the built-in MeshSonar catalog
  void catalogFetch();
  enum CatState { CAT_IDLE, CAT_LOADING, CAT_OK, CAT_ERROR };
  CatState catalogState();
  const char* catalogNote();
  int  catalogCount();
  const CatEntry* catalogEntry(int i);
  bool installFromCatalog(int i);       // starts the download; false if busy / no Wi-Fi
  bool installing();
  const char* installNote();            // last install result

  void registerRoutes(WebServer& server);   // called by MSWeb::begin(); /apps upload page, protected by the screen code
  void console(const char* arg);            // serial: app list | run <id> | stop | mem | log | catalog [url] | install <id>
  void tick();                               // runs from an LVGL timer every 50 ms (timers, web replies, redraws)

  // log of the running app's print() output (also echoed to Serial as "APP> ...")
  int  logLines();
  const char* logLine(int i);
}
