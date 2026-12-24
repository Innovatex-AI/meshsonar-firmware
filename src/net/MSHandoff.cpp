// MeshSonar BLE hand-off: see MSHandoff.h and docs/handoff-protocol.md.
#include "MSRoute.h"
#include "MSInbox.h"
#include "MSInboxCore.h"
#include "MSMsgSync.h"
#include "MSMsgSyncCore.h"
#include "MSHandoff.h"
#include "MSMapDl.h"    // Wi-Fi map download (same partition)
#include "MSUplink.h"
#include "MSJournal.h"
#include "MSWifi.h"
#include "MSOta.h"
#include "../ui/MSMapIndex.h"
#include "../board/MSSd.h"
#include <helpers/MultiSerialInterface.h>
#include <WiFi.h>
#include <SPIFFS.h>
#include <FS.h>
#include <esp_partition.h>
#include <esp_heap_caps.h>
#include <mbedtls/sha256.h>

namespace MSWeb { void open(uint16_t minutes); bool isOpen(); bool running(); uint16_t minutesLeft(); bool busy(); }

namespace MSHandoff {

enum : uint8_t {
  CMD_BK_INFO = 0xE0, CMD_BK_GET = 0xE1, CMD_BK_ACK = 0xE2, CMD_WEB_OPEN = 0xE3,
  CMD_FX_BEGIN = 0xE4, CMD_FX_DATA = 0xE5, CMD_FX_END = 0xE6, CMD_FX_ABORT = 0xE7,
  PUSH_BK_INFO_RESP = 0xE8, PUSH_BK_REC = 0xE9, PUSH_BK_DONE = 0xEA, PUSH_WEB_INFO = 0xEB,
  PUSH_FX_STATUS = 0xEC, PUSH_FX_DATA = 0xED, PUSH_LIVE_REC = 0xEE,
};
static const size_t FRAME_MAX = 176, REC_HDR = 25, PART_MAX = FRAME_MAX - REC_HDR;   // 151 raw bytes per part
static const uint32_t PUSH_GAP_MS = 70;   // the stock BLE link sends one queued frame per 60 ms: leave its queue room
#ifdef MS_BLE_NIMBLE
static const uint32_t FX_GAP_MS = 15;     // NimBLE: paced, and isWriteBusy keeps 1/3 of its queue free for MeshCore frames
#else
static const uint32_t FX_GAP_MS = 70;
#endif

static inline void put16(uint8_t* p, uint16_t v) { p[0] = v; p[1] = v >> 8; }
static inline void put32(uint8_t* p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
static inline uint16_t get16(const uint8_t* p) { return p[0] | (p[1] << 8); }
static inline uint32_t get32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }

// ================================================================== file transfer (docs/handoff-protocol.md "File transfer")
// Map pack, firmware (.bin) upload and packet-log download over the same link. Runs in the Arduino loop task (the
// decorator's checkRecvFrame); buffers are in PSRAM, flash is written one 4 KB sector at a time.
enum : uint8_t { FX_MAP = 1, FX_FW = 2, FX_LOG = 3 };
enum : uint8_t { FS_IDLE = 0, FS_READY = 1, FS_RECV = 2, FS_VERIFY = 3, FS_DONE = 4, FS_ERROR = 5 };
enum : uint8_t {
  FE_OK = 0, FE_BUSY = 1, FE_BAD_REQUEST = 2, FE_TOO_LARGE = 3, FE_BAD_FILE = 4, FE_SHA = 5, FE_WRITE = 6, FE_NO_SPACE = 7,
  FE_ABORTED = 8, FE_TIMEOUT = 9, FE_LOG_CHANGED = 10, FE_INVALID = 11, FE_MEMORY = 12, FE_INCOMPLETE = 13,
};
static const size_t FX_DATA_HDR = 5, FX_DATA_MAX = 170 - FX_DATA_HDR;   // FX_DATA frames are at most 170 bytes: 165 data bytes (app PROTOCOL.md s18)
static const uint32_t FX_SECTOR = 4096, FX_ACK_EVERY = 4096;
static const uint32_t FX_IDLE_ABORT_MS = 10UL * 60UL * 1000UL;   // a partial upload nobody resumes is dropped after 10 min
static const char* SD_PACK = "/maps/map.msmp";   // MSMapPack.cpp
static const char* SD_TMP = "/maps/map.tmp";

static void* ps_malloc_(size_t n) {
  void* p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  return p ? p : heap_caps_malloc(n, MALLOC_CAP_8BIT);
}

struct Fx {
  uint8_t kind = 0, state = FS_IDLE, err = FE_OK;
  uint32_t total = 0, off = 0, acked = 0;     // off: upload = bytes received in order; download = next byte to send
  uint8_t sha[32];
  uint16_t chunk = FX_DATA_MAX;
  uint8_t* buf = nullptr;                     // 4 KB staging (upload) / read-ahead (download), PSRAM
  uint8_t* head = nullptr;                    // map pack in flash: first sector, written last (after the checks)
  uint32_t buf_base = 0, buf_n = 0, head_n = 0;
  mbedtls_sha256_context ctx; bool ctx_on = false;
  uint32_t last_rx = 0, gap_ms = 0; bool gap_sent = false;
  const esp_partition_t* part = nullptr; uint32_t erased = 0; bool to_sd = false; File sdf;
  uint32_t old_sz = 0, bin_sz = 0;            // log snapshot
  bool status_due = false, commit_due = false, restart = false, pack_changed = false, result_due = false, ota_on = false;
  char msg[96] = "";                          // goes out with the next FX_STATUS
  char result[96] = "";                       // the outcome, for the radio's screen
};
static Fx fx;
static bool fx_link = false;   // the Bluetooth link is up (a paused upload shows no banner)

static bool fx_upload() { return fx.kind == FX_MAP || fx.kind == FX_FW; }
static bool fx_open() { return fx.state == FS_READY || fx.state == FS_RECV || fx.state == FS_VERIFY; }

static void fx_status(const char* fmt = nullptr, ...) {
  if (fmt) { va_list ap; va_start(ap, fmt); vsnprintf(fx.msg, sizeof(fx.msg), fmt, ap); va_end(ap); }
  fx.status_due = true;
}

static void fx_result(const char* m) { snprintf(fx.result, sizeof(fx.result), "%s", m); fx.result_due = true; }
static void fx_ota_abort() { if (fx.ota_on) { fx.ota_on = false; MSOta::bleAbort(); } }

static void fx_close_storage(bool keep) {
  if (fx.ctx_on) { mbedtls_sha256_free(&fx.ctx); fx.ctx_on = false; }
  if (fx.to_sd && fx.sdf) {
    MSSd::lock(); fx.sdf.close();
    if (!keep && MSSd::fs()) MSSd::fs()->remove(SD_TMP);
    MSSd::unlock();
  }
  fx.to_sd = false; fx.part = nullptr;
}

static void fx_fail(uint8_t err, const char* fmt, ...) {
  va_list ap; va_start(ap, fmt); vsnprintf(fx.msg, sizeof(fx.msg), fmt, ap); va_end(ap);
  fx_ota_abort();
  if (fx.kind == FX_MAP && fx.erased) fx.pack_changed = true;   // the old pack may be gone: the map tries to open whatever is there
  fx_close_storage(false);
  fx.state = FS_ERROR; fx.err = err; fx.commit_due = false; fx.buf_n = 0;
  fx.status_due = true; fx_result(fx.msg);
  Serial.printf("FX error %u: %s\n", err, fx.msg);
}

static void fx_free_bufs() {
  if (fx.buf) { heap_caps_free(fx.buf); fx.buf = nullptr; }
  if (fx.head) { heap_caps_free(fx.head); fx.head = nullptr; }
}

// ---------------------------------------------------------------- upload: storage
static bool fx_flush() {   // fx.buf[0..buf_n) belongs at file offset buf_base
  if (!fx.buf_n) return true;
  char e[120];
  if (fx.kind == FX_FW) {
    if (!MSOta::bleWrite(fx.buf, fx.buf_n, e, sizeof(e))) { fx.ota_on = false; fx_fail(strstr(e, "write") ? FE_WRITE : FE_BAD_FILE, "%s", e); return false; }
  } else if (fx.to_sd) {
    MSSd::lock();
    size_t w = fx.sdf.write(fx.buf, fx.buf_n);
    MSSd::unlock();
    if (w != fx.buf_n) { fx_fail(FE_WRITE, "Could not write to the microSD card."); return false; }
  } else if (fx.buf_base == 0) {   // first sector: kept until the pack is checked (a partial pack never looks valid)
    memcpy(fx.head, fx.buf, fx.buf_n); fx.head_n = fx.buf_n;
  } else {
    uint32_t end = fx.buf_base + fx.buf_n;
    while (fx.erased < end) {
      if (esp_partition_erase_range(fx.part, fx.erased, FX_SECTOR) != ESP_OK) { fx_fail(FE_WRITE, "Flash erase failed."); return false; }
      fx.erased += FX_SECTOR;
    }
    if (esp_partition_write(fx.part, fx.buf_base, fx.buf, fx.buf_n) != ESP_OK) { fx_fail(FE_WRITE, "Flash write failed."); return false; }
  }
  fx.buf_base += fx.buf_n; fx.buf_n = 0;
  return true;
}

static void fx_begin_upload(uint8_t kind, uint32_t size, const uint8_t* sha, uint16_t chunk) {
  bool zero = true; for (int i = 0; i < 32; i++) if (sha[i]) zero = false;
  // resume: same file, the partial transfer is still here
  if (fx_open() && fx.kind == kind && fx.total == size && memcmp(fx.sha, sha, 32) == 0 && fx.state != FS_VERIFY) {
    fx.state = FS_RECV; fx.last_rx = millis(); fx.gap_sent = false;
    fx_status("Resuming at %lu of %lu bytes", (unsigned long)fx.off, (unsigned long)fx.total);
    return;
  }
  bool changed = fx.pack_changed;
  if (fx_open()) {   // a different file: the old partial one is dropped
    fx_ota_abort();
    if (fx.kind == FX_MAP && fx.erased) changed = true;
    fx_close_storage(false);
  }
  fx_free_bufs();
  fx = Fx();
  fx.pack_changed = changed;
  fx.kind = kind; fx.total = size; memcpy(fx.sha, sha, 32);
  fx.chunk = chunk && chunk <= FX_DATA_MAX ? chunk : FX_DATA_MAX;
  fx.last_rx = millis();
  if (zero || size == 0) { fx_fail(FE_BAD_REQUEST, "Uploads need the file size and its SHA-256."); return; }
  fx.buf = (uint8_t*)ps_malloc_(FX_SECTOR);
  if (!fx.buf) { fx_fail(FE_MEMORY, "Not enough memory for the transfer."); return; }
  if (kind == FX_FW) {
    char e[120];
    if (!MSOta::bleBegin(size, sha, e, sizeof(e))) { fx_fail(strstr(e, "busy") ? FE_BUSY : FE_TOO_LARGE, "%s", e); return; }
    fx.ota_on = true;
  } else {
    if (MSWeb::busy() || MSMapDl::working()) { fx_fail(FE_BUSY, "A map pack is being loaded over Wi-Fi."); return; }
    fx.part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, (esp_partition_subtype_t)0x40, "maps");
    uint32_t room = fx.part ? fx.part->size : 0;
    if (size > room) {
      fs::FS* f = MSSd::fs();
      uint64_t free_b = MSSd::totalBytes() > MSSd::usedBytes() ? MSSd::totalBytes() - MSSd::usedBytes() : 0;
      if (!f || free_b < (uint64_t)size + 65536) {
        fx_fail(FE_TOO_LARGE, "The pack is larger than the map space (%u KB)%s.", (unsigned)(room / 1024), MSSd::present() ? " and the card has no room" : "");
        return;
      }
      MSSd::lock();
      f->mkdir("/maps");
      f->remove(SD_TMP);
      fx.sdf = f->open(SD_TMP, FILE_WRITE);
      MSSd::unlock();
      if (!fx.sdf) { fx_fail(FE_WRITE, "Could not create the file on the microSD card."); return; }
      fx.to_sd = true; fx.part = nullptr;
    } else {
      fx.head = (uint8_t*)ps_malloc_(FX_SECTOR);
      if (!fx.head) { fx_fail(FE_MEMORY, "Not enough memory for the transfer."); return; }
      // the old pack's first sector goes now: the map is closed while this runs, and a partial pack never opens
      if (esp_partition_erase_range(fx.part, 0, FX_SECTOR) != ESP_OK) { fx_fail(FE_WRITE, "Flash erase failed."); return; }
      fx.erased = FX_SECTOR;
    }
  }
  mbedtls_sha256_init(&fx.ctx); mbedtls_sha256_starts_ret(&fx.ctx, 0); fx.ctx_on = true;
  fx.state = FS_RECV;
  Serial.printf("FX upload kind %u, %lu bytes%s\n", kind, (unsigned long)size, fx.to_sd ? " (to the microSD card)" : "");
  fx_status(kind == FX_FW ? "Ready for the firmware" : fx.to_sd ? "Ready for the map pack (microSD card)" : "Ready for the map pack");
}

