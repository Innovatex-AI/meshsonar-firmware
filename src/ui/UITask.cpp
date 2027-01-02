#include <esp_task_wdt.h>
#include "MSCardLog.h"
#include "MSFsWriter.h"
#include "MSBoard.h"
#include <Preferences.h>
#include "UITask.h"
#include "MSUI.h"
#ifdef MS_TDECK_UI
struct MSMessage;
namespace MSUI {   // MSUIPeople.cpp
const char* person_name(const uint8_t* key6, const char* real); const char* sender_shown(const char* real);
bool msg_blocked(const MSMessage* m); void heard_add(const ContactInfo& c, uint8_t path_len);
}
#endif
#include "MSConsole.h"
#include "MSUplink.h"
#include "MSHandoff.h"
#include "MSRetry.h"
#include "MSUtf8.h"
#include "MSReact.h"
#include "MSCmd.h"
#include "MSScopes.h"
#include "MSTcp.h"
#include "MSInbox.h"
#include "MSInboxCore.h"
#include "MSMsgSync.h"
#include "MSMsgSyncCore.h"
#include "MSSd.h"
#include "MSDrive.h"
#ifdef BLE_PIN_CODE
#include "MSBleNimble.h"   // NimBLE companion link; MeshCore main.cpp's SerialBLEInterface maps to it (src/board/ble_shim)
#endif
#include <helpers/TxtDataHelpers.h>
#include <helpers/AdvertDataHelpers.h>
#include <SPIFFS.h>
#include <Preferences.h>
#include <target.h>
#include <esp_heap_caps.h>
#include <Utils.h>

// Internal RAM: this ESP-IDF build (CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL 4096) puts every plain malloc() under 4 KB in
// internal RAM, so with Bluetooth and Wi-Fi up it was full of small blocks (14 KB free, largest 7.6 KB) and every TLS
// task (update check, drive upload, map tiles, MeshSonar summary) failed to start. Lowering the threshold to 256 bytes,
// before setup() runs, sends those allocations to PSRAM. Buffers that must be internal (DMA, ISR) are allocated with
// explicit caps by their drivers and are not affected.
#include <esp_heap_caps.h>
// TLS (mbedTLS) allocates its record buffers and handshake state with heap_caps_calloc(INTERNAL) in this framework
// build (CONFIG_MBEDTLS_INTERNAL_MEM_ALLOC): ~40 KB a connection. With "Share live" holding one connection open, the
// V4 (2 MB PSRAM) had no internal RAM left for a second one (update check, driver key, drive upload). Blocks of 256 bytes
// and up now go to PSRAM (falling back to internal RAM), the way ESP-IDF's CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC does.
#include <mbedtls/platform.h>

// "12|...": the answer to a command an app sent, with the app's own tag in front (MeshCore copies it back)
static bool appTagged(const char* t) { return t[0] && t[1] && t[2] == '|'; }
static void* tls_calloc(size_t n, size_t size) {
  size_t b = n * size;
  void* p = b >= 256 ? heap_caps_calloc(n, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) : nullptr;
  return p ? p : heap_caps_calloc(n, size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}
static void tls_free(void* p) { heap_caps_free(p); }
static struct ExtmemThreshold {
  ExtmemThreshold() { heap_caps_malloc_extmem_enable(256); mbedtls_platform_set_calloc_free(tls_calloc, tls_free); }
} s_extmem_threshold;

static UITask* s_self = nullptr;
static void raw_rx_hook(const uint8_t* raw, size_t len, int8_t snr4) { if (s_self) s_self->onRawRx(raw, len, snr4); }

#ifdef BLE_PIN_CODE
extern MSBleNimble bluetooth_interface;
#endif
extern MyMesh the_mesh;

#ifndef CTL_TYPE_NODE_DISCOVER_REQ
  #define CTL_TYPE_NODE_DISCOVER_REQ  0x80
  #define CTL_TYPE_NODE_DISCOVER_RESP 0x90
#endif

#define MS_MAX_MESSAGES 300
#define MS_CHAT_KEEP MSMsgSyncCore::CHAT_KEEP   // chats (DMs, rooms, commands, notes) may keep up to this many of the 300 when channels are busy
static const char* MSG_PATH = "/msgs.bin";
static const char* READ_PATH = "/msread.bin";
static const size_t MSG_FILE_MAX = 420 * 1024;

// ------------------------------------------------------------------ message details (MSMsgX)
#define MSX_N 96
static const char* MSX_PATH = "/msgx.bin";
const MSMsgX* UITask::msgX(uint32_t id) const {
  if (!_x || !id) return nullptr;
  for (int i = 0; i < MSX_N; i++) if (_x[i].id == id) return &_x[i];
  return nullptr;
}
MSMsgX* UITask::xFor(uint32_t id) {
  if (!_x || !id) return nullptr;
  for (int i = 0; i < MSX_N; i++) if (_x[i].id == id) return &_x[i];
  MSMsgX* x = &_x[_x_head]; _x_head = (_x_head + 1) % MSX_N;
  memset(x, 0, sizeof(*x)); x->id = id; x->path_len = 0xFF;
  return x;
}
void UITask::xLoad() {
  if (!_x) return;
  { char tmp[32]; snprintf(tmp, sizeof(tmp), "%s.tmp", MSX_PATH);   // a background replace cut short by a power loss
    if (!SPIFFS.exists(MSX_PATH) && SPIFFS.exists(tmp)) SPIFFS.rename(tmp, MSX_PATH); }
  File f = SPIFFS.open(MSX_PATH, "r");
  if (!f) return;
  if (f.size() == (size_t)(4 + MSX_N * sizeof(MSMsgX))) {
    uint32_t head = 0; f.read((uint8_t*)&head, 4); _x_head = head % MSX_N;
    f.read((uint8_t*)_x, MSX_N * sizeof(MSMsgX));
  }
  f.close();
}
void UITask::xSaveIfDue() {
  if (!_x || !_x_dirty_ms || millis() - _x_dirty_ms < 5000) return;
  _x_dirty_ms = 0;
  // written by the background writer (MSFsWriter): a 1-2 s SPIFFS stall here froze the screen and the mesh
  size_t n = 4 + MSX_N * sizeof(MSMsgX);
  uint8_t* b = (uint8_t*) heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!b) { _x_dirty_ms = millis(); return; }
  uint32_t head = _x_head; memcpy(b, &head, 4); memcpy(b + 4, _x, MSX_N * sizeof(MSMsgX));
  if (!MSFs::replace(MSX_PATH, b, n)) _x_dirty_ms = millis();   // queue full: try again in 5 s
  heap_caps_free(b);
}

// ------------------------------------------------------------------ every path of a message (MSPathCore)
static const char* MSP_PATH = "/msgp.bin";
static const size_t MSP_MAX = 16 * 1024;
void UITask::pLoad() {
  _p.recs = (MSPathCore::Rec*) heap_caps_calloc(MSPathCore::KEEP + MSPathCore::WAIT, sizeof(MSPathCore::Rec), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!_p.recs) return;
  { char tmp[32]; snprintf(tmp, sizeof(tmp), "%s.tmp", MSP_PATH); if (!SPIFFS.exists(MSP_PATH) && SPIFFS.exists(tmp)) SPIFFS.rename(tmp, MSP_PATH); }
  File f = SPIFFS.open(MSP_PATH, "r");
  if (!f) return;
  size_t n = f.size();
  uint8_t* b = n && n <= MSP_MAX ? (uint8_t*) heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) : nullptr;
  if (b) { if (f.read(b, n) == (int)n) _p.load(b, n); heap_caps_free(b); }
  f.close();
}
void UITask::pSaveIfDue(bool now) {   // the copies of one message come within seconds: saved once, when they have all come
  if (!_p.recs || !_p_dirty_ms || (!now && millis() - _p_dirty_ms < 20000)) return;
  uint8_t* b = (uint8_t*) heap_caps_malloc(MSP_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!b) { _p_dirty_ms = millis() | 1; return; }
  size_t n = _p.save(b, MSP_MAX);
  _p_dirty_ms = n && !MSFs::replace(MSP_PATH, b, n) ? millis() | 1 : 0;
  heap_caps_free(b);
}
// One more packet heard. A flood carries the repeaters it came through; a direct packet carries the ones still ahead.
void UITask::pathHeard(const mesh::Packet& pk, int8_t snr4) {
  uint8_t type = pk.getPayloadType();
  if (!_p.recs || !pk.isRouteFlood()) return;
  if (type != PAYLOAD_TYPE_GRP_TXT && !(type == PAYLOAD_TYPE_TXT_MSG && pk.payload_len && pk.payload[0] == the_mesh.self_id.pub_key[0])) return;
  uint8_t h[MAX_HASH_SIZE]; pk.calculatePacketHash(h);
  MSPathCore::Rec* r = _p.byHash(h);
  if (!r) r = _p.wait(h, millis());
  MSPathCore::add(*r, pk.path_len, pk.path, snr4, MSUplink::lastRawRssi(), millis());
  if (r->id) _p_dirty_ms = millis() | 1;
}
// a repeater passing on what this radio sent
void UITask::pathOwn(const MSMessage* m, const mesh::Packet& pk, int8_t snr4) {
  uint8_t h[MAX_HASH_SIZE]; pk.calculatePacketHash(h);
  MSPathCore::Rec* r = _p.make(m->id, h, m->sent_ms);
  if (r && pk.getPathHashCount()) { MSPathCore::add(*r, pk.path_len, pk.path, snr4, MSUplink::lastRawRssi(), millis()); _p_dirty_ms = millis() | 1; }
}
void UITask::pathClaim(uint32_t id, mesh::Packet* pk) {
  if (!pk || !pk->isRouteFlood()) return;
  uint8_t h[MAX_HASH_SIZE]; pk->calculatePacketHash(h);
  if (_p.claim(h, id)) _p_dirty_ms = millis() | 1;
}

static void x_from_packet(MSMsgX* x, mesh::Packet* pkt) {
  if (!x || !pkt) return;
  x->route = pkt->isRouteDirect() ? 2 : 1;
  uint8_t bl = pkt->getPathByteLen();
  if (bl <= sizeof(x->path)) { x->path_len = pkt->path_len; memcpy(x->path, pkt->path, bl); }
  x->rssi = (int8_t)radio_driver.getLastRSSI();
  x->len = (uint8_t)(pkt->payload_len + 2 + bl);
}

