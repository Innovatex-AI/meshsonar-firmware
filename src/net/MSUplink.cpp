#include "MSUplink.h"
#include "../board/MSBoard.h"
#include "MSWifi.h"
#include "MSCmd.h"
#include "MSToken.h"
#include "MSFsWriter.h"
#include "MSRoute.h"
#include "MSBrokers.h"
#include "MSPayload.h"
#include <helpers/MultiSerialInterface.h>
#include <helpers/BaseSerialInterface.h>
#include <target.h>
#include "MyMesh.h"
#include <SPIFFS.h>
#include <Preferences.h>
#include <esp_heap_caps.h>
#include <mqtt_client.h>
#include "MSTlsWdt.h"
extern "C" esp_err_t esp_crt_bundle_attach(void* conf);   // ESP-IDF bundle (Arduino's WiFiClientSecure shadows the header)
#include <mbedtls/platform.h>
#include <time.h>

extern MyMesh the_mesh;

namespace MSUplink {

// ------------------------------------------------------------------ settings
static bool cap_on = true, share_on = false, wd_on = false;
// share mode (NVS "smode"): SHARE_HANDOFF logs and uploads through the phone (BLE hand-off, MSHandoff) and in Wi-Fi batches
// (MQTT opened, backlog published, closed); SHARE_LIVE holds the persistent MQTT connection on Wi-Fi; SHARE_OFF shares nothing.
// share_on = mode != SHARE_OFF (records heard are marked shared).
static uint8_t share_mode = SHARE_HANDOFF;
static volatile bool phone_live = false;   // MSHandoff: the connected app did BK_INFO in Hand off mode and uploads live packets
static char iata_code[8] = "";        // the region code packets are filed under ("" = not known yet: nothing is sent)
static bool iata_explicit = false;     // set through the app API (setIata): used as given
// Region the uplink files packets under (0.4). Before 0.4 this defaulted to CMH, so radios outside Columbus published
// into Columbus. Now it is the MeshSonar region picked from the radio's position (or set by hand in Settings or by the
// app), and nothing is sent until one is known. A packet logged with a position outside that region's box (heard
// before a trip) is held, not filed under the wrong region; it expires with the 7-day backlog.
static float region_bb[4] = {0, 0, 0, 0};
static bool region_bb_ok = false, region_manual = false;
static char owner_hex[65] = "";      // MeshSonar account link: the owner radio key named in the login token ("" = not linked)
static char owner_name[33] = "";     // what the person called it when linking (display only)
static char state[80] = "Off";

static void load_prefs() {
  Preferences p;
  if (!p.begin("msup", true)) return;
  cap_on = p.getBool("cap", true);
  share_on = p.getBool("share", false);
  // first boot with share modes: a radio that had sharing off keeps it off; on (or a new radio) starts in Hand off
  if (p.isKey("smode")) share_mode = p.getUChar("smode", SHARE_HANDOFF);
  else share_mode = (p.isKey("share") && !share_on) ? SHARE_OFF : SHARE_HANDOFF;
  if (share_mode > SHARE_LIVE) share_mode = SHARE_HANDOFF;
  share_on = share_mode != SHARE_OFF;
  wd_on = p.getBool("wd", false);
  // Only an IATA set through the app (key "iatax") is kept: before 0.4 "iata" also held the CMH default.
  iata_explicit = p.isKey("iatax") && p.getBool("iatax", false);
  if (iata_explicit) { String s = p.getString("iata", ""); strncpy(iata_code, s.c_str(), sizeof(iata_code) - 1); }
  if (p.isKey("owner")) {   // (getString on a missing key logs an NVS error)
    String o = p.getString("owner", "");
    if (!MSToken::normalizeKey(o.c_str(), owner_hex)) owner_hex[0] = 0;
    String on = p.isKey("ownname") ? p.getString("ownname", "") : String("");
    strncpy(owner_name, on.c_str(), sizeof(owner_name) - 1);
  }
  p.end();
}

static void save_prefs() {
  Preferences p;
  if (!p.begin("msup", false)) return;
  p.putBool("cap", cap_on); p.putBool("share", share_on); p.putUChar("smode", share_mode); p.putBool("wd", wd_on); p.putString("iata", iata_code); p.putBool("iatax", iata_explicit);
  p.end();
}

// ------------------------------------------------------------------ records
struct Rec {
  uint32_t seq, ts;      // ts: RTC (UTC) seconds
  uint16_t ms;
  int32_t lat, lon;      // 1e-6 degrees, 0 = no fix
  int8_t snr4, rssi;
  uint8_t kind;          // 0 = packet, 1 = GPS point (2 = signal probe, written by older firmware; readers skip it)
  uint8_t shared;        // sharing was on when it was heard: it must reach MeshSonar (live or backlog)
  uint8_t len;
  uint8_t raw[184];
};
static int QMAX = 600;                   // live queue, in PSRAM: 200 on 2 MB boards (begin); the flash backlog keeps the rest
static Rec* queue = nullptr;
static volatile int q_head = 0, q_count = 0;
static portMUX_TYPE q_mux = portMUX_INITIALIZER_UNLOCKED;
static uint32_t next_seq = 1;
static uint32_t sent_ring[64]; static int sent_ring_i = 0;   // recently sent live (so a later log write does not mark them)
static uint32_t backlog_sent = 0;
// Hand off v2 (docs/handoff-protocol.md): the newest records heard in Hand off mode, so MSHandoff can push each one to the
// app at once (PUSH_LIVE_REC) while it also stays in the backlog until the app acks it. PSRAM, 16 records.
static const int RECENT_N = 16;
static Rec* recent = nullptr;
static int recent_w = 0, recent_n = 0;
struct Flight { int msg_id; uint32_t seq; uint32_t at; };
static Flight flight[16]; static int nflight = 0;
static volatile int ack_ring[32]; static volatile uint32_t ack_w = 0; static uint32_t ack_r = 0;
static uint32_t live_window_s = 3300;
static uint32_t boot_seq = 0;   // records logged before this boot cannot be in the (RAM) live queue
// Oldest backlog the server takes: 7 days (the ingest's backlog rule, meshsonar-infra PR #63, is live), less 10 minutes of
// margin for clock error. Console "bkmax N" changes it (saved).
static const uint32_t BACKLOG_MAX_DEFAULT = 7 * 86400 - 600;
static uint32_t backlog_max_s = BACKLOG_MAX_DEFAULT;

// counters
static uint32_t heard_total = 0, sent_total = 0, dropped = 0, logged = 0, gps_points = 0, pending_old = 0;
static uint32_t lost_ram = 0;      // records the RAM buffer had no room for (the loop was blocked): counted, not silent
static uint32_t bk_kept = 0;       // acks the range list had no room to split: the records stay pending (sent again later)
static volatile uint32_t app_ack_ms = 0;   // last BK_ACK from a MeshSonar app (S7: the radio stays off MQTT meanwhile)
static int8_t best_snr4 = -128;
static uint16_t hour_bins[24]; static uint32_t hour_base = 0;   // hour_base = epoch hour of bin 23
static uint32_t sent_times[64]; static int sent_idx = 0;        // for "sent in the last hour" (coarse)
static uint32_t sent_hour_count = 0, sent_hour_start = 0;
static uint32_t heard_hour_count = 0, heard_hour_start = 0;
struct HopSeen { uint32_t ts; uint8_t hop; };
// PSRAM, allocated on first use (Arduino adds PSRAM to the heap after static constructors run)
static HopSeen* hops_buf = nullptr;
static HopSeen* hop_table() { if (!hops_buf) hops_buf = (HopSeen*) heap_caps_calloc(256, sizeof(HopSeen), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); return hops_buf; }
#define hops_seen (hop_table())
static int hops_idx = 0;

// log file batching (written from loop(), never from the radio callback)
static Rec* pend = nullptr; static volatile int pend_n = 0;
static const int PEND_MAX = 64;
static uint32_t last_flush = 0;
static const char* LOG_PATH = "/mslog.bin";
static const char* LOG_OLD = "/mslog.old";
static const size_t LOG_MAX = 1200 * 1024;

static void bump_hour(uint32_t ts) {
  uint32_t h = ts / 3600;
  if (hour_base == 0) hour_base = h;
  if (h > hour_base) {
    uint32_t shift = h - hour_base;
    if (shift >= 24) memset(hour_bins, 0, sizeof(hour_bins));
    else { memmove(hour_bins, hour_bins + shift, (24 - shift) * sizeof(uint16_t)); memset(hour_bins + 24 - shift, 0, shift * sizeof(uint16_t)); }
    hour_base = h;
  }
  if (h + 24 > hour_base && h <= hour_base) { int i = 23 - (hour_base - h); if (hour_bins[i] < 65535) hour_bins[i]++; }
}

static void note_last_hop(const uint8_t* raw, int len, uint32_t ts) {
  if (len < 2) return;
  int i = 0;
  uint8_t header = raw[i++];
  int route = header & 3;
  if (route == 0 || route == 3) i += 4;
  if (i >= len) return;
  uint8_t pl = raw[i++];
  int hsz = (pl >> 6) + 1, cnt = pl & 63;
  if (cnt == 0 || i + hsz * cnt > len) return;
  hops_seen[hops_idx] = { ts, raw[i + hsz * (cnt - 1)] };
  hops_idx = (hops_idx + 1) % 256;
}

static void fill_position(Rec& r) {
  r.lat = r.lon = 0;
  LocationProvider* lp = sensors.getLocationProvider();
  if (lp && lp->isValid()) { r.lat = lp->getLatitude(); r.lon = lp->getLongitude(); }
}

static int32_t last_lat = 0, last_lon = 0; static bool last_pos = false;   // last GPS fix this boot
// One margin around a region box everywhere (R7): setRegion drops the region 0.2 deg outside the box, and records
// count as in the region up to the same 0.2 deg.
static const float REGION_MARGIN = 0.2f;
// a record may be filed under the current region: no position, or a position inside the region box (+ margin)
static bool ll_in_region(int32_t lat, int32_t lon) {
  if (!iata_code[0]) return false;
  if (iata_explicit || region_manual || !region_bb_ok || (lat == 0 && lon == 0)) return true;
  const float m = REGION_MARGIN; double la = lat / 1e6, lo = lon / 1e6;
  return !(lo < region_bb[0] - m || lo > region_bb[2] + m || la < region_bb[1] - m || la > region_bb[3] + m);
}
static bool rec_in_region(const Rec& r) { return ll_in_region(r.lat, r.lon); }

static RfPkt* rf_ring = nullptr; static volatile uint32_t rf_n = 0;   // PSRAM

// called from MeshCore's loop through the tap interface
static void (*raw_hook)(const uint8_t*, size_t, int8_t) = nullptr;
void setRawHook(void (*hook)(const uint8_t*, size_t, int8_t)) { raw_hook = hook; }
static const int RAW_MORE = 6;
static void (*raw_more[RAW_MORE])(const uint8_t*, size_t, int8_t) = {};
bool addRawListener(void (*hook)(const uint8_t*, size_t, int8_t)) {
  for (int i = 0; i < RAW_MORE; i++) { if (raw_more[i] == hook) return true; if (!raw_more[i]) { raw_more[i] = hook; return true; } }
  return false;
}

static int8_t last_rssi = 0;
static uint8_t tap_forced = 0;   // bit per user (setTapForced)
int8_t lastRawRssi() { return last_rssi; }
void setTapForced(bool on, uint8_t who) { uint8_t b = (uint8_t)(1u << (who & 7)); if (on) tap_forced |= b; else tap_forced &= (uint8_t)~b; }
bool tapOn() { return cap_on || tap_forced; }

static void on_rx_frame(const uint8_t* f, size_t len) {
  last_rssi = (int8_t)f[2];
  if (raw_hook) raw_hook(f + 3, len - 3, (int8_t)f[1]);
  for (int i = 0; i < RAW_MORE && raw_more[i]; i++) raw_more[i](f + 3, len - 3, (int8_t)f[1]);
  if (rf_ring) {   // RF monitor ring (newest 48 packets heard)
    RfPkt& p = rf_ring[rf_n % 48];
    p.ts = rtc_clock.getCurrentTime(); p.ms = millis(); p.snr4 = (int8_t)f[1]; p.rssi = (int8_t)f[2];
    p.len = len - 3 > 255 ? 255 : len - 3;
    memcpy(p.raw, f + 3, p.len < sizeof(p.raw) ? p.len : sizeof(p.raw));
    rf_n++;
  }
  if (!cap_on || !queue) return;
  size_t rawlen = len - 3;
  if (rawlen == 0 || rawlen > sizeof(((Rec*)0)->raw)) return;
  Rec r;
  r.seq = next_seq++;
  r.ts = rtc_clock.getCurrentTime();
  r.ms = millis() % 1000;
  fill_position(r);
  r.snr4 = (int8_t)f[1];
  r.rssi = (int8_t)f[2];
  r.kind = 0;
  r.shared = share_on && !phone_live ? 1 : 0;   // a MeshSonar app on BLE publishes it live itself (MSHandoff)
  r.len = rawlen;
  memcpy(r.raw, f + 3, rawlen);
  heard_total++;
  if (r.snr4 > best_snr4) best_snr4 = r.snr4;
  bump_hour(r.ts);
  note_last_hop(r.raw, r.len, r.ts);
  if (millis() - heard_hour_start > 3600000UL) { heard_hour_start = millis(); heard_hour_count = 0; }
  heard_hour_count++;

  if (share_on && iata_code[0] && rec_in_region(r)) MSBrokers::onPacket(r.ts, r.ms, r.snr4, r.rssi, r.raw, r.len);   // extra brokers: live only
  portENTER_CRITICAL(&q_mux);
  if (pend_n < PEND_MAX) pend[pend_n++] = r; else lost_ram++;
  if (recent && r.shared && share_mode == SHARE_HANDOFF) {
    recent[recent_w] = r; recent_w = (recent_w + 1) % RECENT_N; if (recent_n < RECENT_N) recent_n++;
  }
  if (share_mode == SHARE_LIVE) {   // Hand off: no live queue, everything goes through the flash backlog
    if (q_count == QMAX) { q_head = (q_head + 1) % QMAX; q_count--; dropped++; }   // oldest leaves the live queue; the backlog still has it
    int slot = (q_head + q_count) % QMAX;
    queue[slot] = r;
    q_count++;
  }
  portEXIT_CRITICAL(&q_mux);
}

bool tap_debug = false;
class MSTap : public BaseSerialInterface {
public:
  void enable() override { }
  void disable() override { }
  // always enabled: the touch UI sends companion commands through here (MSCmd) and reads their replies
  bool isEnabled() const override { return true; }
  bool isConnected() const override { return cap_on || tap_forced != 0; }
  bool isWriteBusy() const override { return false; }
  size_t writeFrame(const uint8_t src[], size_t len) override {
    if (tap_debug) Serial.printf("TAP frame 0x%02X len %u\n", src[0], (unsigned)len);
    if (len > 3 && src[0] == 0x88) on_rx_frame(src, len);   // PUSH_CODE_LOG_RX_DATA: snr*4, rssi, raw packet
    else if (len && MSRoute::deliver(this, src)) MSCmd::onFrame(src, len);   // replies to a phone app's commands are not ours
    return len;
  }
  size_t checkRecvFrame(uint8_t dest[]) override {
    size_t n = MSCmd::takeFrame(dest);
    if (n > 0) MSRoute::onCommand(this, dest[0]);
    return n;
  }
};
static MSTap tap;

// ------------------------------------------------------------------ backlog: records logged while sharing was on but not sent live
// Tracked as sequence-number ranges (saved in NVS). When online with spare rate budget, the log files are read in small chunks
// and those records are published with "backlog": true (the ingest accepts them up to 7 days old).
struct Range { uint32_t from, to; };
static const int MAX_RANGES = 24;
static Range bk[MAX_RANGES]; static int nbk = 0;
static bool bk_dirty = false;
static int bk_file = 0; static uint32_t bk_off = 0;   // read cursor: 0 = old file, 1 = current file
static uint32_t bk_next_pass = 0;
static bool bk_pass_done = false;   // bk_step finished a whole pass over both files (ends a Wi-Fi batch)
static uint32_t log_gen = 0;        // bumped when the log rotates (the hand-off reader's cursor is then stale)

static uint32_t bk_count() { uint32_t n = 0; for (int i = 0; i < nbk; i++) n += bk[i].to - bk[i].from + 1; return n; }

static void bk_add(uint32_t seq) {
  for (int i = 0; i < nbk; i++) {
    if (seq >= bk[i].from && seq <= bk[i].to) return;
    if (seq + 1 == bk[i].from) { bk[i].from = seq; bk_dirty = true; return; }
    if (seq == bk[i].to + 1) { bk[i].to = seq; if (i + 1 < nbk && bk[i + 1].from == seq + 1) { bk[i].to = bk[i + 1].to; memmove(&bk[i + 1], &bk[i + 2], (nbk - i - 2) * sizeof(Range)); nbk--; } bk_dirty = true; return; }
  }
  if (nbk == MAX_RANGES) {   // merge the two closest ranges (a few already-sent records may then be re-sent; duplicates are no-ops)
    int best = 0; uint32_t gap = UINT32_MAX;
    for (int i = 0; i + 1 < nbk; i++) if (bk[i + 1].from - bk[i].to < gap) { gap = bk[i + 1].from - bk[i].to; best = i; }
    bk[best].to = bk[best + 1].to; memmove(&bk[best + 1], &bk[best + 2], (nbk - best - 2) * sizeof(Range)); nbk--;
  }
  int pos = nbk;
  while (pos > 0 && bk[pos - 1].from > seq) { bk[pos] = bk[pos - 1]; pos--; }
  bk[pos] = { seq, seq }; nbk++; bk_dirty = true;
}

static bool bk_has(uint32_t seq) { for (int i = 0; i < nbk; i++) if (seq >= bk[i].from && seq <= bk[i].to) return true; return false; }

static void bk_remove(uint32_t seq) {
  for (int i = 0; i < nbk; i++) {
    if (seq < bk[i].from || seq > bk[i].to) continue;
    if (bk[i].from == bk[i].to) { memmove(&bk[i], &bk[i + 1], (nbk - i - 1) * sizeof(Range)); nbk--; }
    else if (seq == bk[i].from) bk[i].from++;
    else if (seq == bk[i].to) bk[i].to--;
    else if (nbk < MAX_RANGES) { memmove(&bk[i + 2], &bk[i + 1], (nbk - i - 1) * sizeof(Range)); bk[i + 1] = { seq + 1, bk[i].to }; bk[i].to = seq - 1; nbk++; }
    else bk_kept++;   // no room to split: the record stays pending and is sent again later (the server drops the copy)
    bk_dirty = true;
    return;
  }
}

// marks live in a small SPIFFS file (wear-levelled across the whole data area), not in NVS: they change every 30 s
static const char* BK_PATH = "/msbk.bin";
static void bk_save() {   // through the background writer (whole file, tmp + rename)
  if (!bk_dirty) return;
  size_t n = 12 + nbk * sizeof(Range);
  uint8_t* b = (uint8_t*) heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!b) return;
  uint8_t hdr[8] = { 'M', 'B', 'K', 1, (uint8_t)bk_file, (uint8_t)nbk, 0, 0 };
  memcpy(b, hdr, 8); memcpy(b + 8, &bk_off, 4); memcpy(b + 12, bk, nbk * sizeof(Range));
  if (MSFs::replace(BK_PATH, b, n)) bk_dirty = false;
  heap_caps_free(b);
}

