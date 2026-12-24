// MeshSonar Firmware (GPL-3.0). See MSInbox.h and MSInboxCore.h.
#include "MSInbox.h"
#include "MSInboxCore.h"
#include "../board/MSFsWriter.h"
#include <helpers/BaseSerialInterface.h>
#include "../ui/UITask.h"   // the_mesh
#include <Arduino.h>
#include <SPIFFS.h>
#include <esp_heap_caps.h>
#include <esp_system.h>
#include <string.h>

namespace MSInbox {

using namespace MSInboxCore;

static const int CAP = 256;                    // in PSRAM; MeshCore's own queue only has to hold what arrives between two pulls
static const char* PATH = "/inbox.bin";
static const uint32_t SAVE_AFTER_MS = 1500;    // a burst of messages is one write
static const uint32_t PULL_EVERY_MS = 10000;   // a safety pull: CHANNEL_DATA_RECV gives the UI no queue callback
static const uint8_t RESP_DEVICE_INFO = 13;

static Box box;
static Frame* store = nullptr;
static uint8_t* img = nullptr;
static bool ready = false;

struct Link { BaseSerialInterface* l; bool was_up; uint8_t ver; bool pass_pending; };
static Link links[MAX_LINKS];
static int nlinks = 0;

// tap pull state: the reply comes back inside the same MeshCore pass (handleCmdFrame answers synchronously)
static bool dq_done = false, dq_pending = false, pull_wanted = true, pull_pending = false;
static uint32_t pending_ms = 0, last_pull_ms = 0, dirty_ms = 0;
static uint32_t pulled = 0, saves = 0;

static Link* find(BaseSerialInterface* l) {
  for (int i = 0; i < nlinks; i++) if (links[i].l == l) return &links[i];
  return nullptr;
}

static void save_now() {
  if (!ready || !img) return;
  size_t n = box.serialize(img, Box::maxImage(CAP));
  if (n && MSFs::replace(PATH, img, n)) { box.clean(); saves++; }
}

void begin() {
  if (ready) return;
  store = (Frame*) heap_caps_calloc(CAP, sizeof(Frame), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  img = (uint8_t*) heap_caps_malloc(Box::maxImage(CAP), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!store || !img) { Serial.println("INBOX no memory: MeshCore's own queue is used"); return; }
  box.begin(store, CAP);
  box.pingSlot = [](uint8_t slot) { ChannelDetails d; return the_mesh.getChannel(slot, d) && strcasecmp(d.name, "#wardriving") == 0; };
  { char tmp[24]; snprintf(tmp, sizeof(tmp), "%s.tmp", PATH); if (!SPIFFS.exists(PATH) && SPIFFS.exists(tmp)) SPIFFS.rename(tmp, PATH); }
  File f = SPIFFS.exists(PATH) ? SPIFFS.open(PATH, FILE_READ) : File();
  if (f) {
    size_t n = f.read(img, Box::maxImage(CAP));
    f.close();
    if (!box.load(img, n)) Serial.println("INBOX file not readable, starting empty");
  }
  ready = true;
  Serial.printf("INBOX ready: %d waiting from before the restart\n", box.total());
  // every restart (Settings, the apps' reboot command, OTA, restore, console) runs this: a full inbox is ~45 KB and
  // SPIFFS can take a few seconds to write it, so wait for it (seen: 2 s was not enough for 249 messages)
  esp_register_shutdown_handler([]() { if (box.dirty()) save_now(); MSFs::drain(8000); });
}

void addLink(BaseSerialInterface* l) {
  if (!l || find(l) || nlinks >= MAX_LINKS) return;
  links[nlinks++] = { l, false, 3, false };
}

void loop() {
  if (!ready) return;
  uint32_t now = millis();
  for (int i = 0; i < nlinks; i++) {
    Link& k = links[i];
    bool up = k.l->isConnected();
    if (k.was_up && !up) {   // dropped: the message it had not confirmed goes back to the front
      int before = box.inFlight();
      box.linkLost(k.l);
      if (box.inFlight() < before) Serial.printf("INBOX link dropped before confirming: message kept (%d waiting)\n", box.total());
      k.ver = 3; k.pass_pending = false;
      dq_done = false;   // the next app may have said another version to MeshCore: say 3 again (tapTake)
    }
    k.was_up = up;
  }
  if (pending_ms && now - pending_ms > 2000) { dq_pending = pull_pending = false; pending_ms = 0; }   // never answered
  if (now - last_pull_ms > PULL_EVERY_MS) pull_wanted = true;
  if (box.dirty()) {
    if (!dirty_ms) dirty_ms = now | 1;
    if (now - dirty_ms >= SAVE_AFTER_MS) { save_now(); dirty_ms = 0; }
  }
}

size_t onCommand(BaseSerialInterface* l, const uint8_t* cmd, size_t len, uint8_t* reply) {
  if (!ready || !len) return 0;
  Link* k = find(l);
  if (!k) return 0;
  if (cmd[0] == CMD_DEVICE_QUERY && len >= 2) { k->ver = cmd[1]; return 0; }   // MeshCore answers it too
  if (cmd[0] != CMD_SYNC_NEXT_MESSAGE) return 0;
  int m = box.onSync(l, k->ver, reply);
  if (m > 0) { k->pass_pending = false; return (size_t)m; }
  k->pass_pending = true;   // empty here: MeshCore answers (NO_MORE, or a message that arrived since the last pull)
  return 0;
}

void onWrite(BaseSerialInterface* l, const uint8_t* f, size_t len, bool ok) {
  if (!ready || !len) return;
  Link* k = find(l);
  if (!k || !k->pass_pending || f[0] >= 0x80) return;   // pushes are not answers
  k->pass_pending = false;
  if (!isMessage(f[0])) return;
  box.onPassReply(l, f, (int)len);
  if (!ok) box.linkLost(l);
}

void writeFailed(BaseSerialInterface* l) { if (ready) box.linkLost(l); }

size_t tapTake(uint8_t* dest) {
  if (!ready || dq_pending || pull_pending) return 0;
  if (!dq_done) {   // MeshCore builds message frames in the version last asked for: ask for V3 (SNR included)
    bool app_up = false;
    for (int i = 0; i < nlinks; i++) if (links[i].l->isConnected()) app_up = true;
    if (!app_up) {   // never under a connected app: it chose its own version
      dest[0] = CMD_DEVICE_QUERY; dest[1] = 3;
      dq_pending = true; pending_ms = millis() | 1;
      return 2;
    }
  }
  if (!pull_wanted) return 0;
  dest[0] = CMD_SYNC_NEXT_MESSAGE;
  pull_pending = true; pending_ms = millis() | 1; last_pull_ms = millis();
  return 1;
}

bool tapFrame(const uint8_t* f, size_t len) {
  if (!len) return false;
  if (dq_pending && f[0] == RESP_DEVICE_INFO) { dq_pending = false; dq_done = true; pending_ms = 0; return true; }
  if (!pull_pending || f[0] >= 0x80) return false;
  pull_pending = false; pending_ms = 0;
  if (isMessage(f[0])) {
    if (box.push(f, (int)len)) pulled++;
    pull_wanted = true;          // there may be more: next pass
    return true;
  }
  if (f[0] == RESP_NO_MORE) { pull_wanted = false; return true; }
  return false;                  // something else (an error): not ours
}

void wake() { pull_wanted = true; }

int waiting() { return ready ? box.total() : 0; }

void describe(char* out, size_t n) {
  if (!ready) { snprintf(out, n, "INBOX off (no memory)"); return; }
  snprintf(out, n, "INBOX waiting=%d queued=%d in_flight=%d cap=%d pulled=%lu served=%lu confirmed=%lu requeued=%lu dropped=%lu dropped_pings=%lu saves=%lu links=%d",
           box.total(), box.queued(), box.inFlight(), CAP, (unsigned long)pulled, (unsigned long)box.served,
           (unsigned long)box.confirmed, (unsigned long)box.requeued, (unsigned long)box.dropped, (unsigned long)box.dropped_pings, (unsigned long)saves, nlinks);
}

int injectTest(int n) {
  if (!ready) return 0;
  static uint32_t serial_no = 0, run = 0;
  if (!run) run = esp_random() % 100000;   // a new run id after each restart: the apps drop repeats by text and time
  int ok = 0;
  for (int i = 0; i < n; i++) {
    uint8_t f[FRAME_CAP]; int o = 0;
    serial_no++;
    f[o++] = RESP_CONTACT_MSG_V3; f[o++] = 0; f[o++] = 0; f[o++] = 0;
    const uint8_t pre[6] = { 0xEE, 0xEE, 0xEE, 0xEE, 0xEE, 0xEE }; memcpy(f + o, pre, 6); o += 6;   // no real contact
    f[o++] = 0xFF; f[o++] = 0;   // direct, plain text
    uint32_t ts = 1765000000u + serial_no; memcpy(f + o, &ts, 4); o += 4;
    o += snprintf((char*)f + o, sizeof(f) - o, "inbox test %lu-%lu", (unsigned long)run, (unsigned long)serial_no);
    if (box.push(f, o)) ok++;
  }
  return ok;
}

void flush() { if (ready && box.dirty()) save_now(); }

}  // namespace MSInbox