static void fx_upload_data(const uint8_t* f, size_t n) {
  if (n < FX_DATA_HDR || fx.state != FS_RECV) { if (!fx.gap_sent) { fx.gap_sent = true; fx_status(); } return; }
  uint32_t off = get32(f + 1);
  const uint8_t* d = f + FX_DATA_HDR; size_t len = n - FX_DATA_HDR;
  uint32_t now = millis();
  fx.last_rx = now;
  if (off != fx.off) {   // a frame was lost (or repeated): tell the app where to go on from, once a second at most
    if (!fx.gap_sent || now - fx.gap_ms > 1000) { fx.gap_sent = true; fx.gap_ms = now; fx_status("Resend from %lu", (unsigned long)fx.off); }
    return;
  }
  fx.gap_sent = false;
  if ((uint64_t)off + len > fx.total) { fx_fail(FE_TOO_LARGE, "More data than the stated size."); return; }
  if (off == 0 && fx.kind == FX_MAP && (len < 4 || memcmp(d, "MSMP", 4) != 0)) { fx_fail(FE_BAD_FILE, "Not a MeshSonar map pack."); return; }
  if (off == 0 && fx.kind == FX_FW && (len < 1 || d[0] != 0xE9)) { fx_fail(FE_BAD_FILE, "Not an ESP32 firmware image (.bin)."); return; }
  mbedtls_sha256_update_ret(&fx.ctx, d, len);
  while (len) {
    size_t take = FX_SECTOR - fx.buf_n; if (take > len) take = len;
    memcpy(fx.buf + fx.buf_n, d, take);
    fx.buf_n += take; d += take; len -= take; fx.off += take;
    if (fx.buf_n == FX_SECTOR && !fx_flush()) return;
  }
  if (fx.off - fx.acked >= FX_ACK_EVERY || fx.off == fx.total) fx_status();
}