static void bk_load() {
  { char tmp[32]; snprintf(tmp, sizeof(tmp), "%s.tmp", BK_PATH);   // a replace cut short by a power loss
    if (!SPIFFS.exists(BK_PATH) && SPIFFS.exists(tmp)) SPIFFS.rename(tmp, BK_PATH); }
  File f = SPIFFS.open(BK_PATH, FILE_READ);
  if (!f) return;
  uint8_t hdr[8];
  if (f.read(hdr, 8) == 8 && hdr[0] == 'M' && hdr[1] == 'B' && hdr[2] == 'K' && hdr[3] == 1 && hdr[5] <= MAX_RANGES) {
    bk_file = hdr[4]; nbk = hdr[5];
    f.read((uint8_t*)&bk_off, 4);
    if ((int)f.read((uint8_t*)bk, nbk * sizeof(Range)) != (int)(nbk * sizeof(Range))) nbk = 0;
  }
  f.close();
}

// ------------------------------------------------------------------ log file
static Rec* flushbuf = nullptr;
static void flush_log() {
  Rec* local = flushbuf; int n;
  if (!local) return;
  portENTER_CRITICAL(&q_mux);
  n = pend_n; memcpy(local, pend, n * sizeof(Rec)); pend_n = 0;
  portEXIT_CRITICAL(&q_mux);
  if (n == 0) return;
  // The file work goes to the background writer (MSFsWriter, in order); here only bytes are built. The log size is
  // tracked so rotation is decided without opening the file.
  static int32_t log_size = -1;
  if (log_size < 0) { File f = SPIFFS.open(LOG_PATH, FILE_READ); log_size = f ? (int32_t)f.size() : 0; if (f) f.close(); }
  if ((size_t)log_size > LOG_MAX) {
    MSFs::rotate(LOG_PATH, LOG_OLD);
    log_size = 0;
    log_gen++;
    if (bk_file == 1) { bk_file = 0; } else { bk_off = 0; }   // the cursor's file moved (or the old file it read is gone)
    bk_dirty = true;
  }
  size_t cap = 0; for (int i = 0; i < n; i++) cap += 24 + local[i].len;
  uint8_t* out = (uint8_t*) heap_caps_malloc(cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!out) {   // no memory: put them back for the next flush
    portENTER_CRITICAL(&q_mux);
    int room = PEND_MAX - pend_n, k = n < room ? n : room;
    memmove(pend + k, pend, pend_n * sizeof(Rec)); memcpy(pend, local, k * sizeof(Rec)); pend_n += k;
    portEXIT_CRITICAL(&q_mux);
    return;
  }
  size_t o = 0;
  for (int i = 0; i < n; i++) {
    const Rec& r = local[i];
    uint8_t* hdr = out + o;
    hdr[0] = 0xA5; hdr[1] = r.kind; hdr[2] = r.len; hdr[3] = (uint8_t)r.snr4;
    memcpy(hdr + 4, &r.seq, 4); memcpy(hdr + 8, &r.ts, 4); memcpy(hdr + 12, &r.ms, 2);
    hdr[14] = (uint8_t)r.rssi; hdr[15] = (uint8_t)(0x80 | (r.shared ? 1 : 0));   // bit 7: flags valid, bit 0: shared
    memcpy(hdr + 16, &r.lat, 4); memcpy(hdr + 20, &r.lon, 4);
    o += 24;
    if (r.len) { memcpy(out + o, r.raw, r.len); o += r.len; }
    logged++;
    if (r.shared && r.kind == 0) {
      bool sent = false;
      for (int k = 0; k < 64; k++) if (sent_ring[k] == r.seq) { sent = true; break; }
      if (!sent) bk_add(r.seq);
    }
  }
  MSFs::append(LOG_PATH, out, o);
  log_size += o;
  heap_caps_free(out);
  Preferences p;
  if (p.begin("msup", false)) { p.putUInt("seq", next_seq); p.end(); }
  bk_dirty = true;
  bk_save();
}

