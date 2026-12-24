// MeshSonar Firmware (GPL-3.0). See MSTcp.h. Frame handling adapted from MeshCore's SerialWifiInterface
// (src/helpers/wifi/SerialWifiInterface.cpp, MIT, MeshCore contributors).
#include "MSTcp.h"
#include <Arduino.h>
#include <WiFi.h>
#include <Preferences.h>
#include <esp_heap_caps.h>
#include <helpers/BaseSerialInterface.h>
#include "MSInbox.h"
#include "MSInboxCore.h"
#include "MSMsgSync.h"
#include <helpers/MultiSerialInterface.h>
#include "MSWifi.h"
#include "MSRoute.h"

#ifndef TCP_PORT
  #define TCP_PORT 5000
#endif

namespace MSTcp {

// companion command codes refused over Wi-Fi (examples/companion_radio/MyMesh.cpp)
static const uint8_t CMD_EXPORT_PRIVATE_KEY = 23, CMD_IMPORT_PRIVATE_KEY = 24, CMD_SET_DEVICE_PIN = 37, CMD_FACTORY_RESET = 51;
static const uint8_t RESP_CODE_ERR = 1, ERR_CODE_BAD_STATE = 4;

bool refusedOverWifi(uint8_t c) {
  return c == CMD_EXPORT_PRIVATE_KEY || c == CMD_IMPORT_PRIVATE_KEY || c == CMD_SET_DEVICE_PIN || c == CMD_FACTORY_RESET;
}

// ---------------------------------------------------------------- trusted addresses (NVS "mstcp", key "trust")
static const int TRUST_MAX = 8;
static uint32_t trusted[TRUST_MAX];
static int ntrusted = 0;
static void trust_load() {
  Preferences p;
  if (!p.begin("mstcp", true)) return;
  ntrusted = p.getBytes("trust", trusted, sizeof(trusted)) / sizeof(uint32_t);
  p.end();
}
static void trust_save() {
  Preferences p;
  if (!p.begin("mstcp", false)) return;
  p.putBytes("trust", trusted, ntrusted * sizeof(uint32_t));
  p.end();
}
static bool is_trusted(uint32_t ip) { for (int i = 0; i < ntrusted; i++) if (trusted[i] == ip) return true; return false; }
static void add_trusted(uint32_t ip) {
  if (is_trusted(ip)) return;
  if (ntrusted == TRUST_MAX) { memmove(trusted, trusted + 1, (TRUST_MAX - 1) * sizeof(uint32_t)); ntrusted--; }   // oldest out
  trusted[ntrusted++] = ip;
  trust_save();
}
int trustedCount() { return ntrusted; }
void forgetTrusted() { ntrusted = 0; trust_save(); }

// ---------------------------------------------------------------- the link
class Link : public BaseSerialInterface {
public:
  struct Frame { uint8_t len; uint8_t buf[MAX_FRAME_SIZE]; };
  static const int QN = 16;

  WiFiServer server;
  WiFiClient client;
  bool enabled = false, have_client = false, approved = false, asked = false, session_ok = false;
  uint32_t ip = 0;
  char addr[16] = "";
  uint8_t h_type = 0; uint16_t h_len = 0; bool have_hdr = false;
  int skip_left = 0;
  Frame* q = nullptr; int qn = 0;
  void (*ask)(const char*) = nullptr;

  void enable() override { if (!enabled) { enabled = true; qn = 0; } }
  void disable() override { enabled = false; }
  bool isEnabled() const override { return enabled; }
  bool isConnected() const override { return have_client && approved; }
  bool isWriteBusy() const override { return false; }

  size_t writeFrame(const uint8_t src[], size_t len) override {
    if (len && !MSRoute::deliver(this, src)) return len;   // a reply to another link's command
    size_t w = enqueue(src, len);
    MSInbox::onWrite(this, src, len, w == len);
    MSMsgSync::onWrite(this, src, len);
    return w;
  }
  size_t enqueue(const uint8_t src[], size_t len) {
    if (!isConnected() || len == 0 || len > MAX_FRAME_SIZE || !q) return 0;
    if (qn >= QN) return 0;
    q[qn].len = (uint8_t)len; memcpy(q[qn].buf, src, len); qn++;
    flush();
    return len;
  }

  void drop_client() {
    if (have_client) MSInbox::writeFailed(this);   // its unconfirmed message goes back (a new client can take over at once)
    MSMsgSync::linkLost(this);
    if (client) client.stop();
    have_client = approved = asked = session_ok = false;
    ip = 0; addr[0] = 0; have_hdr = false; skip_left = 0; qn = 0;
  }

  void accept() {
    WiFiClient n = server.available();
    if (n) {
      drop_client();   // one client at a time, the newest wins (as MeshCore's interface)
      client = n;
      client.setTimeout(2);   // seconds: a client that stops reading cannot hold the loop longer than this per write
      have_client = true;
      ip = (uint32_t) client.remoteIP();
      snprintf(addr, sizeof(addr), "%s", client.remoteIP().toString().c_str());
      approved = is_trusted(ip);
      Serial.printf("TCP client %s %s\n", addr, approved ? "trusted" : "waiting for approval on the screen");
      if (!approved && ask) { asked = true; ask(addr); }
    }
    if (have_client && !client.connected()) { Serial.printf("TCP client %s left\n", addr); drop_client(); }
  }