static void fx_commit() {   // after FX_END with every byte here; the VERIFY status went out first
  if (!fx_flush()) return;
  uint8_t d[32];
  mbedtls_sha256_finish_ret(&fx.ctx, d); mbedtls_sha256_free(&fx.ctx); fx.ctx_on = false;
  if (memcmp(d, fx.sha, 32) != 0) { fx_fail(FE_SHA, "SHA-256 does not match: the file was damaged on the way. Send it again."); return; }
  if (fx.kind == FX_FW) {
    char e[120];
    fx.ota_on = false;
    if (!MSOta::bleFinish(fx.restart, e, sizeof(e))) { fx_fail(FE_INVALID, "%s", e); return; }
    snprintf(fx.msg, sizeof(fx.msg), fx.restart ? "Firmware installed. Restarting now." : "Firmware installed. Restart the radio to start it.");
  } else {
    MSMapIndex::Header hd;
    uint8_t h[256];
    bool ok;
    if (fx.to_sd) {
      MSSd::lock();
      fx.sdf.close();
      File r = MSSd::fs()->open(SD_TMP, FILE_READ);
      ok = r && r.read(h, sizeof(h)) == sizeof(h);
      if (r) r.close();
      MSSd::unlock();
      ok = ok && MSMapIndex::parseHeader(h, fx.total, hd) && MSMapIndex::indexFits(hd);
      if (!ok) { fx_fail(FE_INVALID, "The map pack header is not valid."); return; }
      MSSd::lock();
      MSSd::fs()->remove(SD_PACK);
      ok = MSSd::fs()->rename(SD_TMP, SD_PACK);
      MSSd::unlock();
      if (!ok) { fx_fail(FE_WRITE, "Could not rename the pack on the microSD card."); return; }
      fx.to_sd = false;
      // the flash pack wins over the card's (MSMapPack::open): clear it so the new, larger pack is used
      const esp_partition_t* p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, (esp_partition_subtype_t)0x40, "maps");
      if (p) esp_partition_erase_range(p, 0, FX_SECTOR);
    } else {
      ok = fx.head_n >= 256 && MSMapIndex::parseHeader(fx.head, fx.part->size, hd) && MSMapIndex::indexFits(hd) && hd.total <= fx.total;
      if (!ok) { fx_fail(FE_INVALID, "The map pack header is not valid."); return; }
      if (esp_partition_write(fx.part, 0, fx.head, fx.head_n) != ESP_OK) { fx_fail(FE_WRITE, "Flash write failed."); return; }
    }
    fx.pack_changed = true;
    snprintf(fx.msg, sizeof(fx.msg), "Map pack loaded: %s, %d tiles.", hd.name, hd.count);
  }
  fx.state = FS_DONE; fx.err = FE_OK; fx.status_due = true; fx_result(fx.msg);
  fx_close_storage(true);
  fx_free_bufs();
  Serial.printf("FX done: %s\n", fx.msg);
}