static uint32_t log_bytes() {
  uint32_t n = 0;
  File f = SPIFFS.open(LOG_PATH, FILE_READ); if (f) { n += f.size(); f.close(); }
  File g = SPIFFS.open(LOG_OLD, FILE_READ); if (g) { n += g.size(); g.close(); }
  return n;
}

// ------------------------------------------------------------------ MQTT over WSS, Ed25519 token
static esp_mqtt_client_handle_t client = nullptr;
static volatile bool mq_up = false;
static char key_hex[65], username[72], client_id[24];
static char* token = nullptr;   // MSToken::TOKEN_MAX, PSRAM
static uint32_t token_exp = 0, last_status = 0, bucket_ms = 0;
static float bucket = 40;   // messages; refills 50 per minute

static void make_token() {
  uint32_t now = rtc_clock.getCurrentTime();
  char payload[300];
  int pl = MSToken::payload(payload, sizeof(payload), key_hex, now, MS_FW_VERSION, owner_hex);
  if (pl < 0) pl = MSToken::payload(payload, sizeof(payload), key_hex, now, MS_FW_VERSION, nullptr);
  int n = MSToken::signingInput(token, MSToken::TOKEN_MAX, payload, pl);
  uint8_t sig[64];
  the_mesh.self_id.sign(sig, (const uint8_t*)token, n);
  MSToken::finish(token, MSToken::TOKEN_MAX, n, sig);
  token_exp = now + MSToken::LIFETIME_S;
}

