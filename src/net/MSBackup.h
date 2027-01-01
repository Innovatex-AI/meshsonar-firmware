// Settings backup and restore on the radio's local web page (Wi-Fi screen > Phone or computer, then the page at
// http://<radio IP>/). File format and what may be in it: MSBackupFmt.h. Never in a backup: the private key, Wi-Fi
// passwords, app tokens, the lock PIN, the drive upload key.
//
// Routes (same sign-in as the map upload: the 6-digit code on the radio's Wi-Fi screen as "code", or a paired app's
// "Authorization: Bearer" token; 5 wrong codes lock backup and restore for a minute):
//   POST /backup                 the backup file, streamed (settings, channels, contacts)
//   POST /restore/settings       body {"groups":["display",...],"settings":{...}}: only the ticked groups are written
//   POST /restore/channels       body {"channels":[...]} (up to 40)
//   POST /restore/contacts       body {"contacts":[...]} (up to 10 per request; the page sends the file in batches)
//   POST /restore/finish         body {"restart":true}: restarts the radio 8 s later so restored settings load
// Threads: the routes run in the web task; everything that reads or changes the radio runs on the UI loop
// (serviceUI(), called from MSWeb::serviceUI()).
#pragma once
#include <Arduino.h>

class WebServer;

namespace MSBackup {
  void registerRoutes(WebServer& server);   // MSWeb::begin()
  void serviceUI();                         // UI loop: runs the web task's backup / restore step
#ifdef MS_TDECK_UI
  // the same file made for, and read back from, the memory card (MSUITools2.cpp). One step per pass of the UI loop:
  // 0 = more to do, 1 = done, -1 = failed.
  bool cardSaveBegin();
  int  cardSaveStep(char** file, size_t* len, int* channels, int* contacts);   // on 1 the file is the caller's (heap_caps_free)
  bool cardRestoreBegin(char* file, size_t len);                                // takes the file; false = not a backup (the caller keeps it)
  int  cardRestoreStep(int* settings, int* channels, int* contacts);            // on 1 the radio restarts by itself when settings changed
#endif
  void console(const char* arg);            // "backup": what a backup holds now; "backup settings": print that part
}