// ---------------------------------------------------------------- download: the packet log
// Streamed from the journal (MSJournal, partition "mslog") in the old "mslog-v1" byte format, oldest record first, so
// the app's offline analyzer reads it unchanged.
static void fx_begin_log() {
  if (fx_open() && fx_upload()) { fx.err = FE_BUSY; fx_status("An upload is running: send FX_ABORT first."); return; }
  bool changed = fx.pack_changed;
  fx_close_storage(false); fx_free_bufs();
  fx = Fx();
  fx.pack_changed = changed;
  fx.kind = FX_LOG; fx.last_rx = millis();
  fx.total = MSJournal::exportBegin();
  fx.buf = (uint8_t*)ps_malloc_(FX_SECTOR);
  if (!fx.buf) { fx_fail(FE_MEMORY, "Not enough memory for the transfer."); return; }
  fx.state = fx.total ? FS_READY : FS_DONE;   // READY (total = log size) goes out first, then the data from offset 0
  fx_status(fx.total ? "Sending the packet log" : "The packet log is empty");
  Serial.printf("FX log download %lu bytes\n", (unsigned long)fx.total);
}

static bool fx_fill() {   // read-ahead at fx.off
  uint32_t want = fx.total - fx.off; if (want > FX_SECTOR) want = FX_SECTOR;
  int got = MSJournal::exportRead(fx.off, fx.buf, want);
  if (got < 0) { fx.buf_n = 0; return false; }   // the journal is busy: next round
  if ((uint32_t)got != want) { fx_fail(FE_LOG_CHANGED, "The log changed during the download. Start it again."); return false; }
  fx.buf_base = fx.off; fx.buf_n = want;
  return true;
}