// the MQTT task's TLS handshake has the same core 0 watchdog risk as the HTTPS tasks (MSTlsWdt.h): off from
// "before connect" until connected, refused or failed
static bool mq_wdt_off = false;
static void mq_wdt(bool off) { if (off == mq_wdt_off) return; mq_wdt_off = off; if (off) MSTlsWdt::begin(); else MSTlsWdt::end(); }
static void mqtt_event(void* arg, esp_event_base_t base, int32_t id, void* data) {
  (void)arg; (void)base; (void)data;
  if (id == MQTT_EVENT_BEFORE_CONNECT) mq_wdt(true);
  else if (id == MQTT_EVENT_CONNECTED || id == MQTT_EVENT_DISCONNECTED || id == MQTT_EVENT_ERROR) mq_wdt(false);
  if (id == MQTT_EVENT_CONNECTED) { mq_up = true; snprintf(state, sizeof(state), "Connected to MeshSonar (%s)", iata_code); last_status = 0; Serial.println("UPLINK connected"); }
  else if (id == MQTT_EVENT_PUBLISHED) {   // QoS 1 ack from the broker (handled in loop)
    esp_mqtt_event_handle_t ev = (esp_mqtt_event_handle_t)data;
    if (ev) { ack_ring[ack_w % 32] = ev->msg_id; ack_w++; }
  }
  else if (id == MQTT_EVENT_DISCONNECTED) { mq_up = false; snprintf(state, sizeof(state), "Reconnecting to MeshSonar"); Serial.println("UPLINK disconnected"); }
  else if (id == MQTT_EVENT_ERROR) {
    esp_mqtt_event_handle_t ev = (esp_mqtt_event_handle_t)data;
    if (ev && ev->error_handle) {
      Serial.printf("UPLINK error type=%d tls=%d refused=%d\n", ev->error_handle->error_type, ev->error_handle->esp_tls_last_esp_err,
                    ev->error_handle->connect_return_code);
      if (ev->error_handle->error_type == MQTT_ERROR_TYPE_CONNECTION_REFUSED) snprintf(state, sizeof(state), "MeshSonar refused the login (%d)", ev->error_handle->connect_return_code);
      else snprintf(state, sizeof(state), "Can't reach MeshSonar");
    }
  }
}