  void flush() {   // send queued frames, oldest first
    // 2.1.1: arduino-esp32 2.0.x WiFiClient has no availableForWrite() (Print's returns 0), so the old "while the socket
    // has room" check never sent a single frame: the Wi-Fi app link was mute. Each frame now goes out as one write (header
    // and body together); the socket buffers it, and a write that does not complete means the client is gone.
    while (qn && have_client) {
      uint8_t b[3 + MAX_FRAME_SIZE];
      b[0] = '>'; b[1] = (uint8_t)(q[0].len & 0xFF); b[2] = (uint8_t)(q[0].len >> 8);
      memcpy(b + 3, q[0].buf, q[0].len);
      size_t need = 3 + q[0].len;
      if (client.write(b, need) != need) { Serial.printf("TCP client %s stopped taking data\n", addr); drop_client(); return; }
      qn--;
      memmove(q, q + 1, qn * sizeof(Frame));
    }
  }

  void reply_err(uint8_t code) {
    uint8_t r[2] = { RESP_CODE_ERR, code };
    enqueue(r, 2);   // our own answer: straight to this client
  }

  size_t checkRecvFrame(uint8_t dest[]) override {
    if (!enabled) return 0;
    accept();
    if (!have_client || !approved) return 0;   // an unapproved client's bytes stay in its socket
    flush();
    for (int i = 0; i < 4 && !qn; i++) {   // chat history (docs/message-history.md), a few frames a pass
      uint8_t h[MSInboxCore::FRAME_CAP];
      size_t n = MSMsgSync::next(this, h);
      if (!n) break;
      enqueue(h, n);
      if (!have_client) return 0;
    }
    int avail = client.available();
    if (skip_left) {   // finish skipping a frame we do not take, as far as the bytes are here
      while (skip_left && avail > 0) { uint8_t junk[32]; int k = client.read(junk, skip_left < 32 ? skip_left : 32); if (k <= 0) break; skip_left -= k; avail -= k; }
      if (skip_left) return 0;
    }
    if (!have_hdr) {
      if (avail < 3) return 0;
      uint8_t h[3]; client.readBytes(h, 3); avail -= 3;
      h_type = h[0]; h_len = (uint16_t)(h[1] | (h[2] << 8)); have_hdr = true;
    }
    if (h_type != '<' || h_len > MAX_FRAME_SIZE || h_len == 0) { skip_left = h_len; have_hdr = false; return 0; }
    if (avail < h_len) return 0;
    client.readBytes(dest, h_len);
    have_hdr = false;
    if (refusedOverWifi(dest[0])) {   // keys, PIN and factory reset: Bluetooth or the screen only
      Serial.printf("TCP refused command %u from %s\n", dest[0], addr);
      reply_err(ERR_CODE_BAD_STATE);
      return 0;
    }
    if (MSMsgSync::onCommand(this, dest, h_len)) return 0;
    // Hand-off and file commands (docs/handoff-protocol.md) work over Bluetooth only. They have no answer: an ERR from
    // MeshCore was taken by the app as the answer to its next command, and it read no channels over Wi-Fi.
    if (dest[0] >= 0xE0 && dest[0] <= 0xE7) return 0;
    uint8_t r[MSInboxCore::FRAME_CAP];
    size_t rn = MSInbox::onCommand(this, dest, h_len, r);   // SYNC_NEXT_MESSAGE: answered from the saved inbox
    if (rn) { if (enqueue(r, rn) != rn) MSInbox::writeFailed(this); return 0; }
    MSRoute::onCommand(this, dest[0]);
    return h_len;
  }
};

static Link* L = nullptr;
static bool started = false, registered = false;
static MultiSerialInterface* M = nullptr;
static void (*s_ask)(const char*) = nullptr;

void begin(MultiSerialInterface* mux) {
  M = mux;
  trust_load();
  L = new Link();
  L->q = (Link::Frame*) heap_caps_calloc(Link::QN, sizeof(Link::Frame), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!L->q) L->q = (Link::Frame*) calloc(Link::QN, sizeof(Link::Frame));
  L->ask = s_ask;
  MSInbox::addLink(L);
  MSMsgSync::addLink(L, "Wi-Fi");
}

void loop() {
  if (!L) return;
  bool up = MSWifi::connected();
  if (up && !started) {   // lwIP must be up before the listening socket is made; again after Wi-Fi comes back
    L->server.begin(TCP_PORT);
    L->server.setNoDelay(true);
    L->enable();
    if (!registered && M) registered = M->addInterface(InterfaceType::WiFi, L);   // only now: never polled unstarted
    started = true;
    Serial.printf("TCP companion listening on %s:%d (Bluetooth stays on)\n", MSWifi::ip().c_str(), TCP_PORT);
  } else if (!up && started) {
    L->drop_client();
    L->server.end();
    L->disable();
    started = false;
  }
  if (started) L->accept();   // notice a new client (and show the prompt) even when the mesh is busy elsewhere
}

bool built() { return true; }
bool listening() { return started && MSWifi::connected(); }
bool clientConnected() { return L && started && L->isConnected(); }
uint16_t port() { return TCP_PORT; }
const char* clientAddress() { return L && L->have_client ? L->addr : ""; }
bool awaitingApproval() { return L && L->have_client && !L->approved; }

void setAskHook(void (*ask)(const char*)) { s_ask = ask; if (L) L->ask = ask; }
void decide(bool allow, bool remember) {
  if (!L || !L->have_client) return;
  if (allow) { L->approved = true; if (remember) add_trusted(L->ip); Serial.printf("TCP client %s allowed%s\n", L->addr, remember ? " and remembered" : ""); }
  else { Serial.printf("TCP client %s refused\n", L->addr); L->drop_client(); }
}

}  // namespace MSTcp