// ---------------------------------------------------------------- public (UI)
bool mapBusy() { return fx.kind == FX_MAP && fx_open(); }
bool takePackChanged() { if (fx.pack_changed && !mapBusy() && !MSWeb::busy()) { fx.pack_changed = false; return true; } return false; }
bool active() { return fx_open() && (fx.kind != FX_LOG || fx.state == FS_RECV); }
int  progress() { return fx.total ? (int)((uint64_t)fx.off * 100 / fx.total) : 0; }
bool progressText(char* out, size_t n) {
  if (!active() || !fx_link) return false;
  const char* what = fx.kind == FX_MAP ? "Receiving map pack" : fx.kind == FX_FW ? "Receiving firmware" : "Sending packet log";
  if (fx.state == FS_VERIFY) snprintf(out, n, "Checking the %s...", fx.kind == FX_MAP ? "map pack" : "firmware");
  else snprintf(out, n, "%s %d%%", what, progress());
  return true;
}
bool takeResult(char* out, size_t n) {
  if (!fx.result_due) return false;
  fx.result_due = false;
  snprintf(out, n, "%s", fx.result);
  return true;
}

class Decorator : public BaseSerialInterface {
public:
  BaseSerialInterface* in = nullptr;

  void enable() override { in->enable(); }
  void disable() override { in->disable(); reset(); MSUplink::setPhoneLive(false); }
  bool isEnabled() const override { return in->isEnabled(); }
  bool isConnected() const override { return in->isConnected(); }
  void loop() override { in->loop(); }
  bool isWriteBusy() const override { return in->isWriteBusy(); }
  size_t writeFrame(const uint8_t src[], size_t len) override {
    if (len && !MSRoute::deliver(this, src)) return len;   // a reply to another link's command (MSRoute)
    size_t w = in->writeFrame(src, len);
    MSInbox::onWrite(this, src, len, w == len);
    MSMsgSync::onWrite(this, src, len);
    return w;
  }