// All mbedtls memory (TLS record buffers, certificate parsing) goes to PSRAM: internal RAM is needed by Wi-Fi and
// Bluetooth, and the handshake alone took it to under 1 KB free.
static void* tls_calloc(size_t n, size_t s) {
  void* p = heap_caps_calloc(n, s, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  return p ? p : heap_caps_calloc(n, s, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

static void mqtt_start() {
  if (client) return;
  make_token();
  char uri[] = "wss://mqtt.meshsonar.com:443/mqtt";
  esp_mqtt_client_config_t cfg = {};
  cfg.uri = uri;
  cfg.username = username;
  cfg.password = token;
  cfg.client_id = client_id;
  cfg.keepalive = 60;
  cfg.crt_bundle_attach = esp_crt_bundle_attach;
  cfg.buffer_size = 1536;   // a packet body with the observer fields is up to about 1060 bytes + topic
  cfg.task_stack = 4608;
  cfg.reconnect_timeout_ms = 15000;
  cfg.network_timeout_ms = 15000;
  client = esp_mqtt_client_init(&cfg);
  if (!client) { snprintf(state, sizeof(state), "Uplink could not start"); return; }
  esp_mqtt_client_register_event(client, (esp_mqtt_event_id_t)ESP_EVENT_ANY_ID, mqtt_event, nullptr);
  esp_mqtt_client_start(client);
  snprintf(state, sizeof(state), "Connecting to MeshSonar");
}

static void mqtt_stop() {
  if (!client) return;
  esp_mqtt_client_stop(client);
  esp_mqtt_client_destroy(client);
  client = nullptr; mq_up = false;
}

// ---- other network jobs (see MSUplink.h)
static volatile int jobs = 0;
static volatile uint32_t job_end_ms = 0;
static bool yielded = false;   // the live connection was stopped to make room
static bool paused_for_job() {
  if (!yielded) return false;
  if (jobs > 0 || millis() - job_end_ms < 3000) return true;
  yielded = false; return false;
}
bool makeRoom(size_t need) {
  if (heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) >= need) return true;
  if (!client) return false;
  mqtt_stop();
  yielded = true; job_end_ms = millis();
  snprintf(state, sizeof(state), "Paused while a download runs");
  delay(30);   // the stopped task's stack is freed by the idle task
  return heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) >= need;
}
void jobStart() { jobs = jobs + 1; }
void jobEnd() { if (jobs > 0) jobs = jobs - 1; job_end_ms = millis(); }

#ifndef MS_MODEL_NAME
  #define MS_MODEL_NAME "Heltec V4 + Expansion Kit (MeshSonar)"
#endif

static int publish_packet(const Rec& r, bool backlog) {
  char topic[96], ts[40], name[70];
  MSPayload::topic(topic, sizeof(topic), iata_code, key_hex, "packets");
  MSPayload::isoTime(r.ts, r.ms, ts, sizeof(ts));
  MSPayload::jsonName(the_mesh.getNodePrefs()->node_name, name, sizeof(name));
  static char body[1280];   // worst case with the observer fields (184-byte raw, 64-hop path) is about 1060
  int o = MSPayload::packetBody(body, sizeof(body), name, key_hex, ts, r.snr4, r.rssi, r.raw, r.len, backlog);
  if (o < 0) return -1;
  return esp_mqtt_client_publish(client, topic, body, o, backlog ? 1 : 0, 0);   // backlog: QoS 1, cleared only on the broker's ack
}

// status JSON for MeshSonar and the extra brokers (MSBrokers); PSRAM extra buffer allocated once (UI loop only)
static int build_status(char* body, size_t body_n) {
  char ts[40], name[70];
  MSPayload::isoTime(rtc_clock.getCurrentTime(), 0, ts, sizeof(ts));
  MSPayload::jsonName(the_mesh.getNodePrefs()->node_name, name, sizeof(name));
  NodePrefs* p = the_mesh.getNodePrefs();
  MSPayload::Status st = { name, key_hex, ts, MS_FW_VERSION, MS_MODEL_NAME, p->freq, p->bw, p->sf, p->cr,
                           (uint32_t)(millis() / 1000), (unsigned)board.getBattMilliVolts(), heard_total };
  // MeshSonar identity and flags for the app and the server ("meshsonar" object, ignored by the ingest's status row).
  static char* extra = nullptr;
  const size_t EXTRA_N = 200;
  if (!extra) extra = (char*) heap_caps_malloc(EXTRA_N, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (extra && MSPayload::statusExtra(extra, EXTRA_N, MS_FW_VERSION, MS_CORE_VERSION, MS_FW_BOARD, cap_on, share_on, wd_on, linked(), MS_APP_API_VERSION) > 0)
    st.meshsonar_json = extra;
  return MSPayload::statusBody(body, body_n, st);
}

static void publish_status() {
  char topic[96];
  MSPayload::topic(topic, sizeof(topic), iata_code, key_hex, "status");
  static char* body = nullptr;
  const size_t BODY_N = 800;
  if (!body) body = (char*) heap_caps_malloc(BODY_N, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!body) return;
  int o = build_status(body, BODY_N);
  if (o > 0) esp_mqtt_client_publish(client, topic, body, o, 0, 0);
}

static void drain_queue() {
  uint32_t now_ms = millis();
  bucket += (now_ms - bucket_ms) * (50.0f / 60000.0f);   // stay under the broker's 60/min
  if (bucket > 100) bucket = 100;
  bucket_ms = now_ms;
  uint32_t now = rtc_clock.getCurrentTime();
  while (bucket >= 1) {
    Rec r;
    portENTER_CRITICAL(&q_mux);
    if (q_count == 0) { portEXIT_CRITICAL(&q_mux); break; }
    r = queue[q_head]; q_head = (q_head + 1) % QMAX; q_count--;
    portEXIT_CRITICAL(&q_mux);
    if (now - r.ts > live_window_s) continue;           // older than 55 min: the backlog reader sends it from the log
    if (!rec_in_region(r)) continue;                    // heard outside this region: held in the backlog
    if (publish_packet(r, false) < 0) continue;        // stays marked; the backlog reader retries it
    bk_remove(r.seq);
    sent_ring[sent_ring_i++ % 64] = r.seq;
    bucket -= 1;
    sent_total++;
    if (millis() - sent_hour_start > 3600000UL) { sent_hour_start = millis(); sent_hour_count = 0; }
    sent_hour_count++;
  }
}

static void bk_acks() {
  while (ack_r != ack_w) {
    int mid = ack_ring[ack_r % 32]; ack_r++;
    for (int k = 0; k < nflight; k++) if (flight[k].msg_id == mid) {
      bk_remove(flight[k].seq); sent_total++; backlog_sent++;
      flight[k] = flight[--nflight];
      break;
    }
  }
  for (int k = 0; k < nflight; k++) if (millis() - flight[k].at > 60000) { flight[k] = flight[--nflight]; k--; }   // no ack: stays marked, resent next pass
}

static void bk_step() {
  bk_acks();
  if (nbk == 0 || bucket < 6 || nflight >= 8) return;   // live traffic first; keep headroom under the broker limit
  if (millis() < bk_next_pass) return;
  const char* path = bk_file == 0 ? LOG_OLD : LOG_PATH;
  File f = SPIFFS.open(path, FILE_READ);
  if (!f || bk_off >= f.size()) {
    if (f) f.close();
    if (bk_file == 0) { bk_file = 1; bk_off = 0; }
    else { bk_file = 0; bk_off = 0; bk_next_pass = millis() + 120000; bk_pass_done = true; }   // a full pass done; look again in 2 min
    bk_dirty = true;
    return;
  }
  f.seek(bk_off);
  uint32_t now = rtc_clock.getCurrentTime();
  int scanned = 0;
  Rec r;
  while (scanned < 40 && bucket >= 6) {
    uint8_t hdr[24];
    if (f.read(hdr, 24) != 24) break;
    if (hdr[0] != 0xA5) { bk_off = f.size(); break; }   // not a record start: skip the rest of this file
    r.kind = hdr[1]; r.len = hdr[2]; r.snr4 = (int8_t)hdr[3];
    memcpy(&r.seq, hdr + 4, 4); memcpy(&r.ts, hdr + 8, 4); memcpy(&r.ms, hdr + 12, 2);
    r.rssi = (int8_t)hdr[14]; memcpy(&r.lat, hdr + 16, 4); memcpy(&r.lon, hdr + 20, 4);
    if (r.len > sizeof(r.raw) || (r.len && f.read(r.raw, r.len) != r.len)) { bk_off = f.size(); break; }
    bk_off += 24 + r.len; scanned++;
    if (r.kind != 0 || !bk_has(r.seq)) continue;
    if ((hdr[15] & 0x80) && !(hdr[15] & 1)) { bk_remove(r.seq); continue; }   // not shared (inside a merged range)
    if (share_mode == SHARE_LIVE && r.seq >= boot_seq && now - r.ts < live_window_s) continue;   // still the live queue's job (this boot only)
    if (now - r.ts > 7 * 86400 - 600) { bk_remove(r.seq); continue; }   // the ingest takes up to 7 days
    if (now - r.ts > backlog_max_s) continue;            // held until the server takes older backlog (stays marked)
    if (!rec_in_region(r)) continue;                     // heard outside the current region: held (expires at 7 days)
    bool flying = false;
    for (int k = 0; k < nflight; k++) if (flight[k].seq == r.seq) flying = true;
    if (flying) continue;
    int mid = publish_packet(r, true);
    if (mid < 0) break;
    flight[nflight++] = { mid, r.seq, millis() };
    bucket -= 1;
    if (nflight >= 8) break;                          // at most 8 unacknowledged at a time
  }
  f.close();
  bk_dirty = true;
  static uint32_t last_save = 0;
  if (millis() - last_save > 10000) { last_save = millis(); bk_save(); }
}

static void hb_start();
static int hb_loop();

// ------------------------------------------------------------------ public
void begin(MultiSerialInterface* mux) {
  load_prefs();
  if (heap_caps_get_total_size(MALLOC_CAP_SPIRAM) <= 4 * 1024 * 1024) QMAX = 200;
  queue = (Rec*) heap_caps_calloc(QMAX, sizeof(Rec), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  pend = (Rec*) heap_caps_calloc(PEND_MAX, sizeof(Rec), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  flushbuf = (Rec*) heap_caps_calloc(PEND_MAX, sizeof(Rec), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  rf_ring = (RfPkt*) heap_caps_calloc(48, sizeof(RfPkt), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  recent = (Rec*) heap_caps_calloc(RECENT_N, sizeof(Rec), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  Preferences p;
  if (p.begin("msup", true)) { next_seq = p.getUInt("seq", 1) + 100; uint32_t m = p.getUInt("bkmax", BACKLOG_MAX_DEFAULT); backlog_max_s = m == 3300 ? BACKLOG_MAX_DEFAULT : m; p.end(); }   // +100: skip any unsaved tail
  boot_seq = next_seq;
  bk_load();
  token = (char*) heap_caps_calloc(1, MSToken::TOKEN_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!token) token = (char*) calloc(1, MSToken::TOKEN_MAX);
  MSToken::hexUpper(the_mesh.self_id.pub_key, 32, key_hex);
  snprintf(username, sizeof(username), "v1_%s", key_hex);
  snprintf(client_id, sizeof(client_id), "meshsonar_%.13s", key_hex);
  MSBrokers::begin(key_hex);
  MSBrokers::setStatusBuilder(build_status);
  mbedtls_platform_set_calloc_free(tls_calloc, free);
  if (mux) mux->addInterface(InterfaceType::NONE, &tap);
  strcpy(state, share_mode == SHARE_LIVE ? "Waiting for Wi-Fi" : share_on ? "Hand off: waiting for the phone or Wi-Fi" : "Sharing off");
}

void loop() {
  uint32_t now = millis();
  MS_PROF("u.brokers", MSBrokers::loop());
  { Rec pr; fill_position(pr); if (pr.lat || pr.lon) { last_lat = pr.lat; last_lon = pr.lon; last_pos = true; } }
  if (now - last_flush > 30000 || pend_n > PEND_MAX / 2) { last_flush = now; MS_PROF("u.flushlog", flush_log()); }

  // wardrive: a GPS point every 15 s while the fix is valid
  static uint32_t last_pt = 0;
  if (cap_on && wd_on && now - last_pt > 15000) {
    last_pt = now;
    Rec r = {};
    fill_position(r);
    if (r.lat || r.lon) {
      r.seq = next_seq++; r.ts = rtc_clock.getCurrentTime(); r.kind = 1; r.len = 0;
      portENTER_CRITICAL(&q_mux);
      if (pend_n < PEND_MAX) pend[pend_n++] = r; else lost_ram++;
      portEXIT_CRITICAL(&q_mux);
      gps_points++;
    }
  }

  bool wifi_ok = MSWifi::connected() && MSWifi::timeSynced();
  bool want;
  if (share_mode == SHARE_HANDOFF) {
    // Wi-Fi batch: every 15 min, when more than 200 wait, or when Wi-Fi comes up, open MQTT, publish the backlog (QoS 1,
    // acks clear it), close. Never held open.
    static bool batch = false, was_wifi = false; static uint32_t batch_start = 0, last_batch = 0;
    bool edge = wifi_ok && !was_wifi; was_wifi = wifi_ok;
    // while the MeshSonar app on Bluetooth is taking the backlog (phone_live), the radio stays off MQTT: the broker
    // takes one session per radio key, and the app publishes as the radio
    // S7: nor while a MeshSonar app (v2) acked a hand-off in the last 60 s: it is uploading as this radio
    bool app_active = app_ack_ms && now - app_ack_ms < 60000;
    if (!batch && wifi_ok && !phone_live && !app_active && nbk > 0 && jobs == 0 && !paused_for_job() &&
        (edge || last_batch == 0 || now - last_batch > 15UL * 60000 || (bk_count() > 200 && now - last_batch > 60000)) &&
        heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) >= 6144) {
      batch = true; batch_start = now; bk_file = 0; bk_off = 0; bk_next_pass = 0; bk_pass_done = false; bk_dirty = true;
      Serial.printf("UPLINK batch start, %lu to upload\n", (unsigned long)bk_count());
      hb_start();
    }
    int h = 0; if (batch) MS_PROF("u.hbloop", h = hb_loop());   // HTTPS batch (MS_HTTPS_BATCH): 0 use the MQTT burst, 1 working, 2 finished
    if (batch && (!wifi_ok || phone_live || (app_active && h != 1) || h == 2 || (h == 0 && (bk_pass_done || nbk == 0) && nflight == 0) || now - batch_start > 10UL * 60000)) {
      batch = false; last_batch = now ? now : 1;
      Serial.printf("UPLINK batch end, %lu left\n", (unsigned long)bk_count());
    }
    want = batch && h == 0 && !paused_for_job();
    if (!client) snprintf(state, sizeof(state), phone_live ? "Hand off: %lu to the phone app" : "Hand off: %lu to upload (phone app, or Wi-Fi every 15 min)", (unsigned long)bk_count());
  } else {
    want = share_mode == SHARE_LIVE && wifi_ok && !paused_for_job();
  }
  if (want && !iata_code[0]) { want = false; if (!client) strcpy(state, "Waiting for the MeshSonar region (GPS + Wi-Fi, or Settings > MeshSonar region)"); }
  if (want && !client) MS_PROF("u.mqttstart", mqtt_start());
  if (!want && client) { mqtt_stop(); if (share_mode != SHARE_HANDOFF) strcpy(state, share_on ? "Waiting for Wi-Fi" : "Sharing off"); }
  if (client && rtc_clock.getCurrentTime() + 600 > token_exp) { mqtt_stop(); }   // new token before the old one expires
  if (client && mq_up) {
    MS_PROF("u.drain", drain_queue());
    MS_PROF("u.bkstep", bk_step());
    if (last_status == 0 || now - last_status > 300000) { last_status = now ? now : 1; MS_PROF("u.status", publish_status()); }
  }
}

void setLiveWindow(uint32_t s) { live_window_s = s; bk_next_pass = 0; }
void setBacklogMax(uint32_t s) { backlog_max_s = s; bk_next_pass = 0; Preferences p; if (p.begin("msup", false)) { p.putUInt("bkmax", s); p.end(); } }
uint32_t backlogMax() { return backlog_max_s; }
uint32_t backlogSent() { return backlog_sent; }
int recentPackets(RfPkt* out, int max) {
  if (!rf_ring) return 0;
  int n = rf_n < 48 ? rf_n : 48; if (n > max) n = max;
  for (int i = 0; i < n; i++) out[i] = rf_ring[(rf_n - 1 - i) % 48];   // newest first
  return n;
}
uint32_t packetsSeen() { return rf_n; }
bool lastHeard(int8_t& rssi, int8_t& snr4, uint32_t& age_ms) {
  if (!rf_ring || !rf_n) return false;
  const RfPkt& p = rf_ring[(rf_n - 1) % 48];
  rssi = p.rssi; snr4 = p.snr4; age_ms = millis() - p.ms;
  return true;
}
bool captureOn() { return cap_on; }
void setCapture(bool on) { cap_on = on; save_prefs(); }
bool shareOn() { return share_on; }
void setShare(bool on) { setShareMode(on ? (share_mode == SHARE_OFF ? SHARE_HANDOFF : share_mode) : SHARE_OFF); }
uint8_t shareMode() { return share_mode; }
void setShareMode(uint8_t m) {
  if (m > SHARE_LIVE) m = SHARE_HANDOFF;
  share_mode = m; share_on = m != SHARE_OFF; save_prefs();
  if (m != SHARE_HANDOFF) phone_live = false;
  if (m != SHARE_LIVE) { portENTER_CRITICAL(&q_mux); q_count = 0; portEXIT_CRITICAL(&q_mux); }   // the backlog still has them
  if (client) mqtt_stop();   // the loop opens it again when the new mode wants it
  if (m == SHARE_OFF) strcpy(state, "Sharing off");
}
const char* shareModeName(uint8_t m) { return m == SHARE_LIVE ? "Live" : m == SHARE_HANDOFF ? "Hand off" : "Off"; }
bool connecting() { return client != nullptr && !mq_up; }
bool wardriveOn() { return wd_on; }
void setWardrive(bool on) { wd_on = on; save_prefs(); }
const char* iata() { return iata_code; }
void setIata(const char* c) { strncpy(iata_code, c, sizeof(iata_code) - 1); iata_explicit = c && c[0]; region_bb_ok = false; save_prefs(); }

// Called from MSNetStats each loop: the region picked by position (or by hand). By code (from our own IATA) does not count.
void setRegion(const char* code, const float bbox[4], bool trusted, bool manual) {
  if (iata_explicit) return;
  bool ok = trusted && code && strlen(code) == 3;
  if (ok && !manual && !last_pos) ok = false;   // picked by position: needs a GPS fix this boot to confirm it
  if (ok && !manual && last_pos) {   // the radio has moved away from the saved region: wait for MeshSonar to pick the new one
    const float m = 0.2f; double la = last_lat / 1e6, lo = last_lon / 1e6;
    if (lo < bbox[0] - m || lo > bbox[2] + m || la < bbox[1] - m || la > bbox[3] + m) ok = false;
  }
  if (!ok) { if (iata_code[0]) { iata_code[0] = 0; region_bb_ok = false; Serial.println("UPLINK region unknown: holding packets"); } return; }
  if (strcasecmp(iata_code, code) != 0 || !region_bb_ok) {
    strncpy(iata_code, code, sizeof(iata_code) - 1); iata_code[sizeof(iata_code) - 1] = 0;
    for (char* x = iata_code; *x; x++) *x = toupper(*x);
    memcpy(region_bb, bbox, sizeof(region_bb)); region_bb_ok = true; region_manual = manual;
    Serial.printf("UPLINK region %s\n", iata_code);
  }
}
bool regionKnown() { return iata_code[0] != 0; }

const char* stateText() { return state; }

bool mqttConnected() { return mq_up; }
const char* selfKey() { return key_hex; }
const char* ownerKey() { return owner_hex; }
const char* ownerName() { return owner_name; }
bool linked() { return owner_hex[0] != 0; }

static void save_owner() {
  Preferences p;
  if (!p.begin("msup", false)) return;
  if (owner_hex[0]) { p.putString("owner", owner_hex); p.putString("ownname", owner_name); }
  else { p.remove("owner"); p.remove("ownname"); }
  p.end();
}

int setOwner(const char* key, const char* name) {
  char k[65];
  if (!MSToken::normalizeKey(key, k)) return -1;
  if (strcmp(k, key_hex) == 0) return -2;   // the broker ignores an owner equal to the observer's own key
  strcpy(owner_hex, k);
  strncpy(owner_name, name ? name : "", sizeof(owner_name) - 1); owner_name[sizeof(owner_name) - 1] = 0;
  save_owner();
  if (client) mqtt_stop();   // log in again at once with the new claim
  return 0;
}

void clearOwner() {
  owner_hex[0] = 0; owner_name[0] = 0;
  save_owner();
  if (client) mqtt_stop();
}

int tokenText(char* out, size_t n) {   // console: the claims of the token the next login uses (never the signature)
  return MSToken::payload(out, n, key_hex, rtc_clock.getCurrentTime(), MS_FW_VERSION, owner_hex);
}

void getStats(Stats& s) {
  s.heard_total = heard_total;
  s.heard_hour = (millis() - heard_hour_start > 3600000UL) ? 0 : heard_hour_count;
  s.sent_total = sent_total;
  s.sent_hour = (millis() - sent_hour_start > 3600000UL) ? 0 : sent_hour_count;
  s.dropped = dropped; s.logged = logged; s.pending_old = bk_count(); s.gps_points = gps_points;
  s.lost = lost_ram; s.expired = 0; s.resent = bk_kept;
  s.best_snr4 = best_snr4; s.mqtt_connected = mq_up;
  static uint32_t lb = 0, lb_at = 0;
  if (millis() - lb_at > 10000 || lb_at == 0) { lb = log_bytes(); lb_at = millis(); }
  s.log_bytes = lb;
}

void hourly(uint16_t out[24]) {
  uint32_t h = rtc_clock.getCurrentTime() / 3600;
  if (hour_base == 0 || h >= hour_base + 24) { memset(out, 0, 48); return; }
  uint32_t shift = h - hour_base;
  for (int i = 0; i < 24; i++) { int src = i + shift; out[i] = src < 24 ? hour_bins[src] : 0; }
}

int uniqueLastHops(int window_s) {
  uint32_t now = rtc_clock.getCurrentTime();
  bool seen[256] = { false }; int n = 0;
  for (int i = 0; i < 256; i++) {
    if (hops_seen[i].ts && now - hops_seen[i].ts < (uint32_t)window_s && !seen[hops_seen[i].hop]) { seen[hops_seen[i].hop] = true; n++; }
  }
  return n;
}

// ------------------------------------------------------------------ BLE hand-off reader (MSHandoff)
// Same thread as loop() (the Arduino loop task). The cursor is kept between calls so the phone's next BK_GET (from the
// last seq + 1) continues where the last one stopped instead of rescanning the log.
struct Cursor { int file = 0; uint32_t off = 0, last_seq = 0, gen = 0, from = 0, max_seen = 0; bool valid = false;
                int mark_file = 0; uint32_t mark_off = 0, mark_seq = 0; };   // mark: start of the last record returned
static Cursor hf;   // BLE hand-off
static Cursor hb;   // HTTPS batch (MS_HTTPS_BATCH)

uint32_t pendingCount() { return bk_count(); }
void setPhoneLive(bool on) { if (on != phone_live) Serial.printf("HANDOFF phone live %s\n", on ? "on" : "off"); phone_live = on; }
bool phoneLive() { return phone_live; }

bool liveAfter(uint32_t seq, HandRec& o) {   // the oldest recent record with a seq above `seq`
  bool found = false;
  portENTER_CRITICAL(&q_mux);
  for (int i = 0; i < recent_n && recent; i++) {
    const Rec& x = recent[(recent_w - recent_n + i + RECENT_N) % RECENT_N];
    if (x.seq > seq) {
      o.seq = x.seq; o.ts = x.ts; o.ms = x.ms; o.lat = x.lat; o.lon = x.lon; o.snr4 = x.snr4; o.rssi = x.rssi;
      o.kind = x.kind; o.len = x.len; memcpy(o.raw, x.raw, x.len);
      found = true; break;
    }
  }
  portEXIT_CRITICAL(&q_mux);
  return found;
}
uint32_t newestSeq() { return next_seq - 1; }
uint32_t pendingFirst() { return nbk ? bk[0].from : 0; }
uint32_t pendingLast() { return nbk ? bk[nbk - 1].to : 0; }
uint32_t pendingAfter(uint32_t seq) {
  uint32_t n = 0;
  for (int i = 0; i < nbk; i++) { if (bk[i].to <= seq) continue; n += bk[i].to - (bk[i].from > seq ? bk[i].from : seq + 1) + 1; }
  return n;
}
void flushNow() { flush_log(); }

static void cur_begin(Cursor& c, uint32_t from_seq) {
  c.from = from_seq;
  if (c.valid && c.gen == log_gen) {
    if (from_seq > c.last_seq) return;                                              // continue from the cursor
    if (from_seq >= c.mark_seq) { c.file = c.mark_file; c.off = c.mark_off; c.last_seq = c.mark_seq ? c.mark_seq - 1 : 0; return; }
  }
  c.file = 0; c.off = 0; c.last_seq = 0; c.max_seen = 0; c.gen = log_gen; c.valid = true;
  c.mark_file = 0; c.mark_off = 0; c.mark_seq = 0;
}

// next pending (shared, in the backlog, not too old) packet record with seq >= c.from
static int cur_next(Cursor& c, HandRec& r, int budget) {
  if (!c.valid || c.gen != log_gen) { c.valid = false; cur_begin(c, c.from); }
  uint32_t now = rtc_clock.getCurrentTime();
  while (budget > 0) {
    if (c.file > 1) return -1;
    File f = SPIFFS.open(c.file == 0 ? LOG_OLD : LOG_PATH, FILE_READ);
    if (!f || c.off >= f.size()) { if (f) f.close(); c.file++; c.off = 0; if (c.file > 1) return -1; continue; }
    f.seek(c.off);
    while (budget-- > 0) {
      uint8_t hdr[24];
      uint32_t at = c.off;
      if (f.read(hdr, 24) != 24) { c.off = f.size(); break; }
      if (hdr[0] != 0xA5) { c.off = f.size(); break; }
      r.kind = hdr[1]; r.len = hdr[2]; r.snr4 = (int8_t)hdr[3];
      memcpy(&r.seq, hdr + 4, 4); memcpy(&r.ts, hdr + 8, 4); memcpy(&r.ms, hdr + 12, 2);
      r.rssi = (int8_t)hdr[14]; memcpy(&r.lat, hdr + 16, 4); memcpy(&r.lon, hdr + 20, 4);
      if (r.len > sizeof(r.raw) || (r.len && f.read(r.raw, r.len) != r.len)) { c.off = f.size(); break; }
      c.off = at + 24 + r.len;
      if (r.seq > c.max_seen) c.max_seen = r.seq;
      if (r.seq < c.from || r.kind != 0 || !bk_has(r.seq)) continue;
      if ((hdr[15] & 0x80) && !(hdr[15] & 1)) { bk_remove(r.seq); continue; }   // not shared
      if (now - r.ts > 7 * 86400 - 600) { bk_remove(r.seq); continue; }       // older than the server takes
      if (!ll_in_region(r.lat, r.lon)) continue;   // heard outside the current region: held, as on the MQTT paths (R3)
      c.mark_file = c.file; c.mark_off = at; c.mark_seq = r.seq;
      c.last_seq = r.seq; c.from = r.seq + 1;
      f.close();
      return 1;
    }
    f.close();
    if (budget <= 0) return 0;
  }
  return 0;
}

void handoffBegin(uint32_t from_seq) { cur_begin(hf, from_seq); }
// A pass over the whole log found none of the listed records: the list holds sequence numbers whose packets are no
// longer in the log (rotated out, or never written). Drop them up to the newest record seen, or the app is told
// "N waiting" forever (Andy's V4, 2026-11-29: 2 such records).
uint32_t handoffDropOrphans() {
  uint32_t upto = hf.max_seen, dropped = 0;
  if (!upto) return 0;
  for (int i = 0; i < nbk; ) {
    if (bk[i].from > upto) { i++; continue; }
    uint32_t to = bk[i].to < upto ? bk[i].to : upto;
    dropped += to - bk[i].from + 1;
    if (bk[i].to <= upto) { memmove(&bk[i], &bk[i + 1], (nbk - i - 1) * sizeof(Range)); nbk--; }
    else { bk[i].from = upto + 1; i++; }
  }
  if (dropped) { bk_dirty = true; bk_save(); Serial.printf("HANDOFF dropped %lu orphan record(s)\n", (unsigned long)dropped); }
  return dropped;
}
int handoffNext(HandRec& r, int budget) { return cur_next(hf, r, budget); }

// ------------------------------------------------------------------ Wi-Fi batch over HTTPS (MS_HTTPS_BATCH)
// POST https://ingest.meshsonar.com/observer-batch  Authorization: Bearer <broker token>, x-observer-key: <key>
// body {"iata":"CMH","messages":[<the MQTT packet JSON>, ...]} (up to 200; 50 per request here). Reply {accepted,
// duplicates, rejected:[{index,reason}]}: every record in a 2xx reply is final (rejected ones would be refused again).
// 429/503: kept, retried next batch. 404, 401/403 or no connection: this boot falls back to the MQTT burst.
// Off by default until the endpoint (meshsonar-infra PR #80) is deployed: build with -D MS_HTTPS_BATCH.
#ifdef MS_HTTPS_BATCH
}  // namespace MSUplink
#include <esp_http_client.h>
#include "MSNetGate.h"
namespace MSUplink {
static const int HB_MAX = 50;
static const size_t HB_BODY = 40 * 1024;
static char* hb_body = nullptr; static size_t hb_len = 0;
static char* hb_auth = nullptr;
static uint32_t hb_seqs[HB_MAX]; static int hb_n = 0;
static uint8_t hb_state = 0;          // 0 off, 1 collecting, 2 posting, 3 finished
static bool hb_fallback = false;      // this boot: the endpoint is not there, use MQTT
static bool hb_end = false;           // the reader reached the end
static volatile bool hb_running = false, hb_done = false; static volatile int hb_status = 0;

static void hb_task(void*) {
  MSTlsWdt::begin();
  bool gated = MSNetGate::take();
  int status = -1;
  if (MSWifi::connected()) {
    esp_http_client_config_t cfg = {};
    cfg.url = "https://ingest.meshsonar.com/observer-batch";
    cfg.method = HTTP_METHOD_POST;
    cfg.crt_bundle_attach = esp_crt_bundle_attach;
    cfg.timeout_ms = 20000; cfg.buffer_size = 1024; cfg.buffer_size_tx = 1024;
    cfg.user_agent = "MeshSonar-Firmware/" MS_FW_VERSION;
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (c) {
      esp_http_client_set_header(c, "Content-Type", "application/json");
      esp_http_client_set_header(c, "Authorization", hb_auth);
      esp_http_client_set_header(c, "x-observer-key", key_hex);
      if (esp_http_client_open(c, hb_len) == ESP_OK) {
        size_t sent = 0;
        while (sent < hb_len) { int w = esp_http_client_write(c, hb_body + sent, hb_len - sent); if (w <= 0) break; sent += w; }
        if (sent == hb_len && esp_http_client_fetch_headers(c) >= 0) status = esp_http_client_get_status_code(c);
        else status = -2;
      }
      esp_http_client_close(c);
      esp_http_client_cleanup(c);
    }
  }
  hb_status = status;
  if (gated) MSNetGate::give();
  MSTlsWdt::end();
  hb_running = false; hb_done = true;
  jobEnd();
  vTaskDelete(nullptr);
}

static void hb_start() {
  if (hb_running || hb_state == 2) return;   // the last POST is still out: its result is taken first
  if (hb_fallback) { hb_state = 0; return; }
  if (!hb_body) hb_body = (char*) heap_caps_malloc(HB_BODY, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!hb_auth) hb_auth = (char*) heap_caps_malloc(MSToken::TOKEN_MAX + 8, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!hb_body || !hb_auth) { hb_state = 0; return; }
  hb.valid = false; cur_begin(hb, 0);
  hb_state = 1; hb_n = 0; hb_len = 0; hb_end = false;
}

static int hb_loop() {
  if (hb_state == 0) return 0;
  if (hb_state == 3) return 2;
  if (hb_state == 2) {
    if (!hb_done) return 1;
    hb_done = false;
    int st = hb_status;
    Serial.printf("UPLINK batch POST %d records -> %d\n", hb_n, st);
    if (st >= 200 && st < 300) {
      for (int i = 0; i < hb_n; i++) bk_remove(hb_seqs[i]);
      sent_total += hb_n; backlog_sent += hb_n; bk_dirty = true; bk_save();
      hb_n = 0; hb_len = 0;
      if (hb_end) { hb_state = 3; return 2; }
      hb_state = 1; return 1;
    }
    if (st == 429 || st == 503) { hb_state = 3; return 2; }   // kept; next batch
    hb_fallback = true; hb_state = 0;                          // not deployed / refused / unreachable: MQTT burst
    Serial.println("UPLINK batch endpoint unavailable: MQTT burst this boot");
    return 0;
  }
  // collecting
  if (hb_len == 0) hb_len = snprintf(hb_body, HB_BODY, "{\"iata\":\"%s\",\"messages\":[", iata_code);
  HandRec r;
  char ts[40], name[70];
  MSPayload::jsonName(the_mesh.getNodePrefs()->node_name, name, sizeof(name));
  int budget = 3;
  while (hb_n < HB_MAX && budget-- > 0) {
    int k = cur_next(hb, r, 40);
    if (k == 0) return 1;
    if (k < 0) { hb_end = true; break; }
    MSPayload::isoTime(r.ts, r.ms, ts, sizeof(ts));
    if (HB_BODY - hb_len < 1300) { hb_end = false; break; }
    if (hb_n) hb_body[hb_len++] = ',';
    int o = MSPayload::packetBody(hb_body + hb_len, HB_BODY - hb_len - 4, name, key_hex, ts, r.snr4, r.rssi, r.raw, r.len, true);
    if (o < 0) { if (hb_n) hb_len--; continue; }
    hb_len += o; hb_seqs[hb_n++] = r.seq;
  }
  if (!hb_end && hb_n < HB_MAX && HB_BODY - hb_len >= 1300) return 1;   // keep collecting next loop
  if (hb_n == 0) { hb_state = 3; return 2; }
  hb_body[hb_len++] = ']'; hb_body[hb_len++] = '}'; hb_body[hb_len] = 0;
  make_token();
  snprintf(hb_auth, MSToken::TOKEN_MAX + 8, "Bearer %s", token);
  if (!makeRoom(7168 + 1536)) return 1;   // try again next loop
  jobStart(); hb_running = true; hb_done = false;
  if (xTaskCreatePinnedToCore(hb_task, "msbatch", 7168, nullptr, 0, nullptr, 0) != pdPASS) { jobEnd(); hb_running = false; return 1; }
  hb_state = 2;
  return 1;
}
#else
static void hb_start() {}
static int hb_loop() { return 0; }
#endif

uint32_t handoffAck(uint32_t a, uint32_t b) {
  if (b < a) return 0;
  uint32_t removed = 0;
  for (int i = 0; i < nbk; i++) {
    if (bk[i].to < a || bk[i].from > b) continue;
    uint32_t lo = a > bk[i].from ? a : bk[i].from, hi = b < bk[i].to ? b : bk[i].to;
    removed += hi - lo + 1;
    if (lo == bk[i].from && hi == bk[i].to) { memmove(&bk[i], &bk[i + 1], (nbk - i - 1) * sizeof(Range)); nbk--; i--; }
    else if (lo == bk[i].from) bk[i].from = hi + 1;
    else if (hi == bk[i].to) bk[i].to = lo - 1;
    else if (nbk < MAX_RANGES) { memmove(&bk[i + 2], &bk[i + 1], (nbk - i - 1) * sizeof(Range)); bk[i + 1] = { hi + 1, bk[i].to }; bk[i].to = lo - 1; nbk++; i++; }
    else { bk_kept += hi - lo + 1; removed -= hi - lo + 1; }   // no room to split: kept pending, sent again later (counted)
  }
  app_ack_ms = millis() | 1;
  if (removed) { sent_total += removed; backlog_sent += removed; bk_dirty = true; bk_save(); }
  return removed;
}

}  // namespace MSUplink

namespace MSUplink { void setTapDebug(bool on) { tap_debug = on; } }

