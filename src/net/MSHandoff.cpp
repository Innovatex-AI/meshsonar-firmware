// MeshSonar BLE hand-off: see MSHandoff.h and docs/handoff-protocol.md.
#include "MSHandoff.h"
#include "MSUplink.h"
#include "MSWifi.h"
#include <helpers/MultiSerialInterface.h>
#include <WiFi.h>

namespace MSWeb { void open(uint16_t minutes); bool isOpen(); bool running(); uint16_t minutesLeft(); }

namespace MSHandoff {

enum : uint8_t {
  CMD_BK_INFO = 0xE0, CMD_BK_GET = 0xE1, CMD_BK_ACK = 0xE2, CMD_WEB_OPEN = 0xE3,
  PUSH_BK_INFO_RESP = 0xE8, PUSH_BK_REC = 0xE9, PUSH_BK_DONE = 0xEA, PUSH_WEB_INFO = 0xEB,
};
static const size_t FRAME_MAX = 176, REC_HDR = 25, PART_MAX = FRAME_MAX - REC_HDR;   // 151 raw bytes per part
static const uint32_t PUSH_GAP_MS = 70;   // the stock BLE link sends one queued frame per 60 ms: leave its queue room

static inline void put16(uint8_t* p, uint16_t v) { p[0] = v; p[1] = v >> 8; }
static inline void put32(uint8_t* p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
static inline uint16_t get16(const uint8_t* p) { return p[0] | (p[1] << 8); }
static inline uint32_t get32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }

class Decorator : public BaseSerialInterface {
public:
  BaseSerialInterface* in = nullptr;

  void enable() override { in->enable(); }
  void disable() override { in->disable(); reset(); MSUplink::setPhoneLive(false); }
  bool isEnabled() const override { return in->isEnabled(); }
  bool isConnected() const override { return in->isConnected(); }
  void loop() override { in->loop(); }
  bool isWriteBusy() const override { return in->isWriteBusy(); }
  size_t writeFrame(const uint8_t src[], size_t len) override { return in->writeFrame(src, len); }

  size_t checkRecvFrame(uint8_t dest[]) override {
    size_t n = in->checkRecvFrame(dest);   // (the stock BLE link also sends its queued frames from here)
    if (n > 0 && dest[0] >= CMD_BK_INFO && dest[0] <= CMD_WEB_OPEN) { handle(dest, n); n = 0; }
    if (n > 0) return n;                   // a MeshCore command: it replies this round, we wait
    if (!in->isConnected()) { reset(); was_web = false; if (MSUplink::phoneLive()) MSUplink::setPhoneLive(false); return 0; }
    pump();
    return 0;
  }

private:
  enum State : uint8_t { IDLE, INFO, SEND } st = IDLE;
  uint8_t out[FRAME_MAX];
  size_t out_len = 0;           // a frame waiting for a free slot
  uint32_t last_push = 0;
  // BK_GET
  uint8_t want = 0, sent = 0;
  uint32_t last_sent = 0, get_from = 0;
  MSUplink::HandRec rec;
  bool have_rec = false;
  uint8_t part = 0, parts = 0;
  bool done_due = false;
  // web info pushes on change
  bool was_web = false, web_due = false, info_due = false;

  void reset() { st = IDLE; out_len = 0; have_rec = false; done_due = false; info_due = false; web_due = false; }

  bool try_push() {   // true when nothing waits
    if (!out_len) return true;
    if (millis() - last_push < PUSH_GAP_MS || in->isWriteBusy()) return false;
    if (in->writeFrame(out, out_len) != out_len) { last_push = millis(); return false; }   // queue full: retry later
    last_push = millis(); out_len = 0;
    return true;
  }

  void web_info() {
    bool on = MSWeb::running() && MSWifi::connected();
    uint32_t ip = on ? (uint32_t)WiFi.localIP() : 0;   // lwIP order: first octet in the low byte, as LE u32
    out[0] = PUSH_WEB_INFO; out[1] = on ? 1 : 0; put32(out + 2, ip); put16(out + 6, 80); put16(out + 8, MSWeb::minutesLeft());
    out_len = 10;
    was_web = on;
  }