  size_t checkRecvFrame(uint8_t dest[]) override {
    fx_tick();
    fx_link = in->isConnected();
    // While a file transfer runs, a round takes several frames (each inner call also sends one queued notification on
    // NimBLE), up to a small time budget; a MeshCore command is passed through at once, as always.
    int rounds = active() ? 8 : 1;
    uint32_t t0 = millis();
    for (int i = 0; i < rounds; i++) {
      size_t n = in->checkRecvFrame(dest);   // (the stock BLE link also sends its queued frames from here)
      if (n > 0 && dest[0] >= CMD_BK_INFO && dest[0] <= CMD_FX_ABORT) { ms_session = true; handle(dest, n); n = 0; }
      else if (n > 0 && MSMsgSync::onCommand(this, dest, n)) n = 0;   // chat history (docs/message-history.md)
      else if (n > 0) {
        size_t r = MSInbox::onCommand(this, dest, n, inbox_reply);   // SYNC_NEXT_MESSAGE: answered from the saved inbox
        if (r) { if (in->writeFrame(inbox_reply, r) != r) MSInbox::writeFailed(this); return 0; }
        MSRoute::onCommand(this, dest[0]); return n;   // a MeshCore command: it replies this round, we wait
      }
      if (!in->isConnected()) { MSInbox::writeFailed(this); reset(); was_web = false; if (MSUplink::phoneLive()) MSUplink::setPhoneLive(false); fx_link_lost(); return 0; }
      pump();
      if (millis() - t0 > 12) break;
    }
    return 0;
  }

private:
  uint8_t inbox_reply[MSInboxCore::FRAME_CAP];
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
  // hand off v2: live record pushes
  bool v2 = false;
  uint32_t live_seq = 0;
  MSUplink::HandRec lrec;
  bool have_live = false;
  uint8_t lpart = 0, lparts = 0;

  // S8: MeshSonar frames go only to a link that sent a MeshSonar command (0xE0-0xE7) in this connection. The official
  // MeshCore app (or any other companion) never asked for WEB_INFO and must never get one unasked.
  bool ms_session = false;

  void reset() { MSMsgSync::linkLost(this); ms_session = false; st = IDLE; out_len = 0; have_rec = false; done_due = false; info_due = false; web_due = false; v2 = false; have_live = false; }

  bool fx_turn = false;          // FX and the backlog take turns when both have frames

  void fx_tick() {
    if (fx_upload() && fx.state == FS_RECV && millis() - fx.last_rx > FX_IDLE_ABORT_MS)
      fx_fail(FE_TIMEOUT, "The transfer stopped for 10 minutes and was dropped.");
  }
  void fx_link_lost() {   // uploads wait for a resume (FX_BEGIN, same file); a download stops
    if (fx.kind == FX_LOG && fx_open()) { fx.state = FS_IDLE; fx_free_bufs(); }
    fx.status_due = false;
  }

  bool fx_frame() {   // builds the next FX frame into out; false when none is due
    if (fx.status_due) {
      fx.status_due = false;
      out[0] = PUSH_FX_STATUS; out[1] = fx.kind; out[2] = fx.state;
      put32(out + 3, fx.off); put32(out + 7, fx.total); out[11] = fx.err;
      size_t m = strnlen(fx.msg, FRAME_MAX - 12);
      memcpy(out + 12, fx.msg, m); out_len = 12 + m;
      if (fx_upload()) fx.acked = fx.off;
      if (fx.kind == FX_LOG && fx.state == FS_READY) fx.state = FS_RECV;   // stream after the READY status
      fx.msg[0] = 0;
      return true;
    }
    if (fx.commit_due) { fx.commit_due = false; fx_commit(); return fx_frame(); }
    if (fx.kind == FX_LOG && fx.state == FS_RECV) {
      if (fx.off >= fx.total) { fx.state = FS_DONE; fx_free_bufs(); fx_status("Packet log sent: %lu bytes", (unsigned long)fx.total); return fx_frame(); }
      if (fx.off < fx.buf_base || fx.off >= fx.buf_base + fx.buf_n) { if (!fx_fill()) return fx.state == FS_RECV ? false : fx_frame(); }   // busy journal: next round
      uint32_t take = fx.buf_base + fx.buf_n - fx.off; if (take > fx.chunk) take = fx.chunk;
      out[0] = PUSH_FX_DATA; put32(out + 1, fx.off);
      memcpy(out + FX_DATA_HDR, fx.buf + (fx.off - fx.buf_base), take);
      out_len = FX_DATA_HDR + take; fx.off += take;
      return true;
    }
    return false;
  }