// ------------------------------------------------------------------ start-up
void UITask::begin(DisplayDriver* display, SensorManager* sensors, NodePrefs* node_prefs, MultiSerialInterface* serial,
                   void* /*mesh: the_mesh global is used*/, uint32_t /*ble_pin*/, const char* /*fw_version*/,
                   const char* /*fw_build_date*/) {
  _interfaceManager = serial;
  MSBoard::begin();   // board facts, FEM type, restart record (before anything that can crash)
  MSFs::begin();      // flash writes off the main loop
  // Main-loop watchdog: if the loop (UI, mesh, drive) ever stops for 20 s the radio restarts by itself and Device info
  // shows "task watchdog" with the page it was on, instead of hanging until someone presses reset. 20 s, not the 5 s
  // default: the heaviest normal work in the loop (message store compaction, Bluetooth file writes) takes a few seconds.
  esp_task_wdt_init(20, true);
  enableLoopWDT();
  // USB serial (HWCDC) keeps the framework's 100 ms write timeout: it is bounded (a write never waits longer for a
  // computer that stops reading). 10 ms was tried and makes HWCDC drop data whenever the computer pauses for >10 ms.
  // Large output (screenshots) goes through MSUI shot_write, which gives up after 2 s without progress.
  _recent = (AdvertPath*) calloc(RECENT_N, sizeof(AdvertPath));
  // malloc() of 1 KB and up prefers PSRAM (the default threshold is 4 KB); internal RAM is kept for Wi-Fi, Bluetooth and DMA
  heap_caps_malloc_extmem_enable(128);
  s_self = this;
  MSUplink::setRawHook(raw_rx_hook);
  _display = display;
  _sensors = sensors;
  _prefs = node_prefs;
  _msgs = (MSMessage*) heap_caps_calloc(MS_MAX_MESSAGES, sizeof(MSMessage), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (_msgs == nullptr) _msgs = (MSMessage*) calloc(MS_MAX_MESSAGES, sizeof(MSMessage));
  _reads = (ReadMark*) heap_caps_calloc(64, sizeof(ReadMark), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  _x = (MSMsgX*) heap_caps_calloc(MSX_N, sizeof(MSMsgX), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  xLoad();
  pLoad();
  MSUplink::setTapForced(true, 3);   // the other copies of a message are heard also with "Log packets" off; nothing is logged for it
  _disc = (Discovered*) heap_caps_calloc(24, sizeof(Discovered), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);


  loadStore();
  loadReads();
  MSMsgSync::begin(this);   // before the app links start

  MSSd::begin();   // optional card (Kit V2); before the UI so the map can open a pack stored on it
  MSUI::begin(this, (MSDisplay*) display);
  MSConsole::begin(this);
  MSUplink::begin(_interfaceManager);
  MSTcp::begin(_interfaceManager);
#ifdef BLE_PIN_CODE
  MSHandoff::begin(_interfaceManager, &bluetooth_interface);   // BLE hand-off decorator (docs/handoff-protocol.md)
#endif
  MSInbox::begin();       // after MSTcp and MSHandoff registered their links; SPIFFS is mounted by now
  MSDrive::begin(this);   // after MSUplink: the drive listens to raw packets through its tap
  { Preferences p; if (p.begin("msui", true)) { if (p.getBool("bleoff", false)) disableBluetooth(); p.end(); } }   // turned off by the user: stays off
}

void UITask::setBle(bool on) {
  if (on) enableBluetooth(); else disableBluetooth();
  Preferences p;
  if (p.begin("msui", false)) { p.putBool("bleoff", !on); p.end(); }
}

#ifdef BLE_PIN_CODE
bool UITask::appConnected() const { return bluetooth_interface.isConnected() || MSTcp::clientConnected(); }
#else
bool UITask::appConnected() const { return MSTcp::clientConnected(); }
#endif

// ------------------------------------------------------------------ message ring + persistence
const MSMessage* UITask::message(int i) const {
  if (i < 0 || i >= _msg_count) return nullptr;
  int start = (_msg_head - _msg_count + MS_MAX_MESSAGES) % MS_MAX_MESSAGES;
  return &_msgs[(start + i) % MS_MAX_MESSAGES];
}

// The ring is shared by chats and channels. Before 2.3 a busy Public channel pushed DMs out of it. Now, when the ring
// is full and its oldest entry is a chat line, the oldest deleted or channel message goes instead (the older entries
// move up one), as long as chats hold fewer than MS_CHAT_KEEP. Used for new messages and when loading the saved file.
MSMessage* UITask::ringTake() {
  if (_msg_count == MS_MAX_MESSAGES) {
    const MSMessage* o = message(0);
    if (!(o->flags & 1) && convKindOf(o->kind) == 0) {
      int chats = 0, victim = -1;
      for (int i = 0; i < _msg_count; i++) {
        const MSMessage* x = message(i);
        if (!(x->flags & 1) && convKindOf(x->kind) == 0) chats++; else if (victim < 0) victim = i;
      }
      if (victim > 0 && chats < MS_CHAT_KEEP)
        for (int k = victim; k > 0; k--) *(MSMessage*) message(k) = *message(k - 1);
    }
  }
  MSMessage* m = &_msgs[_msg_head];
  _msg_head = (_msg_head + 1) % MS_MAX_MESSAGES;
  if (_msg_count < MS_MAX_MESSAGES) _msg_count++;
  return m;
}

MSMessage* UITask::pushMessage() {
  MSMessage* m = ringTake();
  memset(m, 0, sizeof(*m));
  m->id = _next_id++;
  _seq++;
  return m;
}

MSMessage* UITask::findById(uint32_t id) {
  id = idNow(id);
  for (int i = _msg_count - 1; i >= 0; i--) { MSMessage* m = (MSMessage*) message(i); if (m->id == id) return m; }
  return nullptr;
}

// Message store writes go through the background writer (MSFsWriter, in order): appends, update records and the
// compaction (the whole ring as one fresh file) never stall the main loop. The file size is tracked here, from
// loadStore on.
static int32_t s_msg_file = 0;
void UITask::persistAdd(const MSMessage& m) {
  MSMsgSync::changed(m.id);
#ifdef MS_TDECK_UI
  MSCardLog::message(m);
#endif
  if ((size_t)s_msg_file > MSG_FILE_MAX) { rewriteStore(); return; }   // m is in the ring
  uint8_t rec[1 + sizeof(MSMessage)];
  rec[0] = 'M'; memcpy(rec + 1, &m, sizeof(MSMessage));
  if (MSFs::append(MSG_PATH, rec, sizeof(rec))) s_msg_file += sizeof(rec);
}

// The ring (newest MS_MAX_MESSAGES) as one fresh file: when the file has grown long, and when something changed that an
// update record does not carry (times).
void UITask::rewriteStore() {
  size_t n = (size_t)_msg_count * (1 + sizeof(MSMessage));
  uint8_t* b = (uint8_t*) heap_caps_malloc(n ? n : 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  _rewrite_due_ms = millis() | 1;   // no memory or a full queue: storeCheck tries again
  if (!b) return;
  size_t o = 0;
  for (int i = 0; i < _msg_count; i++) { b[o++] = 'M'; memcpy(b + o, message(i), sizeof(MSMessage)); o += sizeof(MSMessage); }
  if (MSFs::replace(MSG_PATH, b, o)) { s_msg_file = (int32_t)o; _rewrite_due_ms = 0; _file_first = _msg_count ? message(0)->id : 0; }
  heap_caps_free(b);
}

// After a merge the file has new ids, and the store id kept in NVS must never be ahead of it: a phone that knows the new
// one would take the old ids for messages it has. So it is saved once the new file is really there. A power cut before
// that leaves the old store id, which the phone that merged does not know (it reads everything again) and any other phone
// reads on from (all new ids are higher than the old ones).
void UITask::storeCheck() {
  if (_rewrite_due_ms) { if (millis() - _rewrite_due_ms > 5000) rewriteStore(); return; }
  if (!_store_id_due_ms || millis() - _store_id_due_ms < 2000 || MSFs::pending()) return;
  _store_id_due_ms = millis() | 1;
  uint32_t first = 0;
  File f = SPIFFS.open(MSG_PATH, FILE_READ);
  if (f) { if (f.read() != 'M' || f.read((uint8_t*)&first, 4) != 4) first = 0; f.close(); }
  if (first == _file_first) {
    Preferences p;
    if (p.begin("msui", false)) { p.putUInt("msgstore", _store_id); p.end(); }
    _store_id_due_ms = 0;
  } else if (_store_tries < 5) { _store_tries++; rewriteStore(); }   // the file system had no room, for example
  else _store_id_due_ms = 0;   // the old file stays, with its old store id
}

void UITask::persistUpdate(const MSMessage& m) {
  MSMsgSync::changed(m.id);
  uint8_t u[16];
  u[0] = 'U';
  memcpy(u + 1, &m.id, 4);
  u[5] = m.status; u[6] = m.attempt; u[7] = m.flags;
  memcpy(u + 8, &m.timeout_ms, 4);
  memcpy(u + 12, &m.ack, 4);
  if (MSFs::append(MSG_PATH, u, 16)) s_msg_file += 16;
}

// The time now, for judging how old a message is, or 0 when the radio lost power (it cannot know for how long).
// MeshCore's clock starts from a copy in RTC memory, which survives any restart but not a power loss; that copy is from
// when the clock was last set, and the time saved every minute (MSUISettings clock_watch) is newer.
static uint32_t clock_after_restart() {
  const uint32_t T2025 = 1735689600UL;
  uint32_t t = rtc_clock.getCurrentTime(), saved = 0;
  if (t < T2025) return 0;
  Preferences p;
  if (p.begin("msui", true)) { saved = p.getUInt("clkt", 0); p.end(); }
  return saved > t ? saved : t;
}

void UITask::loadStore() {
  // A compaction writes /msgs.tmp, removes the store, then renames: a power cut between the last two steps leaves only
  // the complete .tmp. Finish the rename so the history is not lost.
  if (!SPIFFS.exists(MSG_PATH) && SPIFFS.exists("/msgs.tmp")) SPIFFS.rename("/msgs.tmp", MSG_PATH);
  { char tmp[32]; snprintf(tmp, sizeof(tmp), "%s.tmp", MSG_PATH); if (!SPIFFS.exists(MSG_PATH) && SPIFFS.exists(tmp)) SPIFFS.rename(tmp, MSG_PATH); }
  // The history's number for the phone app: made with the file, a new one whenever the message ids start again.
  Preferences p;
  if (p.begin("msui", true)) { _store_id = p.getUInt("msgstore", 0); p.end(); }
  auto new_store = [&]() {
    do { _store_id = esp_random(); } while (_store_id == 0);
    if (p.begin("msui", false)) { p.putUInt("msgstore", _store_id); p.end(); }
  };
  File f = SPIFFS.open(MSG_PATH, FILE_READ);
  s_msg_file = f ? (int32_t)f.size() : 0;
  if (s_msg_file == 0) { if (f) f.close(); new_store(); return; }
  MSMessage tmp;
  uint32_t max_id = 0;
  bool damaged = false;
  while (f.available()) {
    int t = f.read();
    if (t == 'M') {
      if (f.read((uint8_t*)&tmp, sizeof(tmp)) != sizeof(tmp)) { damaged = true; break; }
      *ringTake() = tmp;
      if (tmp.id > max_id) max_id = tmp.id;
    } else if (t == 'U') {
      uint8_t u[15];
      if (f.read(u, 15) != 15) { damaged = true; break; }
      uint32_t id; memcpy(&id, u, 4);
      MSMessage* m = findById(id);
      if (m) { m->status = u[4]; m->attempt = u[5]; m->flags = u[6]; memcpy(&m->timeout_ms, u + 7, 4); memcpy(&m->ack, u + 11, 4);
             if (m->kind == MK_CH_OUT && m->status == MS_HEARD) m->hops = (uint8_t)m->timeout_ms; }   // channel sends keep the repeat count there
    } else { damaged = true; break; }   // unknown byte: the tail is damaged, keep what was read
  }
  f.close();
  // a power cut can lose the last records: skip some ids, so a phone that has them does not take a new message for an old one
  _next_id = max_id + 17;
  _boot_id = _next_id;
  if (damaged || !_store_id) new_store();
  if (damaged) { Serial.println("MSGS damaged tail dropped"); rewriteStore(); }   // or everything added after it is lost at the next start
  // What was still out when the radio stopped: a direct message goes on with the tries it has left (MSRetry::resumes),
  // after one more wait for its confirmation. A repeater command ends here (a repeat could
  // run twice), and so does a message sent from the phone: the phone does its retries (MSF_VIA_APP).
  uint32_t t = clock_after_restart();
  for (int i = 0; i < _msg_count; i++) {
    MSMessage* m = (MSMessage*) message(i);
    if (m->kind == MK_CLI_IN && appTagged(m->text)) m->flags |= MSF_DELETED;   // stored by versions before 2.4.4
    if (m->kind != MK_DM_OUT && m->kind != MK_CLI_OUT) continue;
    bool out = m->status == MS_SENT_FLOOD || m->status == MS_SENT_DIRECT;
    if (out && m->kind == MK_DM_OUT && !(m->flags & MSF_VIA_APP) && MSRetry::resumes(t, m->ts, m->timeout_ms)) m->sent_ms = millis();
    else if (out || m->status == MS_SENDING) m->status = MS_FAILED;
  }
}

// ------------------------------------------------------------------ conversations and read markers
uint8_t UITask::convKindOf(uint8_t k) {
  // 0 = a chat with a person or room, 1 = a channel, 2 = a node's command line (commands, answers, ping results): never in Chats
  switch (k) { case MK_CH_IN: case MK_CH_OUT: return 1; case MK_DM_IN: case MK_DM_OUT: case MK_ROOM_IN: return 0; case MK_CLI_IN: case MK_CLI_OUT: case MK_NOTE: return 2; default: return 255; }
}

// Tag = first 5 bytes of SHA-256 over the channel secret (never the secret itself: the store is a plain file). Cached
// per slot and recomputed when the slot's secret changes (a channel removed and another added in its place).
static uint8_t s_ct_secret[MAX_GROUP_CHANNELS][sizeof(((mesh::GroupChannel*)0)->secret)];
static uint8_t s_ct_tag[MAX_GROUP_CHANNELS][5];
static bool s_ct_ok[MAX_GROUP_CHANNELS];
bool UITask::chanTag(int idx, uint8_t out[5]) {
  ChannelDetails d;
  if (idx < 0 || idx >= MAX_GROUP_CHANNELS || !the_mesh.getChannel(idx, d) || d.name[0] == 0) return false;
  if (!s_ct_ok[idx] || memcmp(s_ct_secret[idx], d.channel.secret, sizeof(s_ct_secret[idx])) != 0) {
    memcpy(s_ct_secret[idx], d.channel.secret, sizeof(s_ct_secret[idx]));
    mesh::Utils::sha256(s_ct_tag[idx], 5, d.channel.secret, sizeof(d.channel.secret));
    bool zero = true; for (int i = 0; i < 5; i++) if (s_ct_tag[idx][i]) zero = false;
    if (zero) s_ct_tag[idx][0] = 1;   // all zeros means "untagged"
    s_ct_ok[idx] = true;
  }
  memcpy(out, s_ct_tag[idx], 5);
  return true;
}

bool UITask::chanCurrent(const MSMessage* m) {
  static const uint8_t none[5] = { 0, 0, 0, 0, 0 };
  if (memcmp(m->key + 1, none, 5) == 0) return true;
  uint8_t t[5];
  return chanTag(m->key[0], t) && memcmp(m->key + 1, t, 5) == 0;
}

bool UITask::convMatch(const MSMessage* m, uint8_t ck, const uint8_t* key) {
  if (m->flags & 1) return false;
  uint8_t k = convKindOf(m->kind);
  if (k != ck) return false;
  return ck == 1 ? m->key[0] == key[0] && chanCurrent(m) : memcmp(m->key, key, 6) == 0;
}

uint32_t UITask::readMark(uint8_t kind, const uint8_t* key) const {
  for (int i = 0; i < _nreads; i++)
    if (_reads[i].kind == kind && (kind == 1 ? _reads[i].key[0] == key[0] : memcmp(_reads[i].key, key, 6) == 0)) return _reads[i].last_read_id;
  return 0;
}

void UITask::markRead(uint8_t kind, const uint8_t* key) { readTo(kind, key, 0, nullptr); }

void UITask::markReadUpTo(uint8_t kind, const uint8_t* key, uint32_t up_to, const void* link) {
  if (kind > 1) return;
  if (up_to) up_to = idNow(up_to);   // the phone may still have the ids from before a merge
  if (kind == 0) { readTo(0, key, up_to, link); return; }
  // the channel by its key, not its slot: it may have moved since the phone read the message
  uint8_t t[5], k[6] = {};
  for (int i = -1; i < MAX_GROUP_CHANNELS; i++) {
    int s = i < 0 ? key[0] : i;
    if (!chanTag(s, t) || memcmp(t, key + 1, 5) != 0) continue;
    k[0] = (uint8_t)s;
    readTo(1, k, up_to, link);
    return;
  }
}

// read up to message `up_to` (0 = all). A mark never moves back.
void UITask::readTo(uint8_t kind, const uint8_t* key, uint32_t up_to, const void* link) {
  uint32_t top = 0, low = 0, was = readMark(kind, key);
  for (int i = 0; i < _msg_count; i++) {
    const MSMessage* m = message(i);
    if (!convMatch(m, kind, key) || (up_to && m->id > up_to)) continue;
    if (m->id > top) top = m->id;
    if (!low && m->id > was && (m->kind == MK_DM_IN || m->kind == MK_CH_IN || m->kind == MK_ROOM_IN)) low = m->id;
  }
  if (top <= was) return;
  if (low) MSMsgSync::changed(low, link);
  setReadMark(kind, key, top);
  _seq++;
}

void UITask::setReadMark(uint8_t kind, const uint8_t* key, uint32_t id) {
  int slot = -1;
  for (int i = 0; i < _nreads; i++)
    if (_reads[i].kind == kind && (kind == 1 ? _reads[i].key[0] == key[0] : memcmp(_reads[i].key, key, 6) == 0)) slot = i;
  if (slot < 0) {
    if (_nreads == 64) { memmove(&_reads[0], &_reads[1], sizeof(ReadMark) * 63); _nreads--; }
    slot = _nreads++;
    _reads[slot].kind = kind; memset(_reads[slot].key, 0, 6);
    if (kind == 1) _reads[slot].key[0] = key[0]; else memcpy(_reads[slot].key, key, 6);
  }
  _reads[slot].last_read_id = id;
  _reads_dirty_ms = millis() | 1;   // written a second later: reading on a phone can mark many chats at once
}

void UITask::markAllRead() {
  MSConv c[40];
  int n = conversations(c, 40, false);
  for (int i = 0; i < n; i++) markRead(c[i].kind, c[i].key);
}

// Through the background writer: done here, one mark waited for the storage while messages were being saved and held the
// screen and the mesh for seconds.
void UITask::saveReads() {
  uint8_t b[sizeof(_nreads) + sizeof(ReadMark) * 64];
  memcpy(b, &_nreads, sizeof(_nreads));
  memcpy(b + sizeof(_nreads), _reads, sizeof(ReadMark) * _nreads);
  _reads_dirty_ms = MSFs::replace(READ_PATH, b, sizeof(_nreads) + sizeof(ReadMark) * _nreads) ? 0 : (millis() | 1);
}

void UITask::loadReads() {
  // a power cut between removing the old file and renaming the new one leaves only the .tmp
  char tmp[32]; snprintf(tmp, sizeof(tmp), "%s.tmp", READ_PATH);
  if (!SPIFFS.exists(READ_PATH) && SPIFFS.exists(tmp)) SPIFFS.rename(tmp, READ_PATH);
  File f = SPIFFS.open(READ_PATH, FILE_READ);
  if (!f) return;
  int n = 0;
  if (f.read((uint8_t*)&n, sizeof(n)) == sizeof(n) && n >= 0 && n <= 64) {
    if ((int)f.read((uint8_t*)_reads, sizeof(ReadMark) * n) == (int)(sizeof(ReadMark) * n)) _nreads = n;
    // marks from a longer history than the one on file would hide new messages as read
    for (int i = 0; i < _nreads; i++) if (_reads[i].last_read_id >= _next_id) _reads[i].last_read_id = _next_id - 1;
  }
  f.close();
}

int UITask::unreadFor(uint8_t kind, const uint8_t* key) const {
  uint32_t mark = readMark(kind, key);
  int n = 0;
  for (int i = 0; i < _msg_count; i++) {
    const MSMessage* m = message(i);
    if ((m->kind == MK_DM_IN || m->kind == MK_CH_IN || m->kind == MK_ROOM_IN) && m->id > mark && convMatch(m, kind, key)) {
#ifdef MS_TDECK_UI
      if (MSUI::msg_blocked(m)) continue;
#endif
      n++;
    }
  }
  return n;
}

uint16_t UITask::battMv() {
  static uint16_t mv = 0; static uint32_t at = 0;
  if (!_board) return 0;
  if (!at || millis() - at > 20000) { mv = _board->getBattMilliVolts(); at = millis() | 1; }
  return mv;
}

// Unread count, cached until something changes (_seq: a message added, read marks moved, a status change). It loops
// over all 300 messages in PSRAM against up to 64 read marks, and the status bar, nav badge and Home asked every second.
int UITask::unread() const {
  static uint32_t c_seq = 0xFFFFFFFF, c_at = 0; static int c_n = 0;
  if (c_seq == _seq && millis() - c_at < 5000) return c_n;
  int n = 0;
  for (int i = 0; i < _msg_count; i++) {
    const MSMessage* m = message(i);
    if (m->flags & 1) continue;
    if (m->kind != MK_DM_IN && m->kind != MK_CH_IN && m->kind != MK_ROOM_IN) continue;
    if (m->kind == MK_CH_IN && !chanCurrent(m)) continue;
    uint8_t ck = convKindOf(m->kind);
#ifdef MS_TDECK_UI
    if (MSUI::msg_blocked(m)) continue;
#endif
    if (m->id > readMark(ck, m->key)) n++;
  }
  c_seq = _seq; c_at = millis(); c_n = n;
  return n;
}

int UITask::conversations(MSConv* out, int max, bool include_empty_channels) {
  int n = 0;
  for (int i = _msg_count - 1; i >= 0 && n < max; i--) {
    const MSMessage* m = message(i);
    if (m->flags & 1) continue;
    uint8_t ck = convKindOf(m->kind);
    if (ck > 1) continue;   // a node's command line is not a chat
    if (ck == 1 && !chanCurrent(m)) continue;   // written in a channel this slot no longer holds
#ifdef MS_TDECK_UI
    if (MSUI::msg_blocked(m)) continue;
#endif
    bool seen = false;
    for (int j = 0; j < n; j++)
      if (out[j].kind == ck && (ck == 1 ? out[j].key[0] == m->key[0] : memcmp(out[j].key, m->key, 6) == 0)) { seen = true; break; }
    if (seen) continue;
    MSConv& c = out[n++];
    c.kind = ck; memcpy(c.key, m->key, 6);
    if (ck == 1) memset(c.key + 1, 0, 5);   // a channel conversation is named by its slot
    strncpy(c.name, m->peer, 31); c.name[31] = 0;
    if (ck == 0) { ContactInfo* ci = the_mesh.lookupContactByPubKey(m->key, 6); if (ci) { strncpy(c.name, ci->name, 31); if (ci->type == ADV_TYPE_ROOM) c.kind = 0; } }
#ifdef MS_TDECK_UI
    if (ck == 0) strlcpy(c.name, MSUI::person_name(m->key, c.name), sizeof(c.name));
#endif
    bool mine = m->kind == MK_DM_OUT || m->kind == MK_CH_OUT;
    char rb[48]; const char* said = MSReact::shown(m->text, rb, sizeof(rb));
    char ln[200];
    if (m->kind == MK_CH_IN && m->sender[0]) snprintf(ln, sizeof(ln), "%s: %s",
#ifdef MS_TDECK_UI
      MSUI::sender_shown(m->sender),
#else
      m->sender,
#endif
      said);
    else snprintf(ln, sizeof(ln), "%s%s", mine ? "You: " : "", said);
    utf8_copy(c.last, ln, sizeof(c.last));
    c.ts = msWhen(m); c.last_id = m->id; c.last_mine = mine; c.last_status = m->status;
    c.unread = unreadFor(ck, m->key);
    // newest message: incoming and past the read mark = waiting for a reply
    c.awaiting_reply = false;
    uint32_t mark = readMark(ck, m->key);
    for (int j = i; j >= 0; j--) {
      const MSMessage* x = message(j);
      if (!convMatch(x, ck, m->key)) continue;
      c.awaiting_reply = (x->kind == MK_DM_IN || x->kind == MK_CH_IN || x->kind == MK_ROOM_IN) && x->id > mark;
      break;
    }
  }
  if (include_empty_channels) {
    for (int i = 0; i < MAX_GROUP_CHANNELS && n < max; i++) {
      ChannelDetails d;
      if (!the_mesh.getChannel(i, d) || d.name[0] == 0) continue;
      bool seen = false;
      for (int j = 0; j < n; j++) if (out[j].kind == 1 && out[j].key[0] == i) seen = true;
      if (seen) continue;
      MSConv& c = out[n++];
      memset(&c, 0, sizeof(c));
      c.kind = 1; c.key[0] = i; strncpy(c.name, d.name, 31);
      snprintf(c.last, sizeof(c.last), "No messages yet");
    }
  }
  return n;
}

void UITask::deleteConversation(uint8_t kind, const uint8_t* key) {
  for (int i = 0; i < _msg_count; i++) {
    MSMessage* m = (MSMessage*) message(i);
    if (convMatch(m, kind, key)) { m->flags |= 1; persistUpdate(*m); }
  }
  _seq++;
}

bool UITask::deleteMessage(uint32_t msg_id) {
  MSMessage* m = findById(msg_id);
  if (!m || (m->flags & 1)) return false;
  m->flags |= 1;   // the same mark a deleted conversation uses: lists, counts and retries skip it
  persistUpdate(*m);
  _seq++;
  return true;
}

// ------------------------------------------------------------------ incoming
void UITask::onMessageRecv(mesh::Packet* pkt, const ContactInfo& from, uint8_t txt_type, uint32_t sender_timestamp, const char* text) {
  // "12|..." answers a command an app sent (MeshCore gives the app's tag back). The app shows it; here one settings pull
  // would push dozens of real messages out of the chats.
  if (txt_type == TXT_TYPE_CLI_DATA && appTagged(text)) { _last_rx_ms = millis(); return; }
  // the sender retries until it hears our ACK, and MeshCore delivers each retry again: drop repeats
  for (int i = _msg_count - 1, k = 0; i >= 0 && k < 80; i--, k++) {
    const MSMessage* o = message(i);
    if ((o->kind == MK_DM_IN || o->kind == MK_ROOM_IN || o->kind == MK_CLI_IN) && o->sender_ts == sender_timestamp &&
        memcmp(o->key, from.id.pub_key, 6) == 0 && strncmp(o->text, text, sizeof(o->text) - 1) == 0) return;
  }
  MSMessage* m = pushMessage();
  if (txt_type == TXT_TYPE_CLI_DATA) m->kind = MK_CLI_IN;
  else if (txt_type == TXT_TYPE_SIGNED_PLAIN || from.type == ADV_TYPE_ROOM) m->kind = MK_ROOM_IN;
  else m->kind = MK_DM_IN;
  m->snr4 = pkt ? (int8_t)(pkt->getSNR() * 4) : 0;
  m->hops = pkt ? pkt->getPathHashCount() : 0;
  x_from_packet(xFor(m->id), pkt); _x_dirty_ms = millis() | 1; pathClaim(m->id, pkt);
  memcpy(m->key, from.id.pub_key, 6);
  strncpy(m->peer, from.name, sizeof(m->peer) - 1);
  utf8_copy(m->text, text, sizeof(m->text));
  if (txt_type == TXT_TYPE_SIGNED_PLAIN && pkt && pkt->payload_len > 2 + CIPHER_MAC_SIZE) {
    // room post: MeshCore passes the author only to the phone queue, so read it from the packet itself
    // (payload = dest hash, src hash, MAC + cipher; plain = timestamp 4, flags 1, author key prefix 4, text)
    uint8_t* plain = (uint8_t*) heap_caps_malloc(MAX_PACKET_PAYLOAD, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (plain) {
      int n = mesh::Utils::MACThenDecrypt(from.getSharedSecret(the_mesh.self_id), plain, &pkt->payload[2], pkt->payload_len - 2);
      if (n >= 9) {
        const uint8_t* pre = &plain[5];
        if (memcmp(pre, the_mesh.self_id.pub_key, 4) == 0) strncpy(m->sender, "You", sizeof(m->sender) - 1);
        else {
          ContactInfo* a = the_mesh.lookupContactByPubKey(pre, 4);
          if (a) strncpy(m->sender, a->name, sizeof(m->sender) - 1);
          else snprintf(m->sender, sizeof(m->sender), "%02X%02X%02X%02X", pre[0], pre[1], pre[2], pre[3]);
        }
      }
      heap_caps_free(plain);
    }
  }
  m->ts = rtc_clock.getCurrentTime();
  m->sender_ts = sender_timestamp;
  if (!MSUI::clockTrusted()) m->flags |= MSF_CLOCK_UNSURE;
  persistAdd(*m);
  _last_rx_ms = millis();
  if (m->kind == MK_CLI_IN) {
    // the reply answers the oldest command to that node still waiting (a node answers its commands in order)
    for (int i = 0; i < _msg_count; i++) {
      MSMessage* o = (MSMessage*) message(i);
      if (o->kind != MK_CLI_OUT || memcmp(o->key, m->key, 6) != 0) continue;
      if (o->status != MS_SENT_FLOOD && o->status != MS_SENT_DIRECT) continue;
      o->status = MS_DELIVERED;
      o->timeout_ms = millis() - o->sent_ms;   // round trip
      persistUpdate(*o);
      break;
    }
  }
  if (m->kind != MK_CLI_IN) MSUI::onIncoming(m);
  MSUI::onEvent(MSUI::EV_MESSAGE);
}

// A drive ping ("<name>: MS:<10 of 0-9a-z>") on #wardriving. Once the radio has joined the channel for its own drives,
// every other driver's pings arrive as channel messages: dozens an hour of unread counts and banners (2026-11-29: 81
// unread overnight). They are not chat, so they are not stored; the drive engine reads repeats from raw packets.
static bool is_drive_ping(const char* channel, const char* text) {
  if (strcasecmp(channel, "#wardriving") != 0) return false;
  const char* sep = strstr(text, ": ");
  const char* t = sep ? sep + 2 : text;
  return MSInboxCore::pingShape(t, strlen(t));
}

void UITask::onChannelMessageRecv(mesh::Packet* pkt, ChannelDetails& ch, const char* text) {
  if (is_drive_ping(ch.name, text)) return;
  MSMessage* m = pushMessage();
  m->kind = MK_CH_IN;
  m->snr4 = pkt ? (int8_t)(pkt->getSNR() * 4) : 0;
  m->hops = pkt ? pkt->getPathHashCount() : 0;
  x_from_packet(xFor(m->id), pkt); _x_dirty_ms = millis() | 1; pathClaim(m->id, pkt);
  int idx = the_mesh.findChannelIdx(ch.channel);
  m->key[0] = idx < 0 ? 0 : idx;
  if (idx >= 0) chanTag(idx, m->key + 1);
  strncpy(m->peer, ch.name, sizeof(m->peer) - 1);
  // channel text is "Name: message". A MeshCore name can be 31 bytes, longer than sender[] (kept for the saved file's
  // format): the name is shortened on a character boundary rather than left inside the text (before 2.3, names of 24
  // bytes or more showed as "Name: message" with no sender).
  const char* sep = strstr(text, ": ");
  if (sep && sep > text && sep - text <= 32) {
    char name[33]; memcpy(name, text, sep - text); name[sep - text] = 0;
    utf8_copy(m->sender, name, sizeof(m->sender));
    utf8_copy(m->text, sep + 2, sizeof(m->text));
  } else utf8_copy(m->text, text, sizeof(m->text));
  m->ts = rtc_clock.getCurrentTime();
  if (!MSUI::clockTrusted()) m->flags |= MSF_CLOCK_UNSURE;
  // MeshCore passes the sender's timestamp only to the phone queue: read it from the packet (channel hash, MAC + cipher)
  if (pkt && pkt->payload_len > PATH_HASH_SIZE + CIPHER_MAC_SIZE) {
    uint8_t plain[MAX_PACKET_PAYLOAD];
    if (mesh::Utils::MACThenDecrypt(ch.channel.secret, plain, &pkt->payload[PATH_HASH_SIZE], pkt->payload_len - PATH_HASH_SIZE) > 5) memcpy(&m->sender_ts, plain, 4);
  }
  persistAdd(*m);
  _last_rx_ms = millis();
  MSUI::onIncoming(m);
  MSUI::onEvent(MSUI::EV_MESSAGE);
}

void UITask::onQueueSizeChanged(int msgcount) { if (msgcount > 0) MSInbox::wake(); _seq++; }

#ifdef MS_TDECK_UI
// A contact added here: the phone app is told the way MeshCore tells it about one added from an advert, and reads it
void UITask::appContactAdded(const uint8_t* pub) {
  if (!_interfaceManager || !_interfaceManager->isConnected()) return;
  uint8_t f[1 + PUB_KEY_SIZE]; f[0] = 0x80; memcpy(f + 1, pub, PUB_KEY_SIZE);   // PUSH_CODE_ADVERT
  _interfaceManager->writeFrame(f, sizeof(f));
}
#endif
void UITask::onDiscoveredContact(ContactInfo& contact, bool is_new, uint8_t path_len, const uint8_t* path) {
  (void)is_new;
#ifdef MS_TDECK_UI
  MSUI::heard_add(contact, path_len);
#endif
  if (_recent && path && mesh::Packet::isValidPathLen(path_len)) {   // as MeshCore 1.18 MyMesh::onDiscoveredContact
    AdvertPath* p = _recent;
    uint32_t oldest = 0xFFFFFFFF;
    for (int i = 0; i < RECENT_N; i++) {
      if (memcmp(_recent[i].pubkey_prefix, contact.id.pub_key, sizeof(AdvertPath::pubkey_prefix)) == 0) { p = &_recent[i]; break; }
      if (_recent[i].recv_timestamp < oldest) { oldest = _recent[i].recv_timestamp; p = &_recent[i]; }
    }
    memcpy(p->pubkey_prefix, contact.id.pub_key, sizeof(p->pubkey_prefix));
    strncpy(p->name, contact.name, sizeof(p->name) - 1); p->name[sizeof(p->name) - 1] = 0;
    p->recv_timestamp = the_mesh.getRTCClock()->getCurrentTime();
    p->path_len = mesh::Packet::copyPath(p->path, path, path_len);
  }
  _seq++;
  MSUI::onEvent(MSUI::EV_NODES);
}

void UITask::onACKRecv(uint32_t ack_crc) {
  for (int i = _msg_count - 1; i >= 0; i--) {
    MSMessage* m = (MSMessage*) message(i);
    if (m->kind == MK_DM_OUT && m->ack == ack_crc && m->status != MS_DELIVERED) {
      if (!(m->flags & MSF_VIA_APP)) MSUI::textAnswered();
      m->status = MS_DELIVERED;
      m->timeout_ms = millis() - m->sent_ms;   // round trip for the bubble
      persistUpdate(*m);
      _seq++;
      MSUI::onEvent(MSUI::EV_MESSAGE);
      if (!(m->flags & MSF_VIA_APP)) MSUI::onDelivery(true);
      else if (!appConnected()) MSMsgSync::lateAck(ack_crc, m->timeout_ms);   // the phone sent it and is away now
      return;
    }
  }
}

void UITask::onControlDataRecv(const mesh::Packet* pkt) {
  MSScopes::onControl(pkt);   // region discovery (its own tag)
  if (pkt->payload_len < 14 || (pkt->payload[0] & 0xF0) != CTL_TYPE_NODE_DISCOVER_RESP) return;
  if (memcmp(&pkt->payload[2], &_disc_tag, 4) != 0) return;
  for (int i = 0; i < _ndisc; i++) if (memcmp(_disc[i].prefix, &pkt->payload[6], 8) == 0) return;
  if (_ndisc >= 24) return;
  Discovered& d = _disc[_ndisc++];
  memcpy(d.prefix, &pkt->payload[6], 8);
  d.type = pkt->payload[0] & 0x0F;
  d.snr_out4 = (int8_t)pkt->payload[1];
  d.snr_in4 = (int8_t)(pkt->getSNR() * 4);
  d.at_ms = millis();
  _seq++;
  MSUI::onEvent(MSUI::EV_NODES);
}

void UITask::onTraceRecv(mesh::Packet* pkt, uint32_t tag, uint32_t auth_code, uint8_t flags, const uint8_t* path_snrs, const uint8_t* path_hashes, uint8_t path_len) {
  (void)auth_code; (void)flags;
  if (tag != _trace.tag || _trace.started_ms == 0) return;
  // path_len = bytes of hashes; one SNR per entry for 1-byte hashes (flags 0, which is what startTrace sends)
  uint8_t sz = 1 << (flags & 3);
  int n = path_len / sz;
  if (n > TRACE_MAX) n = TRACE_MAX;
  _trace.len = n;
  for (int i = 0; i < n; i++) { _trace.hashes[i] = path_hashes[i * sz]; _trace.snrs[i] = (int8_t)path_snrs[i]; }
  _trace.snrs[n] = (int8_t)(pkt->getSNR() * 4);
  _trace.at_ms = millis();
  _seq++;
  MSUI::onEvent(MSUI::EV_NODES);
}

// ------------------------------------------------------------------ outgoing
static_assert(MAX_TEXT_LEN == MSRetry::MESHCORE_MAX_TEXT, "MSRetry::attemptFits assumes MeshCore's MAX_TEXT_LEN");

// One try of an outgoing DM (MSRetry: the cycle counts in m->flags, the wire attempt number in m->attempt).
bool UITask::sendAttempt(MSMessage* m) {
  ContactInfo* c = the_mesh.lookupContactByPubKey(m->key, 6);
  if (c == nullptr) { m->status = MS_FAILED; return false; }
  MSRetry::Cycle cy = MSRetry::unpack(m->flags);
  int len = strlen(m->text);
  MSRetry::Plan plan = MSRetry::next(cy, c->out_path_len != OUT_PATH_UNKNOWN, len);
  if (plan == MSRetry::P_FAIL || !MSRetry::attemptFits(m->attempt, len)) { m->status = MS_FAILED; return false; }
  if (plan == MSRetry::P_RESET_FLOOD) the_mesh.resetPathTo(*c);   // 4 tries on the stored route failed: forget it and flood
  uint32_t expected_ack = 0, est_timeout = 0;
  int rc = the_mesh.sendMessage(*c, msWireTs(m), m->attempt, m->text, expected_ack, est_timeout);
  if (rc != MSG_SEND_FAILED) MSUI::textSent();
  m->ack = expected_ack;
  m->sent_ms = millis();
  if (rc == MSG_SEND_FAILED) { m->status = MS_FAILED; m->timeout_ms = 0; }
  else {
    m->status = (rc == MSG_SEND_SENT_FLOOD) ? MS_SENT_FLOOD : MS_SENT_DIRECT;
    MSRetry::count(cy);
    m->flags = MSRetry::pack(m->flags, cy);
    uint32_t rnd = 0; the_mesh.getRNG()->random((uint8_t*)&rnd, sizeof(rnd));
    m->timeout_ms = MSRetry::waitFor(est_timeout, rnd);   // estimate x 1.2 plus 0-1 s, as the official app
  }
  Serial.printf("DM %s try %d (%s, attempt %u): %s, wait %lu ms\n", m->peer, MSRetry::tries(cy), plan == MSRetry::P_RESET_FLOOD ? "route reset" : "send",
                m->attempt, rc == MSG_SEND_FAILED ? "failed" : rc == MSG_SEND_SENT_FLOOD ? "flood" : "direct", (unsigned long)m->timeout_ms);
  if (MSMsgX* x = xFor(m->id)) {
    x->route = rc == MSG_SEND_SENT_FLOOD ? 1 : rc == MSG_SEND_FAILED ? 0 : 2;
    x->path_len = 0xFF;
    if (x->route == 2 && c->out_path_len != 0xFF) {
      uint8_t bl = (uint8_t)((c->out_path_len & 63) * ((c->out_path_len >> 6) + 1));
      if (bl <= sizeof(x->path)) { x->path_len = c->out_path_len; memcpy(x->path, c->out_path, bl); }
    }
    _x_dirty_ms = millis() | 1;
  }
  return rc != MSG_SEND_FAILED;
}

bool UITask::sendDM(const uint8_t* key_prefix, const char* text) {
  ContactInfo* c = the_mesh.lookupContactByPubKey(key_prefix, 6);
  if (c == nullptr || text == nullptr || *text == 0) return false;
  MSMessage* m = pushMessage();
  m->kind = MK_DM_OUT;
  memcpy(m->key, key_prefix, 6);
  strncpy(m->peer, c->name, sizeof(m->peer) - 1);
  utf8_copy(m->text, text, sizeof(m->text));
  m->ts = m->sender_ts = rtc_clock.getCurrentTimeUnique();
  MSRetry::Cycle cy = {}; cy.no_auto = !_auto_retry;
  m->flags = MSRetry::pack(0, cy);
  bool ok = sendAttempt(m);
  persistAdd(*m);
  markRead(0, key_prefix);   // writing in a conversation reads it
  MSUI::onEvent(MSUI::EV_MESSAGE);
  return ok;
}

// "Send again" on a failed DM: a NEW send, as the official app's (and the phone app's) Try again: a new timestamp and the
// tries start again from the first, with attempt number 0.
bool UITask::resend(uint32_t id) {
  MSMessage* m = findById(id);
  if (!m || m->kind != MK_DM_OUT) return false;
  if (m->status != MS_FAILED && m->status != MS_DELIVERED) return false;   // still trying
  m->attempt = 0;
  m->ts = m->sender_ts = rtc_clock.getCurrentTimeUnique();
  MSRetry::Cycle cy = {}; cy.no_auto = !_auto_retry;
  m->flags = MSRetry::pack(m->flags, cy);   // a message the phone sent is this radio's own from here on
  bool ok = sendAttempt(m);
  MSMsgSync::changed(m->id);
  rewriteStore();   // the new time is not in an update record
  _seq++;
  return ok;
}

static bool send_group(ChannelDetails& d, uint32_t ts, const char* name, const char* text) {
  // a channel scope set on this radio (MSScopes) is applied here; otherwise MeshCore uses the radio's default scope
  char scope[34]; MSScopes::Mode sm = MSScopes::channelScope(d.channel.secret, scope, sizeof(scope));
  return sm == MSScopes::CH_DEFAULT ? the_mesh.sendGroupMessage(ts, d.channel, name, text, strlen(text))
                                    : MSScopes::sendGroup(sm, scope, ts, d.channel, name, text);
}

bool UITask::sendPing(int channel_idx, const char* text, uint32_t* epoch, const char* region_scope) {
  ChannelDetails d;
  if (!the_mesh.getChannel(channel_idx, d) || !text || !*text) return false;
  *epoch = rtc_clock.getCurrentTimeUnique();
  if (region_scope && region_scope[0]) {   // the scope the region's admins set for drive floods
    char name[34]; snprintf(name, sizeof(name), "#%s", region_scope);
    return MSScopes::sendGroup(MSScopes::CH_NAMED, name, *epoch, d.channel, _prefs->node_name, text);
  }
  return send_group(d, *epoch, _prefs->node_name, text);
}

// ------------------------------------------------------------------ sent by a phone app through this radio (MSMsgSync)
MSMessage* UITask::findAppSent(uint8_t kind, const uint8_t* key, uint32_t ts, const char* text) {
  for (int i = _msg_count - 1; i >= 0; i--) {
    MSMessage* m = (MSMessage*) message(i);
    if (m->kind == kind && (m->flags & MSF_VIA_APP) && m->sender_ts == ts && memcmp(m->key, key, 6) == 0 &&
        strncmp(m->text, text, strlen(m->text)) == 0) return m;
  }
  return nullptr;
}

void UITask::appSentDM(const uint8_t* key, uint32_t ts, uint8_t attempt, const char* text, bool flood, uint32_t ack, uint32_t est) {
  MSMessage* m = findAppSent(MK_DM_OUT, key, ts, text);
  bool fresh = m == nullptr;
  if (fresh) {
    m = pushMessage();
    m->kind = MK_DM_OUT;
    m->flags = MSF_VIA_APP;
    memcpy(m->key, key, 6);
    ContactInfo* c = the_mesh.lookupContactByPubKey(key, 6);
    if (c) strncpy(m->peer, c->name, sizeof(m->peer) - 1);
    utf8_copy(m->text, text, sizeof(m->text));
    m->ts = rtc_clock.getCurrentTime();
    m->sender_ts = ts;
  }
  m->attempt = attempt;
  if (m->status != MS_DELIVERED) {
    m->status = flood ? MS_SENT_FLOOD : MS_SENT_DIRECT;
    m->ack = ack;
    m->sent_ms = millis();
    m->timeout_ms = MSRetry::timeoutFor(est) + 30000;   // the phone's next try comes well before this; then "not delivered"
  }
  if (MSMsgX* x = xFor(m->id)) { x->route = flood ? 1 : 2; _x_dirty_ms = millis() | 1; }
  if (fresh) { persistAdd(*m); markRead(0, key); } else persistUpdate(*m);
  _seq++;
  MSUI::onEvent(MSUI::EV_MESSAGE);
}

void UITask::appSentChannel(int idx, uint32_t ts, const char* text) {
  ChannelDetails d;
  if (!the_mesh.getChannel(idx, d) || is_drive_ping(d.name, text)) return;
  uint8_t key[6] = { (uint8_t)idx, 0, 0, 0, 0, 0 };
  chanTag(idx, key + 1);
  if (findAppSent(MK_CH_OUT, key, ts, text)) return;
  MSMessage* m = pushMessage();
  m->kind = MK_CH_OUT;
  m->flags = MSF_VIA_APP;
  m->status = MS_SENT_FLOOD;
  memcpy(m->key, key, 6);
  strncpy(m->peer, d.name, sizeof(m->peer) - 1);
  utf8_copy(m->sender, _prefs->node_name, sizeof(m->sender));
  utf8_copy(m->text, text, sizeof(m->text));
  m->ts = rtc_clock.getCurrentTime();
  m->sender_ts = ts;
  m->sent_ms = millis();
  if (MSMsgX* x = xFor(m->id)) { x->route = 1; _x_dirty_ms = millis() | 1; }
  MSUplink::setTapForced(true, 2); _ch_listen_until = millis() + 120000UL;   // count the repeats, as for our own posts
  persistAdd(*m);
  uint8_t k[6] = { (uint8_t)idx, 0, 0, 0, 0, 0 };
  markRead(1, k);
  MSUI::onEvent(MSUI::EV_MESSAGE);
}

bool UITask::historyRec(const MSMessage* m, MSMsgSyncCore::Rec& r) const {
  if (!m || m->kind > MK_ROOM_IN) return false;   // commands, their replies and ping notes stay on the radio
  if (convKindOf(m->kind) == 1 && is_drive_ping(m->peer, m->text)) return false;   // stored by older versions
  bool out = m->kind == MK_DM_OUT || m->kind == MK_CH_OUT;
  const MSMsgX* x = msgX(m->id);
  r.id = m->id; r.kind = m->kind; r.status = m->status; r.snr4 = m->snr4;
  if (out) r.hops = m->kind == MK_CH_OUT && m->status == MS_HEARD ? (m->hops < 0xFE ? m->hops : 0xFE) : 0xFF;   // how many repeats were heard (2.4.4)
  else r.hops = x && x->route == 2 ? 0xFF : m->hops;
  memcpy(r.key, m->key, 6);
  r.ts = m->ts;
  r.sender_ts = out ? msWireTs(m) : m->sender_ts;
  r.flags = (m->flags & MSF_DELETED ? MSMsgSyncCore::RF_DELETED : 0) | (out && (m->flags & MSF_VIA_APP) ? MSMsgSyncCore::RF_VIA_APP : 0) |
            (m->id <= readMark(convKindOf(m->kind), m->key) ? MSMsgSyncCore::RF_READ : 0) |
            (!out && (m->flags & MSF_CLOCK_UNSURE) ? MSMsgSyncCore::RF_CLOCK_UNSURE : 0);
  r.sender = m->sender; r.text = m->text;
  return true;
}

// ------------------------------------------------------------------ the phone's messages this radio lacks (MSMsgSync, 2.4.3)
int UITask::messageRoom() { return MS_MAX_MESSAGES; }

uint32_t UITask::idNow(uint32_t id) const {
  if (!_nmoved || id > _moved_top) return id;
  uint32_t now = id;                       // gone with the merge: stays an id no message has
  for (int i = 0; i < _nmoved && _moved[i].was <= id; i++) if (_moved[i].was == id) now = _moved[i].now;
  return now;
}

bool UITask::sinceBoot(uint32_t id) const {
  if (id >= _boot_id) return true;
  for (int i = 0; i < _nboot; i++) if (_boot_ids[i] == id) return true;
  return false;
}

// Nothing is changed before all memory is there. The new ids go on from _next_id, so an id kept anywhere else never
// becomes another message's: idNow() translates it. A DM still being tried keeps working: the tries go by the entries in
// the ring and the confirmation by its ACK, not by id.
bool UITask::mergeStaged(MSMsgSyncCore::Stage& st, int& added, const void* link) {
  using namespace MSMsgSyncCore;
  static_assert(Stage::MAX == MS_MAX_MESSAGES, "one merge can fill the ring");
  added = 0;
  int ns = st.count(), nh = _msg_count;
  if (!ns) return true;
  auto psram = [](size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); };
  struct Mem { void* p; ~Mem() { if (p) heap_caps_free(p); } };
  Mem mem = { psram(sizeof(Item) * 2 * (nh + ns)) };
  if (!mem.p) return false;
  Item *have = (Item*)mem.p, *add = have + nh, *out = add + ns;

  // the channels of this radio, once: tag, and whether it is the drive ping channel
  struct Slot { bool on, drive; uint8_t tag[5]; char name[32]; };
  Mem smem = { psram(sizeof(Slot) * MAX_GROUP_CHANNELS) };
  if (!smem.p) return false;
  Slot* slot = (Slot*)smem.p;
  memset(slot, 0, sizeof(Slot) * MAX_GROUP_CHANNELS);
  for (int i = 0; i < MAX_GROUP_CHANNELS; i++) {
    ChannelDetails d;
    if (!the_mesh.getChannel(i, d) || !chanTag(i, slot[i].tag)) continue;
    slot[i].on = true; slot[i].drive = strcasecmp(d.name, "#wardriving") == 0;
    strncpy(slot[i].name, d.name, sizeof(slot[i].name) - 1);
  }
  static const uint8_t none[6] = {};

  for (int i = 0; i < nh; i++) {
    const MSMessage* m = message(i);
    Item& t = have[i];
    memset(&t, 0, sizeof(t));
    t.id = m->id; t.ts = m->ts; t.src = (uint16_t)i; t.kind = m->kind; t.text = m->text;
    t.sender_ts = m->sender_ts;
    t.flags = m->flags & MSF_DELETED ? MF_DELETED : 0;
    memcpy(t.key, m->key, 6);
    if (convKindOf(m->kind) == 1) {
      bool here = m->key[0] < MAX_GROUP_CHANNELS && slot[m->key[0]].on;
      if (memcmp(m->key + 1, none, 5) == 0) { if (here) memcpy(t.key + 1, slot[m->key[0]].tag, 5); }   // before 2.3
      else if (!here || memcmp(m->key + 1, slot[m->key[0]].tag, 5) != 0) t.flags |= MF_SKIP;
    }
  }
  uint32_t now = rtc_clock.getCurrentTime();
  bool clock_ok = MSUI::clockTrusted();
  for (int i = 0; i < ns; i++) {
    const Staged& r = st.at(i);
    Item& t = add[i];
    memset(&t, 0, sizeof(t));
    t.ts = r.ts ? r.ts : r.sender_ts; t.sender_ts = r.sender_ts; t.src = (uint16_t)i; t.kind = r.kind; t.text = r.text;
    if (clock_ok && t.ts > now + 300) t.ts = now;   // a time still to come would stay the newest for ever
    t.flags = r.flags & RF_READ ? MF_READ : 0;
    memcpy(t.key, r.key, 6);
    if (r.kind > MK_ROOM_IN || !t.ts) { t.flags |= MF_SKIP; continue; }
    if (convOf(r.kind) == 0) { if (memcmp(r.key, none, 6) == 0) t.flags |= MF_SKIP; continue; }
    int s = -1;   // the channel by its key, not its slot
    if (memcmp(r.key + 1, none, 5) != 0)
      for (int k = -1; k < MAX_GROUP_CHANNELS && s < 0; k++) {
        int c = k < 0 ? r.key[0] : k;
        if (c < MAX_GROUP_CHANNELS && slot[c].on && memcmp(slot[c].tag, r.key + 1, 5) == 0) s = c;
      }
    if (s < 0 || (slot[s].drive && is_drive_ping(slot[s].name, r.text))) t.flags |= MF_SKIP;
    else t.key[0] = (uint8_t)s;
  }

  int n = mergePlan(have, nh, add, ns, MS_MAX_MESSAGES, out, added);
  if (!added) return true;
  // a DM or a command of this radio that is still out must not be the one that no longer fits
  { int k = 0;   // the stored ones that stay are in out in their order
    for (int i = 0; i < nh; i++) {
      const MSMessage* m = message(i);
      while (k < n && !out[k].id) k++;
      if (k < n && out[k].src == i) { k++; continue; }
      if ((m->kind == MK_DM_OUT || m->kind == MK_CLI_OUT) && !(m->flags & MSF_DELETED) &&
          (m->status == MS_SENDING || m->status == MS_SENT_FLOOD || m->status == MS_SENT_DIRECT)) { added = 0; return false; }
    } }

  MSMessage* ring = (MSMessage*) heap_caps_calloc(MS_MAX_MESSAGES, sizeof(MSMessage), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  Moved* moved = (Moved*) psram(sizeof(Moved) * MS_MAX_MESSAGES);
  uint32_t* boot = (uint32_t*) psram(sizeof(uint32_t) * MS_MAX_MESSAGES);
  if (!ring || !moved || !boot) { heap_caps_free(ring); heap_caps_free(moved); heap_caps_free(boot); added = 0; return false; }

  uint32_t first = _next_id, top = _next_id - 1;   // every id so far is at most top
  int nmoved = 0, nboot = 0;
  for (int i = 0; i < n; i++) {
    MSMessage& m = ring[i];
    if (out[i].id) {
      m = *message(out[i].src);
      moved[nmoved++] = { m.id, first + i };
      if (sinceBoot(m.id)) boot[nboot++] = first + i;
      m.id = first + i;
      continue;
    }
    const Staged& r = st.at(out[i].src);
    m.id = first + i;
    m.kind = r.kind; m.snr4 = r.snr4;
    memcpy(m.key, out[i].key, 6);
    m.ts = out[i].ts; m.sender_ts = r.sender_ts;
    utf8_copy(m.text, r.text, sizeof(m.text));
    bool ch = convOf(r.kind) == 1, mine = !incoming(r.kind);
    if (ch) utf8_copy(m.peer, slot[m.key[0]].name, sizeof(m.peer));
    else if (ContactInfo* c = the_mesh.lookupContactByPubKey(m.key, 6)) utf8_copy(m.peer, c->name, sizeof(m.peer));
    else if (r.kind == MK_DM_IN && r.sender[0]) utf8_copy(m.peer, r.sender, sizeof(m.peer));
    else snprintf(m.peer, sizeof(m.peer), "%02X%02X%02X%02X", m.key[0], m.key[1], m.key[2], m.key[3]);
    if (ch || r.kind == MK_ROOM_IN) utf8_copy(m.sender, r.sender, sizeof(m.sender));   // a DM names its sender in peer
    if (!mine) { m.hops = r.hops == 0xFF ? 0 : r.hops; continue; }
    m.flags = MSF_VIA_APP;   // sent_ms 0 and never "waiting": the radio does not try it again
    if (r.kind == MK_DM_OUT) { m.status = r.status == MS_DELIVERED ? MS_DELIVERED : MS_FAILED; continue; }
    if (!m.sender[0]) utf8_copy(m.sender, _prefs->node_name, sizeof(m.sender));
    m.status = r.status == MS_HEARD ? MS_HEARD : r.status == MS_FAILED || r.status == MS_SENDING ? MS_FAILED : MS_SENT_FLOOD;
    if (m.status == MS_HEARD) { m.hops = r.hops == 0xFF || !r.hops ? 1 : r.hops; m.timeout_ms = m.hops; }   // times heard
  }

  // read marks: one per chat, from the old marks and what was read on the phone
  for (int i = n - 1; i >= 0; i--) {
    if (out[i].flags & (MF_DELETED | MF_SKIP)) continue;
    uint8_t conv = convKindOf(out[i].kind);
    if (conv > 1) continue;
    bool seen = false;   // done with a later message of this chat
    for (int j = i + 1; j < n && !seen; j++)
      seen = !(out[j].flags & (MF_DELETED | MF_SKIP)) && convKindOf(out[j].kind) == conv && memcmp(out[j].key, out[i].key, 6) == 0;
    if (seen) continue;
    int at = mergeMark(out, n, conv, out[i].key, readMark(conv, out[i].key));
    if (at >= 0) setReadMark(conv, out[i].key, first + at);
  }

  if (_x) for (int i = 0; i < MSX_N; i++) {
    uint32_t now_id = 0;
    for (int j = 0; j < nmoved && _x[i].id; j++) if (moved[j].was == _x[i].id) { now_id = moved[j].now; break; }
    if (_x[i].id) _x[i].id = now_id;
  }
  if (_p.recs) for (int i = 0; i < MSPathCore::KEEP; i++) {
    uint32_t now_id = 0;
    for (int j = 0; j < nmoved && _p.recs[i].id; j++) if (moved[j].was == _p.recs[i].id) { now_id = moved[j].now; break; }
    _p.recs[i].id = now_id;
  }

  heap_caps_free(_msgs); _msgs = ring;
  _msg_count = n; _msg_head = n % MS_MAX_MESSAGES;
  _next_id = first + n;
  heap_caps_free(_moved); _moved = moved; _nmoved = nmoved; _moved_top = top;
  heap_caps_free(_boot_ids); _boot_ids = boot; _nboot = nboot; _boot_id = _next_id;
  uint32_t was = _store_id;
  do { _store_id = esp_random(); } while (_store_id == 0 || _store_id == was);
  st.clear();   // its memory is needed for the file
  heap_caps_free(mem.p); mem.p = nullptr;

  // the files, in this order: messages, marks, details; then the store id (storeCheck)
  _store_id_due_ms = millis() | 1; _store_tries = 0;
  rewriteStore();
  saveReads();
  _x_dirty_ms = (millis() - 6000) | 1; xSaveIfDue(); _p_dirty_ms = millis() | 1; pSaveIfDue(true);
  MSMsgSync::changed(first, link);
  _seq++;
  MSUI::onEvent(MSUI::EV_MESSAGE);
  Serial.printf("MSGS %d from the phone added, %d kept\n", added, n);
  return true;
}

// The clock was restored or guessed at start and is now set right: messages stored since then carry times that are off
// by the same amount. The timestamp a message went on the air with (sender_ts) stays.
void UITask::clockMoved(int32_t by, bool was_trusted) {
  if (was_trusted) return;
  uint32_t low = 0;
  bool ok = MSUI::clockTrusted();
  for (int i = 0; i < _msg_count; i++) {
    MSMessage* m = (MSMessage*) message(i);
    if (!sinceBoot(m->id)) continue;
    if (by || (m->flags & MSF_CLOCK_UNSURE)) { if (!low) low = m->id; }
    if (m->kind == MK_CLI_OUT || (m->kind == MK_DM_OUT && !m->sender_ts)) continue;
    m->ts += by;
    if (ok && (m->kind == MK_DM_IN || m->kind == MK_CH_IN || m->kind == MK_ROOM_IN)) m->flags &= (uint8_t)~MSF_CLOCK_UNSURE;
  }
  if (!low) return;
  rewriteStore();
  MSMsgSync::changed(low);
  _seq++;
  MSUI::onEvent(MSUI::EV_MESSAGE);
}

bool UITask::sendChannel(int channel_idx, const char* text) {
  ChannelDetails d;
  if (!the_mesh.getChannel(channel_idx, d) || text == nullptr || *text == 0) return false;
  MSMessage* m = pushMessage();
  m->kind = MK_CH_OUT;
  m->key[0] = channel_idx;
  chanTag(channel_idx, m->key + 1);
  strncpy(m->peer, d.name, sizeof(m->peer) - 1);
  utf8_copy(m->sender, _prefs->node_name, sizeof(m->sender));
  utf8_copy(m->text, text, sizeof(m->text));
  m->ts = m->sender_ts = rtc_clock.getCurrentTimeUnique();
  bool ok = send_group(d, m->ts, _prefs->node_name, m->text);
  if (ok) MSUI::textSent();
  m->status = ok ? MS_SENT_FLOOD : MS_FAILED;
  m->sent_ms = millis();
  if (MSMsgX* x = xFor(m->id)) { x->route = 1; _x_dirty_ms = millis() | 1; }
  if (ok) { MSUplink::setTapForced(true, 2); _ch_listen_until = millis() + 120000UL; }   // hear the repeats even with logging off
  persistAdd(*m);
  uint8_t k[6] = { (uint8_t)channel_idx, 0, 0, 0, 0, 0 };
  markRead(1, k);
  MSUI::onEvent(MSUI::EV_MESSAGE);
  return ok;
}

void UITask::addNote(const uint8_t* key_prefix, const char* peer, const char* text) {
  MSMessage* m = pushMessage();
  m->kind = MK_NOTE;
  m->status = MS_DELIVERED;
  memcpy(m->key, key_prefix, 6);
  strncpy(m->peer, peer ? peer : "", sizeof(m->peer) - 1);
  utf8_copy(m->text, text ? text : "", sizeof(m->text));
  m->ts = rtc_clock.getCurrentTime();
  persistAdd(*m);
  MSUI::onEvent(MSUI::EV_MESSAGE);
}

bool UITask::sendCLI(const uint8_t* key_prefix, const char* cmd) {
  ContactInfo* c = the_mesh.lookupContactByPubKey(key_prefix, 6);
  if (c == nullptr || !cmd || !*cmd) return false;
  MSMessage* m = pushMessage();
  m->kind = MK_CLI_OUT;
  memcpy(m->key, key_prefix, 6);
  strncpy(m->peer, c->name, sizeof(m->peer) - 1);
  utf8_copy(m->text, cmd, sizeof(m->text));
  m->ts = rtc_clock.getCurrentTimeUnique();
  uint32_t est = 0;
  int rc = the_mesh.sendCommandData(*c, m->ts, 0, TXT_TYPE_CLI_DATA, m->text, est);
  m->status = rc == MSG_SEND_FAILED ? MS_FAILED : rc == MSG_SEND_SENT_FLOOD ? MS_SENT_FLOOD : MS_SENT_DIRECT;
  m->sent_ms = millis();
  // a reply (MK_CLI_IN) is expected within MeshCore's estimate plus 20 %, plus 2 s: a node waits a moment
  // (CLI_REPLY_DELAY_MILLIS) before it answers a command. No reply by then: checkTimeouts marks it failed ("no reply").
  m->timeout_ms = rc == MSG_SEND_FAILED ? 0 : MSRetry::timeoutFor(est) + 2000;
  persistAdd(*m);
  _seq++;
  return rc != MSG_SEND_FAILED;
}

void UITask::checkTimeouts() {
  uint32_t now = millis();
  for (int i = 0; i < _msg_count; i++) {
    MSMessage* m = (MSMessage*) message(i);
    if (m->flags & 1) continue;   // deleted: no more tries, no failure later
    if (m->kind == MK_CLI_OUT) {   // commands are not retried (a repeat could run twice): no reply in time = failed
      if ((m->status == MS_SENT_FLOOD || m->status == MS_SENT_DIRECT) && m->timeout_ms && now - m->sent_ms > m->timeout_ms) {
        m->status = MS_FAILED; persistUpdate(*m); _seq++; MSUI::onEvent(MSUI::EV_MESSAGE);
      }
      continue;
    }
    if (m->kind != MK_DM_OUT) continue;
    bool waiting = m->status == MS_SENT_FLOOD || m->status == MS_SENT_DIRECT;
    MSRetry::Action a = MSRetry::decide(waiting, now, m->sent_ms, m->timeout_ms);
    if (a == MSRetry::WAIT) continue;
    if (m->flags & MSF_VIA_APP) {   // the phone does the tries: it has stopped, or a try would have come by now
      m->status = MS_FAILED; persistUpdate(*m); _seq++; MSUI::onEvent(MSUI::EV_MESSAGE);
      continue;
    }
    // the wait is over: another try when the policy has one (same text and timestamp, next attempt number)
    ContactInfo* c = the_mesh.lookupContactByPubKey(m->key, 6);
    MSRetry::Plan plan = c ? MSRetry::next(MSRetry::unpack(m->flags), c->out_path_len != OUT_PATH_UNKNOWN, strlen(m->text)) : MSRetry::P_FAIL;
    if (plan != MSRetry::P_FAIL && m->attempt < 255) { m->attempt++; sendAttempt(m); }
    else m->status = MS_FAILED;
    persistUpdate(*m);
    _seq++;
    MSUI::onEvent(MSUI::EV_MESSAGE);
    if (m->status == MS_FAILED) MSUI::onDelivery(false);
  }
}

// ------------------------------------------------------------------ discovery and trace
bool UITask::startDiscovery() {
  uint8_t cmd[6];
  cmd[0] = CTL_TYPE_NODE_DISCOVER_REQ | 1;   // discover request, key prefix only
  cmd[1] = 0xFF;                              // every node type
  the_mesh.getRNG()->random((uint8_t*)&_disc_tag, 4);
  memcpy(&cmd[2], &_disc_tag, 4);
  _ndisc = 0;
  mesh::Packet* req = the_mesh.createControlData(cmd, sizeof(cmd));
  if (!req) return false;
  the_mesh.sendZeroHop(req);
  _disc_started_ms = millis(); if (_disc_started_ms == 0) _disc_started_ms = 1;
  _seq++;
  return true;
}

bool UITask::traceWaiting() const {
  return _trace.started_ms && !_trace.at_ms && millis() - _trace.started_ms < _trace.timeout_ms;
}

int UITask::discovered(Discovered* out, int max) const {
  int n = _ndisc < max ? _ndisc : max;
  memcpy(out, _disc, n * sizeof(Discovered));
  return n;
}

bool UITask::startTrace(const uint8_t* path, uint8_t len, const uint8_t* key6) {
  if (len == 0 || len > TRACE_MAX) return false;   // each hop adds one SNR byte to a 64-byte packet path
  uint32_t auth = 0;
  mesh::Packet* pkt = the_mesh.createTrace(0, auth, 0);   // flags 0: 1-byte hashes
  if (!pkt) return false;
  the_mesh.getRNG()->random((uint8_t*)&_trace.tag, 4);
  memcpy(pkt->payload, &_trace.tag, 4);
  _trace.len = 0; _trace.at_ms = 0;
  memset(_trace.key, 0, 6); if (key6) memcpy(_trace.key, key6, 6);
  _trace.sent_len = len;
  _trace.started_ms = millis(); if (_trace.started_ms == 0) _trace.started_ms = 1;
  // about 10 s per hop out (the path holds each hop twice, plus the far end)
  _trace.timeout_ms = 10000UL * ((len + 1) / 2) + 2000;
  the_mesh.sendDirect(pkt, path, len);
  _seq++;
  return true;
}

// ------------------------------------------------------------------ loop
void UITask::notify(UIEventType t) { (void)t; _seq++; }

#ifdef BLE_PIN_CODE
// Pairing PIN: 000000 unless the user set one (Andy, 2026-11-28). A stored PIN, including 123456, is kept (Andy:
// "keep gregs 123456 but the sw default is 000000"). MeshCore applies the PIN before this code runs; with nothing stored
// the build default BLE_PIN_CODE 0 gives passkey 000000. The static passkey is a GAP parameter, so a PIN changed in
// Settings is used by the next pairing without restarting Bluetooth. Phones already paired keep their bond.
void ble_apply_pin(uint32_t pin) {
  the_mesh.setBLEPin(pin);
  bluetooth_interface.setPin(pin);   // NimBLE static passkey; security mode (SC + MITM + bonding) is set once in begin()
}
static void ble_pin_default_once() {
  static bool done = false;
  if (done) return;
  done = true;
  NodePrefs* p = the_mesh.getNodePrefs();
  uint32_t want = p->ble_pin == 0 ? (uint32_t)BLE_PIN_CODE : p->ble_pin;
  if (the_mesh.getBLEPin() != want) ble_apply_pin(want);
}
#endif

// One-time clean-up after the upgrade to 0.3, which removed Lua apps, the spectrum/probe tools and the web console:
// their settings (NVS "msapps", "msrf", "msweb") and the installed app files (SPIFFS "apps/...") are deleted so they
// do not sit in flash for ever. Runs once (NVS "msui"/"mig3").
#include <dirent.h>
static void cleanup_removed_once() {
  static bool done = false;
  if (done) return;
  done = true;
  Preferences p;
  if (p.begin("msui", true)) { bool m = p.getBool("mig3", false); p.end(); if (m) return; }
  const char* ns[] = { "msapps", "msrf", "msweb" };
  for (const char* n : ns) { Preferences q; if (q.begin(n, false)) { q.clear(); q.end(); } }
  int files = 0;
  DIR* d = opendir("/spiffs");
  if (d) {
    char names[24][40]; int n = 0; struct dirent* e;
    while ((e = readdir(d)) && n < 24) {
      const char* nm = e->d_name; if (*nm == '/') nm++;
      if (strncmp(nm, "apps/", 5) == 0) { strncpy(names[n], nm, 39); names[n][39] = 0; n++; }
    }
    closedir(d);
    for (int i = 0; i < n; i++) { char path[48]; snprintf(path, sizeof(path), "/spiffs/%s", names[i]); if (::remove(path) == 0) files++; }
  }
  if (p.begin("msui", false)) { p.putBool("mig3", true); p.end(); }
  Serial.printf("CLEANUP removed-feature settings cleared, %d app files deleted\n", files);
}

static void s_self_mark_read(const uint8_t* key6) { if (s_self) s_self->markRead(1, key6); }

// drive pings stored before they were filtered (is_drive_ping): mark the #wardriving chat read, once
static void wardriving_read_once() {
  static bool done = false;
  if (done) return;
  done = true;
  Preferences p;
  if (p.begin("msui", true)) { bool m = p.getBool("mig3w2", false); p.end(); if (m) return; }
  for (int i = 0; i < MAX_GROUP_CHANNELS; i++) {
    ChannelDetails cd;
    if (the_mesh.getChannel(i, cd) && strcasecmp(cd.name, "#wardriving") == 0) { uint8_t k[6] = { (uint8_t)i, 0, 0, 0, 0, 0 }; s_self_mark_read(k); }
  }
  if (p.begin("msui", false)) { p.putBool("mig3w2", true); p.end(); }
}

void UITask::loop() {
  static uint32_t prev_end = 0;
  uint32_t t0 = millis(), t;
  if (prev_end) MSBoard::secAdd(MSBoard::SEC_MESH, t0 - prev_end);   // MeshCore's loop and the links, since our last pass
  MSBoard::tick();
  cleanup_removed_once();
  wardriving_read_once();
#ifdef BLE_PIN_CODE
  ble_pin_default_once();
#endif
  static uint32_t next_check = 0;
  if (millis() > next_check) { MS_PROF("timeouts", checkTimeouts()); next_check = millis() + 500; }
  t = millis(); MS_PROF("mscmd", MSCmd::loop()); MS_PROF("scopes", MSScopes::loop()); MS_PROF("sos", MSUI::sos_loop()); MSBoard::secAdd(MSBoard::SEC_CMD, millis() - t);
  MSBoard::g_step = "console"; MSConsole::loop();   // not timed: console commands (page, shot) are diagnostics   // one companion request at a time
  MSBoard::g_step = "uplink"; t = millis(); MSUplink::loop(); MSBoard::secAdd(MSBoard::SEC_UPLINK, millis() - t);
  MSBoard::g_step = "tcp+inbox"; t = millis(); MSTcp::loop(); MSInbox::loop(); MSBoard::secAdd(MSBoard::SEC_TCP, millis() - t);
  MSBoard::g_step = "drive"; t = millis(); MSDrive::loop(millis()); MSBoard::secAdd(MSBoard::SEC_DRIVE, millis() - t);
  if (_ch_listen_until && (int32_t)(millis() - _ch_listen_until) > 0) { _ch_listen_until = 0; MSUplink::setTapForced(false, 2); }
  MSBoard::g_step = "save"; t = millis(); xSaveIfDue(); pSaveIfDue(); storeCheck(); if (_reads_dirty_ms && millis() - _reads_dirty_ms > 1000) saveReads(); MSBoard::secAdd(MSBoard::SEC_SAVE, millis() - t);
  MSBoard::g_step = "ui"; t = millis(); MSUI::loop(); MSBoard::secAdd(MSBoard::SEC_UI, millis() - t);
  prev_end = millis();
}

// A repeater re-sending one of our channel messages: same encrypted payload, so decrypt it with the channel key and match
// the timestamp and text against what we sent in the last 2 minutes. Counts repeats like the phone app ("heard N repeats").
void UITask::onRawRx(const uint8_t* raw, size_t len, int8_t snr4) {
  if (len < 4 || len > 255) return;
  mesh::Packet pk;
  if (!pk.readFrom(raw, (uint8_t)len)) return;
  uint32_t now = millis();
  if (pk.getPayloadType() == PAYLOAD_TYPE_TXT_MSG && pk.isRouteFlood() && pk.payload_len > 2 + CIPHER_MAC_SIZE && pk.payload[1] == the_mesh.self_id.pub_key[0]) {
    for (int i = _msg_count - 1; i >= 0; i--) {   // our own direct message, passed on: the same packet, so its MAC is right for that contact
      const MSMessage* m = message(i);
      if (m->kind != MK_DM_OUT || !m->sent_ms || now - m->sent_ms > 120000UL || m->key[0] != pk.payload[0]) continue;
      ContactInfo* c = the_mesh.lookupContactByPubKey(m->key, 6);
      uint8_t plain[MAX_PACKET_PAYLOAD]; uint32_t ts;
      if (!c || mesh::Utils::MACThenDecrypt(c->getSharedSecret(the_mesh.self_id), plain, &pk.payload[2], pk.payload_len - 2) < 5) continue;
      memcpy(&ts, plain, 4);
      if (ts == msWireTs(m)) { pathOwn(m, pk, snr4); return; }
    }
  }
  if (pk.getPayloadType() != PAYLOAD_TYPE_GRP_TXT || pk.payload_len < PATH_HASH_SIZE + CIPHER_MAC_SIZE + CIPHER_BLOCK_SIZE) { pathHeard(pk, snr4); return; }
  for (int i = _msg_count - 1; i >= 0; i--) {
    MSMessage* m = (MSMessage*)message(i);
    if (!m || m->kind != MK_CH_OUT) continue;
    if (!m->sent_ms || now - m->sent_ms > 120000UL) continue;   // older sends can't be echoing any more. Not the end of
                                                                // the search: one from the phone (sent_ms 0) can stand after ours
    if (m->status != MS_SENT_FLOOD && m->status != MS_HEARD) continue;
    ChannelDetails d;
    if (!the_mesh.getChannel(m->key[0], d)) continue;
    if (memcmp(pk.payload, d.channel.hash, PATH_HASH_SIZE) != 0) continue;
    uint8_t plain[MAX_PACKET_PAYLOAD];
    int n = mesh::Utils::MACThenDecrypt(d.channel.secret, plain, &pk.payload[PATH_HASH_SIZE], pk.payload_len - PATH_HASH_SIZE);
    if (n <= 5) continue;
    uint32_t ts; memcpy(&ts, plain, 4);
    if (ts != msWireTs(m)) continue;
    plain[n < (int)sizeof(plain) ? n : (int)sizeof(plain) - 1] = 0;
    const char* body = strstr((const char*)&plain[5], ": ");
    if (!body || strncmp(body + 2, m->text, strlen(m->text)) != 0) continue;
    if (m->status != MS_HEARD) { m->status = MS_HEARD; m->hops = 0; m->snr4 = snr4; }
    if (m->hops < 255) m->hops++;
    if (MSMsgX* x = xFor(m->id)) {
      if (x->nrep < MSX_REPS) {
        MSRepeat& r = x->rep[x->nrep];
        uint8_t hsz = pk.getPathHashSize(), cnt = pk.getPathHashCount();
        r.hsz = hsz > 3 ? 3 : hsz; r.hops = cnt;
        if (cnt) memcpy(r.hop, &pk.path[(cnt - 1) * hsz], r.hsz);   // the repeater we heard it from
        r.snr4 = snr4; r.rssi = MSUplink::lastRawRssi();
        uint32_t dt = (millis() - m->sent_ms) / 100; r.dt100 = dt > 65535 ? 65535 : (uint16_t)dt;
      }
      if (x->nrep < 255) x->nrep++;
      _x_dirty_ms = millis() | 1;
    }
    pathOwn(m, pk, snr4);
    m->timeout_ms = m->hops;   // saved with the update record (unused for channel sends)
    if (snr4 > m->snr4) m->snr4 = snr4;
    persistUpdate(*m);
    _seq++;
    MSUI::onEvent(MSUI::EV_MESSAGE);
    return;
  }
  pathHeard(pk, snr4);
}

// ------------------------------------------------------------------ MeshCore 1.19 replacements
static int ms_sort_by_recent(const void* a, const void* b) {
  uint32_t ta = ((const AdvertPath*) a)->recv_timestamp, tb = ((const AdvertPath*) b)->recv_timestamp;
  return ta < tb ? 1 : (ta > tb ? -1 : 0);
}

int UITask::getRecentlyHeard(AdvertPath dest[], int max_num) {
  if (!_recent) return 0;
  if (max_num > RECENT_N) max_num = RECENT_N;
  AdvertPath tmp[RECENT_N];
  memcpy(tmp, _recent, sizeof(tmp));
  qsort(tmp, RECENT_N, sizeof(tmp[0]), ms_sort_by_recent);
  int n = 0;
  for (int i = 0; i < max_num; i++) dest[n++] = tmp[i];
  return n;
}

bool UITask::sendAdvert() {   // zero-hop self advert, as MeshCore 1.18 MyMesh::advert()
  NodePrefs* p = the_mesh.getNodePrefs();
  mesh::Packet* pkt = (p->advert_loc_policy == ADVERT_LOC_NONE)
      ? the_mesh.createSelfAdvert(p->node_name)
      : the_mesh.createSelfAdvert(p->node_name, ::sensors.node_lat, ::sensors.node_lon);
  if (!pkt) return false;
  the_mesh.sendZeroHop(pkt);
  return true;
}