  void handle(const uint8_t* f, size_t n) {
    switch (f[0]) {
      case CMD_BK_INFO:
        info_due = true;   // answered when no transfer is running (pump)
        MSUplink::setPhoneLive(MSUplink::shareMode() == MSUplink::SHARE_HANDOFF);
        break;
      case CMD_BK_GET: {
        if (n < 6) break;
        uint32_t from = get32(f + 1); get_from = from;
        want = f[5] ? f[5] : 16; sent = 0; last_sent = 0; have_rec = false; done_due = false;
        if (MSUplink::shareMode() == MSUplink::SHARE_OFF) { done_due = true; st = SEND; break; }   // sharing off: nothing goes out
        MSUplink::flushNow();
        MSUplink::handoffBegin(from);
        st = SEND;
        break;
      }
      case CMD_BK_ACK: {
        if (n < 2) break;
        uint8_t k = f[1];
        uint32_t cleared = 0;
        for (int i = 0; i < k && 2 + (size_t)i * 8 + 8 <= n; i++) cleared += MSUplink::handoffAck(get32(f + 2 + i * 8), get32(f + 6 + i * 8));
        Serial.printf("HANDOFF ack %u range(s), %lu cleared, %lu left\n", k, (unsigned long)cleared, (unsigned long)MSUplink::pendingCount());
        break;
      }
      case CMD_WEB_OPEN: {
        uint16_t m = n >= 3 ? get16(f + 1) : 10;
        MSWeb::open(m);
        web_due = true;
        break;
      }
    }
  }

  void info_resp(uint32_t oldest_ts) {
    out[0] = PUSH_BK_INFO_RESP;
    put32(out + 1, MSUplink::pendingCount()); put32(out + 5, oldest_ts);
    put32(out + 9, MSUplink::pendingFirst()); put32(out + 13, MSUplink::pendingLast());
    uint8_t m = MSUplink::shareMode();   // bitmask: 0x01 radio uploads over its own Wi-Fi, 0x02 hand off to the phone
    out[17] = m == MSUplink::SHARE_HANDOFF ? 0x03 : m == MSUplink::SHARE_LIVE ? 0x01 : 0x00;
    out_len = 18;
  }

  void pump() {
    if (!try_push()) return;
    if (!have_rec) {   // between records: web server state (asked for, or it came up / went down)
      bool on = MSWeb::running() && MSWifi::connected();
      if (web_due || on != was_web) { web_due = false; web_info(); return; }
    }
    if (st == IDLE && info_due) {
      info_due = false;
      MSUplink::flushNow();
      MSUplink::handoffBegin(MSUplink::pendingFirst());
      st = INFO;
    }
    if (st == INFO) {
      int r = MSUplink::handoffNext(rec, 40);
      if (r == 0) return;
      info_resp(r == 1 ? rec.ts : 0);
      st = IDLE;
      return;
    }
    if (st == SEND) {
      if (!have_rec && !done_due) {
        if (sent >= want) done_due = true;
        else {
          int r = MSUplink::handoffNext(rec, 40);
          if (r == 0) return;
          if (r < 0) done_due = true;
          else { have_rec = true; part = 0; parts = rec.len ? (uint8_t)((rec.len + PART_MAX - 1) / PART_MAX) : 1; }
        }
      }
      if (have_rec) {
        size_t off = (size_t)part * PART_MAX, take = rec.len > off ? rec.len - off : 0;
        if (take > PART_MAX) take = PART_MAX;
        out[0] = PUSH_BK_REC; put32(out + 1, rec.seq); put32(out + 5, rec.ts); put16(out + 9, rec.ms);
        put32(out + 11, (uint32_t)rec.lat); put32(out + 15, (uint32_t)rec.lon);
        out[19] = (uint8_t)rec.snr4; out[20] = (uint8_t)rec.rssi; out[21] = rec.kind; out[22] = part; out[23] = parts; out[24] = rec.len;
        if (take) memcpy(out + REC_HDR, rec.raw + off, take);
        out_len = REC_HDR + take;
        if (++part >= parts) { have_rec = false; sent++; last_sent = rec.seq; }
        return;
      }
      if (done_due) {
        out[0] = PUSH_BK_DONE; put32(out + 1, last_sent); put32(out + 5, MSUplink::pendingAfter(last_sent ? last_sent : (get_from ? get_from - 1 : 0)));
        out_len = 9; done_due = false; st = IDLE;
      }
    }
  }
};

static Decorator deco;

void begin(MultiSerialInterface* mux, BaseSerialInterface* ble) {
  if (!mux || !ble || deco.in) return;
  deco.in = ble;
  if (!mux->removeInterface(ble)) { deco.in = nullptr; return; }
  mux->addInterface(InterfaceType::Bluetooth, &deco);
  Serial.println("HANDOFF ready on the Bluetooth link");
}

}  // namespace MSHandoff