  bool try_push() {   // true when nothing waits
    if (!out_len) return true;
    uint32_t gap = (out[0] == PUSH_FX_DATA || out[0] == PUSH_FX_STATUS || out[0] == MSMsgSyncCore::PUSH_REC) ? FX_GAP_MS : PUSH_GAP_MS;
    if (millis() - last_push < gap || in->isWriteBusy()) return false;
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
        if (n >= 2 && f[1] >= 2) {
          // v2 app (journal + ack): every packet stays in the backlog until the app acks it, and each new one is pushed
          // at once as PUSH_LIVE_REC with the radio's seq and time. A packet published live and later from the backlog
          // carries the same timestamp, so the server's key drops the second copy. Nothing is lost while the app is in
          // the background.
          if (!v2) live_seq = MSUplink::newestSeq();
          v2 = true;
          MSUplink::setPhoneLive(false);
        } else {
          // v1 app (0.49 and older): it publishes LOG_RX live itself, so records heard now are not backlog
          v2 = false;
          MSUplink::setPhoneLive(MSUplink::shareMode() == MSUplink::SHARE_HANDOFF);
        }
        break;
      case CMD_BK_GET: {
        if (n < 6) break;
        uint32_t from = get32(f + 1); get_from = from;
        Serial.printf("HANDOFF get from %lu max %u\n", (unsigned long)from, f[5]);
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
      case CMD_FX_BEGIN: {
        if (n < 40) { fx.err = FE_BAD_REQUEST; fx_status("FX_BEGIN is 40 bytes."); break; }
        uint8_t kind = f[1];
        uint32_t size = get32(f + 2);
        uint16_t chunk = get16(f + 38);
        if (kind == FX_MAP || kind == FX_FW) fx_begin_upload(kind, size, f + 6, chunk);
        else if (kind == FX_LOG) { fx_begin_log(); if (chunk && chunk <= FX_DATA_MAX) fx.chunk = chunk; }
        else { fx.err = FE_BAD_REQUEST; fx_status("Unknown transfer kind %u.", kind); }
        break;
      }
      case CMD_FX_DATA:
        if (fx.kind == FX_LOG) {   // download: an offset alone moves the stream (resume after a reconnect)
          if (n >= 5 && fx.state == FS_RECV) { uint32_t o = get32(f + 1); fx.off = o < fx.total ? o : fx.total; }
          else if (n >= 5 && fx.state == FS_DONE && get32(f + 1) < fx.total) { fx.off = get32(f + 1); fx.state = FS_RECV; if (!fx.buf) fx.buf = (uint8_t*)ps_malloc_(FX_SECTOR); fx.buf_n = 0; if (!fx.buf) fx_fail(FE_MEMORY, "Not enough memory for the transfer."); }
          break;
        }
        fx_upload_data(f, n);
        break;
      case CMD_FX_END:
        if (fx.kind == FX_LOG) { if (fx_open() || fx.state == FS_DONE) { fx.state = FS_IDLE; fx_free_bufs(); } fx_status(); break; }
        if (fx.state != FS_RECV) { fx_status(); break; }   // repeats the last state (done, error) for a lost reply
        if (fx.off != fx.total) { fx.err = FE_INCOMPLETE; fx_status("Incomplete: %lu of %lu bytes. Send from %lu.", (unsigned long)fx.off, (unsigned long)fx.total, (unsigned long)fx.off); fx.err = FE_OK; break; }
        fx.restart = n >= 2 && f[1] == 1;
        fx.state = FS_VERIFY; fx.commit_due = true;
        fx_status(fx.kind == FX_FW ? "Checking the firmware" : "Checking the map pack");
        break;
      case CMD_FX_ABORT:
        if (fx_open()) {
          fx_ota_abort();
          if (fx.kind == FX_MAP && fx.erased) fx.pack_changed = true;
          fx_close_storage(false);
          if (fx_upload()) fx_result("Transfer stopped.");
          fx.state = FS_IDLE; fx.err = FE_ABORTED; fx.commit_due = false; fx_free_bufs();
          fx_status("Stopped.");
        } else fx_status();
        break;
    }
  }

