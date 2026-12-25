// MeshSonar local app API (/api/app/v1/...), served by the radio's web server on the local Wi-Fi. Reference with request and
// response examples: docs/APP-INTEGRATION.md.
//
// Discovery: mDNS host meshsonar-<first 4 key bytes hex>.local, service _meshsonar._tcp (MSMdns), and GET /api/app/v1/info.
// Pairing proves the app talks to the radio it is connected to over Bluetooth, with MeshCore's own signing commands
// (CMD_SIGN_START / DATA / FINISH, which every companion app can send): the radio hands out a one-time nonce and signs the
// app's nonce with its key (so the app knows the Wi-Fi side is the same radio); the app has the radio sign the pairing text
// over Bluetooth and sends the signature back; the radio checks it against its own key and issues a token. A second way, for
// an app with no Bluetooth link, is approval on the radio's screen. Up to 4 app tokens are kept (NVS "msapp", hashed).
// Requests: GET, or POST with form fields or a JSON object body, and the header "X-MS: 1" on every POST. Authorised calls carry
// "Authorization: Bearer <token>". Every reply is JSON. Work that belongs to the UI loop is handed to it (one call at a time).
// The same calls work over Bluetooth without a token (2.4.6): MSApiFrames.h, called by MSHandoff.
#pragma once
#include <Arduino.h>

class WebServer;

namespace MSAppApi {
  void registerRoutes(WebServer& server);   // MSWeb::begin()
  void webTick(bool server_up);             // web task loop: mDNS responder (only while the web server runs)
  void serviceUI();                         // UI loop (from MSWeb::serviceUI): runs the web task's handed-over call
  bool btFrame(const uint8_t* f, size_t len);   // a frame from the Bluetooth link; true: it was a settings call (0xF4)
  size_t btNext(uint8_t* out);              // our next answer frame for it (up to 172 bytes), or 0
  void btLost();                            // the link dropped: forget the request and its answer
  bool authorized(WebServer& server);       // the current request carries a valid app token (map, app and firmware uploads)
  int  tokenCount();
  void console(const char* arg);            // "appapi [status|tokens|token|revoke N|all|mdns on|off|signpair NONCE APPNONCE]"
}
