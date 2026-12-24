// MeshSonar Firmware (GPL-3.0). See MSMsgSync.h.
#include "MSMsgSync.h"
#include "MSMsgSyncCore.h"
#include "../ui/UITask.h"
#include "../ui/MSUI.h"
#include <Arduino.h>
#include <esp_heap_caps.h>
#include <string.h>

namespace MSMsgSync {

using namespace MSMsgSyncCore;

static const uint8_t CMD_SEND_TXT = 2, CMD_SEND_CHANNEL_TXT = 3, CMD_SET_TIME = 6, CMD_SYNC_NEXT = 10;
static const uint8_t RESP_OK = 0, RESP_SENT = 6, RESP_NO_MORE = 10, PUSH_SEND_CONFIRMED = 0x82;
static const int MAX_LINKS = 3, LATE_MAX = 32, ACKS = 4;

static UITask* T = nullptr;

class RingBook : public Book {
public:
  int count() override { return T ? T->messageCount() : 0; }
  uint32_t idAt(int i) override { const MSMessage* m = T->message(i); return m ? m->id : 0; }
  bool get(int i, Rec& r) override { return T->historyRec(T->message(i), r); }
  uint32_t storeId() override { return T->storeId(); }
};
static RingBook book;

static void* psram_alloc(size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }

struct Link {
  BaseSerialInterface* l = nullptr;
  const char* name = "app";
  Session s;
  Stage put{psram_alloc, heap_caps_free};   // the phone's messages, until it asks for the merge
  PutAck ack[ACKS]; int nack = 0;           // answers to MSG_PUT_CTL
  bool setting_time = false;                // SET_DEVICE_TIME passed on
  // since the radio started, for the console
  uint32_t get_from = 0, get_ms = 0, recs = 0, pages = 0, last_added = 0;
  uint8_t cmd[176]; size_t cmd_len = 0;   // a send waiting for MeshCore's answer (it comes in the same pass)
  bool syncing = false;                   // SYNC_NEXT_MESSAGE passed on: NO_MORE ends the app's message sync
  int late = -1;                          // the next late confirmation to push, -1 none
};
static Link links[MAX_LINKS];

struct Late { uint32_t ack, trip; };
static Late late_q[LATE_MAX];
static int late_n = 0;

static Link* find(BaseSerialInterface* l, bool make) {
  for (auto& k : links) if (k.l == l) return &k;
  if (make) for (auto& k : links) if (!k.l) { k.l = l; return &k; }
  return nullptr;
}
static uint32_t get32(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return v; }

void begin(UITask* t) { T = t; }
void addLink(BaseSerialInterface* l, const char* name) { if (Link* k = find(l, true)) k->name = name; }

static void put_ctl(Link* k, uint8_t op) {
  PutAck a = {};
  a.op = op; a.room = (uint16_t)T->messageRoom();
  int added = 0;
  a.staged = (uint16_t)(op == PUT_BEGIN ? 0 : k->put.count());
  if (op == PUT_BEGIN) { k->put.clear(); a.ok = true; }
  else if (op == PUT_CHECK) a.ok = !k->put.noMemory();
  else if (op == PUT_MERGE) {
    a.ok = T->mergeStaged(k->put, added, k->l);
    k->last_added = added;
  }
  a.added = (uint16_t)added;
  if (op == PUT_MERGE && a.ok) k->put.clear();   // not possible now: kept, the app asks again
  a.store_id = T->storeId();
  a.newest_id = T->messageCount() ? T->message(T->messageCount() - 1)->id : 0;
  if (k->nack == ACKS) { memmove(k->ack, k->ack + 1, sizeof(PutAck) * (ACKS - 1)); k->nack--; }
  k->ack[k->nack++] = a;
}

bool onCommand(BaseSerialInterface* l, const uint8_t* c, size_t n) {
  if (!T || !n) return false;
  Link* k = find(l, true);
  if (!k) return false;
  if (c[0] == CMD_GET) {
    if (n >= 5) { k->get_from = get32(c + 1); k->get_ms = millis() | 1; k->s.get(k->get_from, n >= 6 ? c[5] : 0); }
    return true;
  }
  if (c[0] == CMD_READ) {
    if (n >= 12) T->markReadUpTo(c[1], c + 2, get32(c + 8), l);
    return true;
  }
  if (c[0] == CMD_PUT) { k->put.put(c, n); return true; }
  if (c[0] == CMD_PUT_CTL) { if (n >= 2) put_ctl(k, c[1]); return true; }
  k->cmd_len = 0; k->syncing = c[0] == CMD_SYNC_NEXT; k->setting_time = c[0] == CMD_SET_TIME;
  // plain text only: commands to repeaters are not chat
  if (((c[0] == CMD_SEND_TXT && n > 13) || (c[0] == CMD_SEND_CHANNEL_TXT && n > 7)) && c[1] == 0 && n < sizeof(k->cmd)) {
    memcpy(k->cmd, c, n); k->cmd[n] = 0; k->cmd_len = n;
  }
  return false;
}

void onWrite(BaseSerialInterface* l, const uint8_t* f, size_t n) {
  if (!T || !n || f[0] >= 0x80) return;   // pushes are not answers
  Link* k = find(l, false);
  if (!k) return;
  if (k->setting_time) { k->setting_time = false; if (f[0] == RESP_OK) MSUI::clockSetByApp(); return; }
  if (k->syncing) { k->syncing = false; if (f[0] == RESP_NO_MORE && late_n && k->late < 0) k->late = 0; return; }
  if (!k->cmd_len) return;
  const uint8_t* c = k->cmd;
  k->cmd_len = 0;
  if (c[0] == CMD_SEND_TXT && f[0] == RESP_SENT && n >= 10)
    T->appSentDM(c + 7, get32(c + 3), c[2], (const char*)c + 13, f[1] != 0, get32(f + 2), get32(f + 6));
  else if (c[0] == CMD_SEND_CHANNEL_TXT && f[0] == RESP_OK)
    T->appSentChannel(c[2], get32(c + 3), (const char*)c + 7);
}

size_t next(BaseSerialInterface* l, uint8_t* out) {
  if (!T) return 0;
  Link* k = find(l, false);
  if (!k) return 0;
  if (k->nack) {
    size_t len = putAckFrame(k->ack[0], out);
    memmove(k->ack, k->ack + 1, sizeof(PutAck) * --k->nack);
    return len;
  }
  if (k->late >= 0) {
    if (k->late < late_n) {
      const Late& a = late_q[k->late++];
      out[0] = PUSH_SEND_CONFIRMED; memcpy(out + 1, &a.ack, 4); memcpy(out + 5, &a.trip, 4);
      return 9;
    }
    k->late = -1; late_n = 0;
  }
  size_t len = k->s.next(book, out, millis());
  if (len && out[0] == PUSH_REC && out[24] + 1 == out[25]) k->recs++;
  if (len && out[0] == PUSH_DONE) k->pages++;
  return len;
}

void linkLost(BaseSerialInterface* l) {
  Link* k = find(l, false);
  if (!k) return;
  k->s.reset(); k->cmd_len = 0; k->syncing = k->setting_time = false; k->late = -1;
  k->put.clear(); k->nack = 0;
}

void changed(uint32_t id, const void* except) {
  for (auto& k : links) if (k.l && k.l != except) k.s.changed(id, millis());
}

void lateAck(uint32_t ack, uint32_t trip) {
  if (late_n == LATE_MAX) { memmove(late_q, late_q + 1, sizeof(Late) * (LATE_MAX - 1)); late_n--; }
  late_q[late_n++] = { ack, trip };
}

void print() {
  int n = 0;
  for (auto& k : links) {
    if (!k.l) continue;
    char ago[24] = "never";
    if (k.get_ms) snprintf(ago, sizeof(ago), "%lu s ago", (unsigned long)((millis() - k.get_ms) / 1000));
    Serial.printf("MSGSYNC %s: history asked %s, last from id %lu, records sent %lu, pages answered %lu, last MSG_GET %s, staged %d, last merge added %lu\n",
                  k.name, k.s.asked() ? "yes" : "no", (unsigned long)k.get_from, (unsigned long)k.recs, (unsigned long)k.pages, ago,
                  k.put.count(), (unsigned long)k.last_added);
    n++;
  }
  if (!n) Serial.println("MSGSYNC no app link");
}

}  // namespace MSMsgSync