  // BK_REC layout (docs/handoff-protocol.md), also used for PUSH_LIVE_REC
  void rec_frame(uint8_t code, const MSUplink::HandRec& r, uint8_t pt, uint8_t pts) {
    size_t off = (size_t)pt * PART_MAX, take = r.len > off ? r.len - off : 0;
    if (take > PART_MAX) take = PART_MAX;
    out[0] = code; put32(out + 1, r.seq); put32(out + 5, r.ts); put16(out + 9, r.ms);
    put32(out + 11, (uint32_t)r.lat); put32(out + 15, (uint32_t)r.lon);
    out[19] = (uint8_t)r.snr4; out[20] = (uint8_t)r.rssi; out[21] = r.kind; out[22] = pt; out[23] = pts; out[24] = r.len;
    if (take) memcpy(out + REC_HDR, r.raw + off, take);
    out_len = REC_HDR + take;
  }

  void info_resp(uint32_t oldest_ts) {
    out[0] = PUSH_BK_INFO_RESP;
    put32(out + 1, MSUplink::phonePending()); put32(out + 5, oldest_ts);
    put32(out + 9, MSUplink::pendingFirst()); put32(out + 13, MSUplink::pendingLast());
    uint8_t m = MSUplink::shareMode();   // bitmask: 0x01 radio uploads over its own Wi-Fi, 0x02 hand off to the phone
    out[17] = m == MSUplink::SHARE_HANDOFF ? 0x03 : m == MSUplink::SHARE_LIVE ? 0x01 : 0x00;
    // optional tail: the radio's MeshSonar region code (IATA, 3 ASCII) so the app publishes to the right topic even
    // when the phone has no region picked; older apps ignore the extra bytes
    const char* ia = MSUplink::iata();
    memcpy(out + 18, ia && strlen(ia) == 3 ? ia : "\0\0\0", 3);
    out[21] = 2;   // hand-off protocol version this radio speaks (2: journal + live records); older apps ignore it
    out_len = 22;
  }

  void pump() {
    if (!try_push()) return;
    // file transfer frames go between whole backlog records, taking turns with the backlog when both have work
    if (!have_rec && (fx_turn || st == IDLE) && fx_frame()) { fx_turn = false; try_push(); return; }
    fx_turn = true;
    if ((out_len = MSMsgSync::next(this, out)) != 0) { try_push(); return; }   // chats before the packet backlog
    if (!have_rec) {   // between records: web server state (asked for, or it came up / went down)
      bool on = MSWeb::running() && MSWifi::connected();
      if (web_due || (ms_session && on != was_web)) { web_due = false; web_info(); return; }
    }
    if (v2 && st == IDLE && !info_due) {   // v2: push each new packet with its seq and time (whole record, all parts)
      if (!have_live && MSUplink::liveAfter(live_seq, lrec)) { have_live = true; lpart = 0; lparts = lrec.len ? (uint8_t)((lrec.len + PART_MAX - 1) / PART_MAX) : 1; }
      if (have_live) {
        rec_frame(PUSH_LIVE_REC, lrec, lpart, lparts);
        if (++lpart >= lparts) { have_live = false; live_seq = lrec.seq; }
        return;
      }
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
          if (r < 0) { done_due = true; if (sent == 0 && get_from <= MSUplink::pendingFirst()) MSUplink::handoffDropOrphans(); }
          else { have_rec = true; part = 0; parts = rec.len ? (uint8_t)((rec.len + PART_MAX - 1) / PART_MAX) : 1; }
        }
      }
      if (have_rec) {
        size_t off = (size_t)part * PART_MAX, take = rec.len > off ? rec.len - off : 0;
        if (take > PART_MAX) take = PART_MAX;
        (void)take;
        rec_frame(PUSH_BK_REC, rec, part, parts);
        if (++part >= parts) { have_rec = false; sent++; last_sent = rec.seq; }
        return;
      }
      if (done_due) {
        out[0] = PUSH_BK_DONE; put32(out + 1, last_sent); put32(out + 5, MSUplink::pendingAfter(last_sent ? last_sent : (get_from ? get_from - 1 : 0)));
        out_len = 9; done_due = false; st = IDLE;
        Serial.printf("HANDOFF done: sent %u, last %lu\n", sent, (unsigned long)last_sent);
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
  MSInbox::addLink(&deco);
  Serial.println("HANDOFF ready on the Bluetooth link");
}

}  // namespace MSHandoff
