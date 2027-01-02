#include "MSUplink.h"
#include "../board/MSBoard.h"
#include "MSMqttWorker.h"
#include "MSWifi.h"
#include "MSCmd.h"
#include "MSToken.h"
#include "MSFsWriter.h"
#include "MSRoute.h"
#include "MSInbox.h"
#include "MSBrokers.h"
#include "MSPayload.h"
#include "MSJournal.h"
#include "MSRegions.h"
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
class UITask;
namespace MSUI { extern UITask* T; bool my_position(double& lat, double& lon); }   // src/ui/MSUIMap.cpp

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

// ------------------------------------------------------------------ records: the journal (MSJournal, partition "mslog")
// Every packet heard (and every GPS point) is one journal record with its own region, decided when it is heard
// (region_at). The drains (MQTT live and backlog, the Wi-Fi batch, the phone's BK_GET) read the journal and mark a
// record delivered only once the far end confirmed it (PUBACK, HTTP 2xx, BK_ACK).
using MSJ::Rec;
static uint32_t backlog_sent = 0;
static portMUX_TYPE q_mux = portMUX_INITIALIZER_UNLOCKED;
// Hand off v2 (docs/handoff-protocol.md): the newest records heard in Hand off mode, so MSHandoff can push each one to the
// app at once (PUSH_LIVE_REC) while it also stays in the journal until the app acks it. PSRAM, 16 records.
static const int RECENT_N = 16;
static Rec* recent = nullptr;
static int recent_w = 0, recent_n = 0;
struct Flight { int msg_id; uint32_t seq; uint32_t at; bool backlog; };
static const int FLIGHT_MAX = 12;
static Flight flight[FLIGHT_MAX]; static int nflight = 0;
static volatile int ack_ring[32]; static volatile uint32_t ack_w = 0; static uint32_t ack_r = 0;
static uint32_t live_window_s = 3300;
static uint32_t boot_seq = 0;   // first seq of this boot: the live drain starts here
// Oldest backlog the server takes: 7 days (the ingest's backlog rule, meshsonar-infra PR #63, is live), less 10 minutes of
// margin for clock error. Console "bkmax N" changes it (saved).
static const uint32_t BACKLOG_MAX_DEFAULT = 7 * 86400 - 600;
static const uint32_t SERVER_MAX = 7 * 86400 - 600;
static uint32_t backlog_max_s = BACKLOG_MAX_DEFAULT;

// counters
static uint32_t heard_total = 0, sent_total = 0, dropped = 0, logged = 0, gps_points = 0;
static volatile uint32_t app_ack_ms = 0;   // last BK_ACK from a MeshSonar app (S7: the radio stays off MQTT meanwhile)
static int8_t best_snr4 = -128;
static uint16_t hour_bins[24]; static uint32_t hour_base = 0;   // hour_base = epoch hour of bin 23
static uint32_t sent_hour_count = 0, sent_hour_start = 0;
static uint32_t heard_hour_count = 0, heard_hour_start = 0;
struct HopSeen { uint32_t ts; uint8_t hop; };
// PSRAM, allocated on first use (Arduino adds PSRAM to the heap after static constructors run)
static HopSeen* hops_buf = nullptr;
static HopSeen* hop_table() { if (!hops_buf) hops_buf = (HopSeen*) heap_caps_calloc(256, sizeof(HopSeen), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); return hops_buf; }
#define hops_seen (hop_table())
static int hops_idx = 0;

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
static void fill_position(int32_t& lat, int32_t& lon) {
  lat = lon = 0;
  LocationProvider* lp = sensors.getLocationProvider();
  if (lp && lp->isValid()) { lat = lp->getLatitude(); lon = lp->getLongitude(); }
}

static int32_t last_lat = 0, last_lon = 0; static bool last_pos = false;   // last GPS fix this boot
// One margin around a region box everywhere (R7): 0.2 deg (MSRegions::MARGIN).
static const float REGION_MARGIN = MSRegions::MARGIN;
static bool in_box(const float bb[4], int32_t lat, int32_t lon) {
  const float m = REGION_MARGIN; double la = lat / 1e6, lo = lon / 1e6;
  return !(lo < bb[0] - m || lo > bb[2] + m || la < bb[1] - m || la > bb[3] + m);
}

// ---- region of a record, decided when it is heard (plan C 3.2)
// 1. a region set by hand (Settings, or the app's setIata) holds for everything;
// 2. the record's own GPS fix, looked up in the region table kept on the radio (MSRegions);
// 3. else where the radio is (MSUI::my_position: last fix, map pack area, Settings), cached for 5 s;
// 4. without the table: the current region if the position is inside its box.
// Nothing found: "pending" (no code). A later GPS fix resolves recent pending records (pending_resolve); the rest are
// held, never filed under whatever region is current at upload time.
static bool manual_region() { return (iata_explicit || region_manual) && strlen(iata_code) == 3; }
static bool code_for(int32_t lat, int32_t lon, char out[4]) {
  if (!lat && !lon) return false;
  if (MSRegions::lookup(lat / 1e6, lon / 1e6, out)) return true;
  if (strlen(iata_code) == 3 && region_bb_ok && in_box(region_bb, lat, lon)) { memcpy(out, iata_code, 4); return true; }
  return false;
}
static void region_at(int32_t lat, int32_t lon, char out[4]) {
  out[0] = 0;
  if (manual_region()) { memcpy(out, iata_code, 4); return; }
  if (lat || lon) { if (!code_for(lat, lon, out)) out[0] = 0; return; }
  static char cached[4] = ""; static uint32_t at = 0;
  if (!at || millis() - at > 5000) {
    at = millis() | 1; cached[0] = 0;
    double la, lo;
    if (MSUI::T && MSUI::my_position(la, lo) && !code_for((int32_t)(la * 1e6), (int32_t)(lo * 1e6), cached)) cached[0] = 0;
  }
  memcpy(out, cached, 4);
}

// records heard with no region, waiting for the next GPS fix (RAM; at most 30 min old when it comes)
struct PendReg { uint32_t seq, ts; };
static const int PR_N = 256;
static PendReg* pr = nullptr; static int pr_n = 0;
static uint32_t pr_dropped = 0;   // pending records that never got a fix in time (held in the journal, they expire)
static void pending_note(uint32_t seq, uint32_t ts) {
  if (!pr) return;
  if (pr_n == PR_N) { memmove(pr, pr + 1, (PR_N - 1) * sizeof(PendReg)); pr_n--; pr_dropped++; }
  pr[pr_n++] = { seq, ts };
}
static void pending_resolve(int32_t lat, int32_t lon) {
  if (!pr_n) return;
  char code[4];
  if (!code_for(lat, lon, code)) return;
  uint32_t now = rtc_clock.getCurrentTime(), n = 0;
  for (int i = 0; i < pr_n; i++) {
    if (now >= pr[i].ts && now - pr[i].ts <= 1800) { MSJournal::setRegion(pr[i].seq, code); n++; }
    else pr_dropped++;
  }
  Serial.printf("UPLINK %lu record(s) heard without a position filed under %s\n", (unsigned long)n, code);
  pr_n = 0;
}

static RfPkt* rf_ring = nullptr; static volatile uint32_t rf_n = 0;   // PSRAM
// called from MeshCore's loop through the tap interface
static void (*raw_hook)(const uint8_t*, size_t, int8_t) = nullptr;
void setRawHook(void (*hook)(const uint8_t*, size_t, int8_t)) { raw_hook = hook; }
#ifdef MS_TDECK_UI
static const int RAW_MORE = 10;
#else
static const int RAW_MORE = 6;
#endif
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
  if (!cap_on || !MSJournal::ready()) return;
  size_t rawlen = len - 3;
  if (rawlen == 0 || rawlen > MSJ::RAW_MAX) return;
  static Rec r;   // ~220 bytes: off the stack
  r.seq = 0;
  r.ts = rtc_clock.getCurrentTime();
  r.ms = millis() % 1000;
  fill_position(r.lat, r.lon);
  r.snr4 = (int8_t)f[1];
  r.rssi = (int8_t)f[2];
  r.kind = MSJ::K_PACKET;
  // always journalled when sharing is on, also while a v1 app publishes live itself (S6: the server drops the copy)
  r.flags = share_on ? MSJ::F_UPLOAD : 0;
  r.len = rawlen;
  memcpy(r.raw, f + 3, rawlen);
  region_at(r.lat, r.lon, r.region);
  heard_total++;
  if (r.snr4 > best_snr4) best_snr4 = r.snr4;
  bump_hour(r.ts);
  note_last_hop(r.raw, r.len, r.ts);
  if (millis() - heard_hour_start > 3600000UL) { heard_hour_start = millis(); heard_hour_count = 0; }
  heard_hour_count++;

  // extra brokers: live only, and only for packets of the region they are connected under
  if (share_on && iata_code[0] && strcmp(r.region, iata_code) == 0) MSBrokers::onPacket(r.ts, r.ms, r.snr4, r.rssi, r.raw, r.len);
  if (!MSJournal::add(r)) return;   // RAM queue full: counted in MSJournal::lost()
  logged++;
  if (share_on && !r.region[0]) pending_note(r.seq, r.ts);
  // live push to the MeshSonar app (liveAfter leaves out what the connected app cannot take; that waits in the journal)
  if (recent && share_on && share_mode == SHARE_HANDOFF && r.region[0]) {
    portENTER_CRITICAL(&q_mux);
    recent[recent_w] = r; recent_w = (recent_w + 1) % RECENT_N; if (recent_n < RECENT_N) recent_n++;
    portEXIT_CRITICAL(&q_mux);
  }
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
    else if (len && MSRoute::deliver(this, src)) {            // replies to a phone app's commands are not ours
      if (!MSInbox::tapFrame(src, len)) MSCmd::onFrame(src, len);   // the inbox's own pulls are not the UI's
    }
    return len;
  }
  size_t checkRecvFrame(uint8_t dest[]) override {
    size_t n = MSCmd::takeFrame(dest);
    if (n == 0) n = MSInbox::tapTake(dest);   // move MeshCore's RAM queue into the saved inbox (MSInbox.h)
    if (n > 0) MSRoute::onCommand(this, dest[0]);
    return n;
  }
};
static MSTap tap;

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
// Each client has its own context: a client being stopped on the worker (MSMqttWorker) can still send events, which
// must not change the state of the client that replaced it, and its watchdog exemption ends only once it is destroyed.
struct MqCtx { volatile bool wdt_off; volatile bool current; };
static MqCtx* ctx = nullptr;   // context of `client`
static portMUX_TYPE ctx_mux = portMUX_INITIALIZER_UNLOCKED;
static void mq_wdt(MqCtx* c, bool off) {
  bool change; portENTER_CRITICAL(&ctx_mux); change = c->wdt_off != off; c->wdt_off = off; portEXIT_CRITICAL(&ctx_mux);
  if (!change) return;
  if (off) MSTlsWdt::begin(); else MSTlsWdt::end();
}
static void ctx_retired(void* arg) {   // on the worker, after the client is destroyed: no more events can come
  MqCtx* c = (MqCtx*)arg;
  mq_wdt(c, false);
  heap_caps_free(c);
}
static void mqtt_event(void* arg, esp_event_base_t base, int32_t id, void* data) {
  (void)base;
  MqCtx* c = (MqCtx*)arg;
  if (id == MQTT_EVENT_BEFORE_CONNECT) mq_wdt(c, true);
  else if (id == MQTT_EVENT_CONNECTED || id == MQTT_EVENT_DISCONNECTED || id == MQTT_EVENT_ERROR) mq_wdt(c, false);
  if (!c->current) return;   // a client being stopped: its events are not ours any more
  if (id == MQTT_EVENT_CONNECTED) { mq_up = true; strcpy(state, "Connected to MeshSonar"); last_status = 0; Serial.println("UPLINK connected"); }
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
  if (MSMqttWorker::retiring()) return;   // the previous session is still closing on the worker: one session at a time
  if (!ctx) ctx = (MqCtx*) heap_caps_calloc(1, sizeof(MqCtx), MALLOC_CAP_8BIT);
  if (!ctx) { snprintf(state, sizeof(state), "Uplink could not start"); return; }
  ctx->wdt_off = false; ctx->current = true;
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
  cfg.task_stack = 6144;   // TLS handshake with the certificate bundle (ECDSA verify, software SHA when the DMA buffer cannot be had) overflowed 4608 on the V4 (2.3.1 test, 2026-12-13)
  cfg.reconnect_timeout_ms = 15000;
  cfg.network_timeout_ms = 15000;
  client = esp_mqtt_client_init(&cfg);
  if (!client) { snprintf(state, sizeof(state), "Uplink could not start"); return; }
  esp_mqtt_client_register_event(client, (esp_mqtt_event_id_t)ESP_EVENT_ANY_ID, mqtt_event, ctx);
  esp_mqtt_client_start(client);
  snprintf(state, sizeof(state), "Connecting to MeshSonar");
}

// never waits: the worker stops and destroys the client (esp_mqtt_client_stop blocks while the client connects)
static void mqtt_stop() {
  if (!client) return;
  ctx->current = false;
  MSMqttWorker::retire(client, ctx_retired, ctx);
  client = nullptr; ctx = nullptr; mq_up = false;
  nflight = 0;   // messages of the old session are never acked; the records simply stay waiting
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
  if (client) {   // stopped on the worker: the room comes when it is destroyed; the caller asks again (roomComing)
    mqtt_stop();
    snprintf(state, sizeof(state), "Paused while a download runs");
  }
  if (client || MSMqttWorker::retiring()) { yielded = true; job_end_ms = millis(); }
  return false;
}
bool roomComing() { return MSMqttWorker::retiring() > 0; }
void jobStart() { jobs = jobs + 1; }
void jobEnd() { if (jobs > 0) jobs = jobs - 1; job_end_ms = millis(); }

#ifndef MS_MODEL_NAME
  #define MS_MODEL_NAME "Heltec V4 + Expansion Kit (MeshSonar)"
#endif
static int publish_packet(const Rec& r, bool backlog) {
  char topic[96], ts[40], name[70];
  MSPayload::topic(topic, sizeof(topic), r.region, key_hex, "packets");   // the record's own region (plan C 3.2)
  MSPayload::isoTime(r.ts, r.ms, ts, sizeof(ts));
  MSPayload::jsonName(the_mesh.getNodePrefs()->node_name, name, sizeof(name));
  static char body[1280];   // worst case with the observer fields (184-byte raw, 64-hop path) is about 1060
  int o = MSPayload::packetBody(body, sizeof(body), name, key_hex, ts, r.snr4, r.rssi, r.raw, r.len, backlog);
  if (o < 0) return -1;
  // QoS 1 for live too: cleared only on the broker's ack (S5). Sent by the worker; the message id comes back as a result.
  return MSMqttWorker::publish(client, topic, body, o, 1, r.seq, true) ? 0 : -1;
}

// status JSON for MeshSonar and the extra brokers (MSBrokers); PSRAM extra buffer allocated once (UI loop only)
static int build_status(char* body, size_t body_n) {
  char ts[40], name[70];
  MSPayload::isoTime(rtc_clock.getCurrentTime(), 0, ts, sizeof(ts));
  MSPayload::jsonName(the_mesh.getNodePrefs()->node_name, name, sizeof(name));
  NodePrefs* p = the_mesh.getNodePrefs();
  MSPayload::Status st = { name, key_hex, ts, MS_FW_VERSION, MS_MODEL_NAME, p->freq, p->bw, p->sf, p->cr,
                           (uint32_t)(millis() / 1000), (unsigned)board.getBattMilliVolts(), heard_total };
  st.temp_c = temperatureRead(); st.has_temp = true;   // ESP32-S3 internal sensor (2.1.x test, Conditions)
  // MeshSonar identity and flags for the app and the server ("meshsonar" object, ignored by the ingest's status row).
  static char* extra = nullptr;
  const size_t EXTRA_N = 200;
  if (!extra) extra = (char*) heap_caps_malloc(EXTRA_N, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (extra && MSPayload::statusExtra(extra, EXTRA_N, MS_FW_VERSION, MS_CORE_VERSION, MS_FW_BOARD, cap_on, share_on, wd_on, linked(), MS_APP_API_VERSION) > 0)
    st.meshsonar_json = extra;
  return MSPayload::statusBody(body, body_n, st);
}

int statusJson(char* out, size_t n) { return build_status(out, n); }

static void publish_status(const char* region) {
  char topic[96];
  MSPayload::topic(topic, sizeof(topic), region, key_hex, "status");
  static char* body = nullptr;
  const size_t BODY_N = 800;
  if (!body) body = (char*) heap_caps_malloc(BODY_N, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!body) return;
  int o = build_status(body, BODY_N);
  if (o > 0) MSMqttWorker::publish(client, topic, body, o, 0, 0, false);
}

// ---- MQTT drains. Live: records of this boot under 55 min old, oldest first from where it stopped. Backlog: everything
// else waiting, oldest first, in passes over the journal. Both publish at QoS 1 and mark the record delivered on the
// broker's PUBACK; a record with no ack in 60 s simply stays waiting.
static uint32_t live_cur = 0, bk_cur = 0;
static uint32_t bk_next_pass = 0;
static bool bk_pass_done = false;   // the backlog reader finished a whole pass (ends a Wi-Fi batch)
static uint32_t drain_now = 0;

static bool flying(uint32_t seq) { for (int k = 0; k < nflight; k++) if (flight[k].seq == seq) return true; return false; }
static bool uploadable(const Rec& r) { return r.kind == MSJ::K_PACKET && r.region[0] && drain_now - r.ts <= SERVER_MAX; }
static bool want_live(const Rec& r, void*) { return uploadable(r) && drain_now - r.ts <= live_window_s && !flying(r.seq); }
static bool want_backlog(const Rec& r, void*) {
  if (!uploadable(r) || flying(r.seq)) return false;
  if (share_mode == SHARE_LIVE && r.seq >= boot_seq && drain_now - r.ts < live_window_s) return false;   // the live drain's
  return drain_now - r.ts <= backlog_max_s;   // older: held until the server takes older backlog
}

static uint32_t to_upload() { uint32_t w = MSJournal::waiting(), p = MSJournal::waitingIn(""); return w > p ? w - p : 0; }

static const int MID_QUEUED = -2;   // handed to the worker, message id not known yet
static bool publish_one(const Rec& r, bool backlog) {
  if (publish_packet(r, backlog) < 0) return false;
  flight[nflight++] = { MID_QUEUED, r.seq, millis(), backlog };
  bucket -= 1;
  return true;
}

static void bucket_fill() {
  uint32_t now_ms = millis();
  bucket += (now_ms - bucket_ms) * (50.0f / 60000.0f);   // stay under the broker's 60/min
  if (bucket > 100) bucket = 100;
  bucket_ms = now_ms;
}

static void bk_acks() {
  uint32_t tag; int mid0;
  while (MSMqttWorker::takeResult(tag, mid0)) {   // message ids of what the worker published
    for (int k = 0; k < nflight; k++) if (flight[k].seq == tag && flight[k].msg_id == MID_QUEUED) {
      if (mid0 < 0) flight[k] = flight[--nflight]; else flight[k].msg_id = mid0;   // not sent: stays waiting
      break;
    }
  }
  while (ack_r != ack_w) {
    int mid = ack_ring[ack_r % 32]; ack_r++;
    for (int k = 0; k < nflight; k++) if (flight[k].msg_id == mid) {
      MSJournal::mark(flight[k].seq, flight[k].seq);
      sent_total++; if (flight[k].backlog) backlog_sent++;
      if (millis() - sent_hour_start > 3600000UL) { sent_hour_start = millis(); sent_hour_count = 0; }
      sent_hour_count++;
      flight[k] = flight[--nflight];
      break;
    }
  }
  for (int k = 0; k < nflight; k++) if (millis() - flight[k].at > 60000) { flight[k] = flight[--nflight]; k--; }   // no ack: still waiting
}

static void drain_live() {
  drain_now = rtc_clock.getCurrentTime();
  static Rec r;
  while (bucket >= 1 && nflight < FLIGHT_MAX - 4) {   // leave room in flight for the backlog
    uint32_t res;
    int k = MSJournal::next(live_cur, true, want_live, nullptr, r, 2, &res);
    if (k != 1) { if (res > live_cur) live_cur = res; break; }
    live_cur = r.seq + 1;
    if (!publish_one(r, false)) break;
  }
}

static void bk_step() {
  if (bucket < 6 || nflight >= 8) return;   // live traffic first; keep headroom under the broker limit
  if ((int32_t)(millis() - bk_next_pass) < 0) return;
  drain_now = rtc_clock.getCurrentTime();
  static Rec r;
  // one record a pass: each may read 8 KB of flash, slow while the flash writer is at work (eight in a row held the loop 2.4 s)
  uint32_t res;
  int k = MSJournal::next(bk_cur, true, want_backlog, nullptr, r, 2, &res);
  if (k == 0) { bk_cur = res; return; }
  if (k < 0) { bk_cur = 0; bk_next_pass = millis() + 120000; bk_pass_done = true; return; }   // a full pass; again in 2 min
  bk_cur = r.seq + 1;
  publish_one(r, true);
}

static void hb_start();
static int hb_loop();

// ------------------------------------------------------------------ migration from the 0.4 SPIFFS log
// Once (NVS msup/jmig): records still pending in /msbk.bin ranges are copied from /mslog.old and /mslog.bin into the
// journal, with their region looked up from their own position (pending when they have none). The old files are
// deleted at the next start, when the journal has everything: they held up to 2.4 MB that nothing used.
static void import_old_log() {
  Preferences p;
  if (p.begin("msup", true)) { bool done = p.getBool("jmig", false), gone = p.getBool("jdel", false); p.end();
    if (done && gone) return;
    if (done) {
      uint32_t t0 = millis();
      if (p.begin("msup", false)) { p.putBool("jdel", true); p.end(); }   // first: one try only, whatever happens
      for (const char* f : { "/mslog.old", "/mslog.bin", "/msbk.bin" }) if (SPIFFS.exists(f)) SPIFFS.remove(f);
      Serial.printf("UPLINK old log deleted in %lu ms\n", (unsigned long)(millis() - t0));
      return;
    }
  }
  struct Range { uint32_t from, to; };
  Range bk[24]; int nbk = 0;
  File b = SPIFFS.open("/msbk.bin", FILE_READ);
  if (b) {
    uint8_t hdr[8];
    if (b.read(hdr, 8) == 8 && hdr[0] == 'M' && hdr[1] == 'B' && hdr[2] == 'K' && hdr[3] == 1 && hdr[5] <= 24) {
      uint32_t off; b.read((uint8_t*)&off, 4);
      nbk = hdr[5];
      if ((int)b.read((uint8_t*)bk, nbk * sizeof(Range)) != (int)(nbk * sizeof(Range))) nbk = 0;
    }
    b.close();
  }
  uint32_t n = 0, now = rtc_clock.getCurrentTime();
  static Rec r;
  const char* files[2] = { "/mslog.old", "/mslog.bin" };
  for (int fi = 0; fi < 2 && nbk; fi++) {
    File f = SPIFFS.open(files[fi], FILE_READ);
    if (!f) continue;
    uint8_t hdr[24];
    while (f.read(hdr, 24) == 24 && hdr[0] == 0xA5) {
      uint32_t seq, ts; memcpy(&seq, hdr + 4, 4); memcpy(&ts, hdr + 8, 4);
      r.kind = hdr[1]; r.len = hdr[2];
      if (r.len > MSJ::RAW_MAX || (r.len && f.read(r.raw, r.len) != r.len)) break;
      bool pend = false;
      for (int i = 0; i < nbk; i++) if (seq >= bk[i].from && seq <= bk[i].to) { pend = true; break; }
      if (!pend || r.kind != 0 || !((hdr[15] & 0x80) == 0 || (hdr[15] & 1))) continue;
      if (now > 1700000000 && now - ts > SERVER_MAX) continue;
      r.seq = 0; r.ts = ts; memcpy(&r.ms, hdr + 12, 2); r.snr4 = (int8_t)hdr[3]; r.rssi = (int8_t)hdr[14];
      memcpy(&r.lat, hdr + 16, 4); memcpy(&r.lon, hdr + 20, 4);
      r.flags = MSJ::F_UPLOAD;
      if (!code_for(r.lat, r.lon, r.region)) r.region[0] = 0;
      while (!MSJournal::add(r)) { MSJournal::flushSoon(); delay(20); }   // setup: wait for the journal task
      n++;
    }
    f.close();
  }
  MSJournal::flushSoon();
  if (p.begin("msup", false)) { p.putBool("jmig", true); p.end(); }
  Serial.printf("UPLINK %lu pending record(s) moved from the old log into the journal\n", (unsigned long)n);
}

// ------------------------------------------------------------------ public
void begin(MultiSerialInterface* mux) {
  MSMqttWorker::begin();   // at boot, while internal RAM is in one piece
  load_prefs();
  rf_ring = (RfPkt*) heap_caps_calloc(48, sizeof(RfPkt), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  recent = (Rec*) heap_caps_calloc(RECENT_N, sizeof(Rec), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  pr = (PendReg*) heap_caps_calloc(PR_N, sizeof(PendReg), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  MSRegions::begin();
  MSJournal::begin();
  Preferences p;
  if (p.begin("msup", true)) {
    MSJournal::raiseSeq(p.getUInt("seq", 0) + 100);   // above every seq the 0.4 log gave out (an app may remember them)
    uint32_t m = p.getUInt("bkmax", BACKLOG_MAX_DEFAULT); backlog_max_s = m == 3300 ? BACKLOG_MAX_DEFAULT : m;
    p.end();
  }
  import_old_log();
  boot_seq = MSJournal::nextSeq();
  live_cur = boot_seq;
  token = (char*) heap_caps_calloc(1, MSToken::TOKEN_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!token) token = (char*) calloc(1, MSToken::TOKEN_MAX);
  MSToken::hexUpper(the_mesh.self_id.pub_key, 32, key_hex);
  snprintf(username, sizeof(username), "v1_%s", key_hex);
  snprintf(client_id, sizeof(client_id), "meshsonar_%.13s", key_hex);
  MSBrokers::begin(key_hex);
  MSBrokers::setStatusBuilder(build_status);
  mbedtls_platform_set_calloc_free(tls_calloc, free);
  if (mux) mux->addInterface(InterfaceType::NONE, &tap);
  strcpy(state, share_mode == SHARE_LIVE ? "Waiting for Wi-Fi" : share_on ? "Waiting for the phone or Wi-Fi" : "Sharing off");
}

static void update_region();

void loop() {
  uint32_t now = millis();
  MS_PROF("u.brokers", MSBrokers::loop());
  { int32_t la, lo; fill_position(la, lo);
    if (la || lo) { last_lat = la; last_lon = lo; last_pos = true; pending_resolve(la, lo); } }
  static uint32_t last_reg = 0;
  if (!last_reg || now - last_reg > 5000) { last_reg = now | 1; update_region(); }
  static uint32_t last_exp = 0;   // hourly: waiting records older than the server takes are dropped (counted)
  if (rtc_clock.getCurrentTime() > 1700000000 && (!last_exp || now - last_exp > 3600000UL)) {
    last_exp = now | 1; MSJournal::expireBefore(rtc_clock.getCurrentTime() - SERVER_MAX);
  }

  // wardrive: a GPS point every 15 s while the fix is valid (journalled, never uploaded)
  static uint32_t last_pt = 0;
  if (cap_on && wd_on && now - last_pt > 15000) {
    last_pt = now;
    static Rec r;
    fill_position(r.lat, r.lon);
    if (r.lat || r.lon) {
      r.seq = 0; r.ts = rtc_clock.getCurrentTime(); r.ms = 0; r.kind = MSJ::K_GPS; r.len = 0; r.flags = 0; r.snr4 = 0; r.rssi = 0;
      region_at(r.lat, r.lon, r.region);
      if (MSJournal::add(r)) gps_points++;
    }
  }

  bool wifi_ok = MSWifi::connected() && MSWifi::timeSynced();
  bool want;
  uint32_t waiting = to_upload();
  if (share_mode == SHARE_HANDOFF) {
    // Wi-Fi batch: every 15 min, when more than 200 wait, or when Wi-Fi comes up, open MQTT, publish the backlog (QoS 1,
    // acks clear it), close. Never held open.
    static bool batch = false, was_wifi = false; static uint32_t batch_start = 0, last_batch = 0;
    bool edge = wifi_ok && !was_wifi; was_wifi = wifi_ok;
    // while the MeshSonar app on Bluetooth is taking the backlog (phone_live), the radio stays off MQTT: the broker
    // takes one session per radio key, and the app publishes as the radio
    // S7: nor while a MeshSonar app (v2) acked a hand-off in the last 60 s: it is uploading as this radio
    bool app_active = app_ack_ms && now - app_ack_ms < 60000;
    if (!batch && wifi_ok && !phone_live && !app_active && waiting > 0 && jobs == 0 && !paused_for_job() &&
        (edge || last_batch == 0 || now - last_batch > 15UL * 60000 || (waiting > 200 && now - last_batch > 60000)) &&
        heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) >= 6144) {
      batch = true; batch_start = now; bk_cur = 0; bk_next_pass = 0; bk_pass_done = false;
      Serial.printf("UPLINK batch start, %lu to upload\n", (unsigned long)waiting);
      hb_start();
    }
    int h = 0; if (batch) MS_PROF("u.hbloop", h = hb_loop());   // HTTPS batch (MS_HTTPS_BATCH): 0 use the MQTT burst, 1 working, 2 finished
    if (batch && (!wifi_ok || phone_live || (app_active && h != 1) || h == 2 || (h == 0 && (bk_pass_done || waiting == 0) && nflight == 0) || now - batch_start > 10UL * 60000)) {
      batch = false; last_batch = now ? now : 1;
      Serial.printf("UPLINK batch end, %lu left\n", (unsigned long)waiting);
    }
    want = batch && h == 0 && !paused_for_job();
    if (!client) snprintf(state, sizeof(state), phone_live || app_active ? "%lu to the phone app" : "%lu to upload", (unsigned long)waiting);
  } else {
    want = share_mode == SHARE_LIVE && wifi_ok && !paused_for_job();
  }
  // Records carry their own region; the status message (battery, uptime) needs one too. With no GPS fix the last position
  // names it, as it does for what is heard: until 2.4.4 a radio indoors dropped MQTT after every packet and never sent a
  // status, so the site kept an old battery value.
  char here[4] = "";
  if (iata_code[0]) snprintf(here, sizeof(here), "%.3s", iata_code); else region_at(0, 0, here);
  if (want && !here[0] && waiting == 0) {
    want = false;
    if (!client && share_mode == SHARE_LIVE) strcpy(state, "Waiting for the MeshSonar region (GPS + Wi-Fi, or Settings > MeshSonar region)");
  }
  if (want && !client) MS_PROF("u.mqttstart", mqtt_start());
  MSBoard::g_step = "u.after";
  if (!want && client) { MSBoard::g_step = "u.mqttstop"; mqtt_stop(); if (share_mode != SHARE_HANDOFF) strcpy(state, share_on ? "Waiting for Wi-Fi" : "Sharing off"); }
  if (client && rtc_clock.getCurrentTime() + 600 > token_exp) { MSBoard::g_step = "u.tokenstop"; mqtt_stop(); }   // new token before the old one expires
  if (client && mq_up) {
    bucket_fill();
    bk_acks();
    if (share_mode == SHARE_LIVE) MS_PROF("u.drain", drain_live());
    MS_PROF("u.bkstep", bk_step());
    if (here[0] && (last_status == 0 || now - last_status > 300000)) { last_status = now ? now : 1; MS_PROF("u.status", publish_status(here)); }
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
// MSNetStats, each loop: the region it picked by position (or by hand), kept as one input of update_region.
// By code (from our own IATA) does not count.
static char net_code[8] = ""; static float net_bb[4]; static bool net_ok = false, net_manual = false;
void setRegion(const char* code, const float bbox[4], bool trusted, bool manual) {
  bool ok = trusted && code && strlen(code) == 3;
  if (ok && !manual && !last_pos) ok = false;   // picked by position: needs a GPS fix this boot to confirm it
  if (ok && !manual && last_pos && !in_box(bbox, last_lat, last_lon)) ok = false;   // moved away from it
  net_ok = ok; net_manual = ok && manual;
  if (ok) { strncpy(net_code, code, 3); net_code[3] = 0; for (char* x = net_code; *x; x++) *x = toupper(*x); memcpy(net_bb, bbox, sizeof(net_bb)); }
}

// The current region (screen, BK_INFO_RESP, status topic, extra brokers). Records do not depend on it: each has its
// own. Set by hand > the region table on the radio at this boot's GPS fix (works with no network: R1) > MSNetStats.
static void update_region() {
  if (iata_explicit) return;
  const char* code = nullptr; const float* bb = nullptr; bool manual = false;
  char c[4]; float b[4];
  if (net_ok && net_manual) { code = net_code; bb = net_bb; manual = true; }
  else if (last_pos && MSRegions::lookup(last_lat / 1e6, last_lon / 1e6, c, b)) { code = c; bb = b; }
  else if (net_ok) { code = net_code; bb = net_bb; }
  if (!code) {
    if (iata_code[0]) { iata_code[0] = 0; region_bb_ok = false; region_manual = false; Serial.println("UPLINK region unknown"); }
    return;
  }
  if (strcasecmp(iata_code, code) != 0 || !region_bb_ok || region_manual != manual) {
    strncpy(iata_code, code, sizeof(iata_code) - 1); iata_code[sizeof(iata_code) - 1] = 0;
    for (char* x = iata_code; *x; x++) *x = toupper(*x);
    memcpy(region_bb, bb, sizeof(region_bb)); region_bb_ok = true; region_manual = manual;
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
  s.dropped = dropped; s.logged = logged; s.pending_old = MSJournal::waiting(); s.gps_points = gps_points;
  s.lost = MSJournal::lost(); s.expired = MSJournal::expired(); s.resent = pr_dropped;
  s.best_snr4 = best_snr4; s.mqtt_connected = mq_up;
  static uint32_t lb = 0, lb_at = 0;
  if (millis() - lb_at > 10000 || lb_at == 0) { lb = MSJournal::bytesUsed(); lb_at = millis(); }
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
// Same thread as loop() (the Arduino loop task). Which records an app is offered: MSHandRec::offered. What a v1/v2 app
// cannot take waits for the Wi-Fi batch or a v3 app.
static uint32_t hf_cur = 0; static bool hf_end = false, hf_all = false;
void setHandoffAllRegions(bool on) { hf_all = on; }
static void to_hand(const Rec& x, HandRec& o) {
  o.seq = x.seq; o.ts = x.ts; o.ms = x.ms; o.lat = x.lat; o.lon = x.lon; o.snr4 = x.snr4; o.rssi = x.rssi;
  o.kind = x.kind; o.len = x.len; memcpy(o.region, x.region, 4); memcpy(o.raw, x.raw, x.len);
}
static bool want_phone(const Rec& r, void*) {
  return r.kind == MSJ::K_PACKET && MSHandRec::offered(r.region, iata_code, hf_all) && drain_now - r.ts <= SERVER_MAX;
}

uint32_t pendingCount() { return MSJournal::waiting(); }
uint32_t phonePending() { if (hf_all) return to_upload(); return strlen(iata_code) == 3 ? MSJournal::waitingIn(iata_code) : 0; }
void setPhoneLive(bool on) { if (on != phone_live) Serial.printf("HANDOFF phone live %s\n", on ? "on" : "off"); phone_live = on; }
bool phoneLive() { return phone_live; }

bool liveAfter(uint32_t seq, HandRec& o) {   // the oldest recent record with a seq above `seq`
  bool found = false;
  portENTER_CRITICAL(&q_mux);
  for (int i = 0; i < recent_n && recent; i++) {
    const Rec& x = recent[(recent_w - recent_n + i + RECENT_N) % RECENT_N];
    if (x.seq > seq && MSHandRec::offered(x.region, iata_code, hf_all)) { to_hand(x, o); found = true; break; }
  }
  portEXIT_CRITICAL(&q_mux);
  return found;
}
uint32_t newestSeq() { return MSJournal::nextSeq() - 1; }
uint32_t pendingFirst() { return MSJournal::firstWaitingSeq(); }
uint32_t pendingLast() { uint32_t l = MSJournal::lastWaitingSeq(), q = MSJournal::nextSeq() - 1; return MSJournal::queued() && q > l ? q : l; }
// what BK_DONE reports: 0 once the reader reached the end (the app stops asking), else at least 1
uint32_t pendingAfter(uint32_t seq) {
  (void)seq;
  if (hf_end) return 0;
  uint32_t n = phonePending();
  return n ? n : 1;
}
void flushNow() { MSJournal::flushSoon(); }

void handoffBegin(uint32_t from_seq) { hf_cur = from_seq; hf_end = false; }
uint32_t handoffDropOrphans() { return 0; }   // the journal has no range list that could hold orphans
int handoffNext(HandRec& o, int budget) {
  if (!hf_all && strlen(iata_code) != 3) { hf_end = true; return -1; }
  drain_now = rtc_clock.getCurrentTime();
  static Rec r;
  uint32_t res;
  int k = MSJournal::next(hf_cur, true, want_phone, nullptr, r, budget >= 40 ? 2 : 1, &res);
  if (k == 0) { hf_cur = res; return 0; }
  if (k < 0) { hf_end = true; return -1; }
  hf_cur = r.seq + 1;
  to_hand(r, o);
  return 1;
}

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
static char hb_region[4] = ""; static const int HB_REGIONS = 8; static char hb_done[HB_REGIONS][4]; static int hb_ndone = 0; static uint32_t hb_cur = 0;
static bool hb_fallback = false;      // this boot: the endpoint is not there, use MQTT
static bool hb_end = false;           // the reader reached the end
static volatile bool hb_running = false, hb_done = false; static volatile int hb_status = 0;

#ifdef MS_TDECK_UI
static const int HB_STACK = 8192;
#else
static const int HB_STACK = 7168;
#endif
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
  hb_cur = 0; hb_region[0] = 0; hb_ndone = 0;
  hb_state = 1; hb_n = 0; hb_len = 0; hb_end = false;
}

// one POST carries one region ("iata"): the first waiting record picks it, records of other regions wait for a later
// pass of the same batch (up to HB_REGIONS regions per batch)
static bool hb_region_done(const char* c) { for (int i = 0; i < hb_ndone; i++) if (strcmp(hb_done[i], c) == 0) return true; return false; }
static bool want_hb(const Rec& r, void*) {
  if (!uploadable(r) || drain_now - r.ts > backlog_max_s) return false;
  return hb_region[0] ? strcmp(r.region, hb_region) == 0 : !hb_region_done(r.region);
}

static int hb_loop() {
  if (hb_state == 0) return 0;
  if (hb_state == 3) return 2;
  if (hb_state == 2) {
    if (!hb_done) return 1;
    hb_done = false;
    int st = hb_status;
    Serial.printf("UPLINK batch POST %s %d records -> %d\n", hb_region, hb_n, st);
    if (st >= 200 && st < 300) {
      for (int i = 0; i < hb_n; i++) MSJournal::mark(hb_seqs[i], hb_seqs[i]);
      sent_total += hb_n; backlog_sent += hb_n;
      hb_n = 0; hb_len = 0;
      if (hb_end) {   // this region is done: the next pass takes the next region
        if (hb_ndone < HB_REGIONS) strcpy(hb_done[hb_ndone++], hb_region);
        hb_region[0] = 0; hb_cur = 0; hb_end = false;
        if (hb_ndone >= HB_REGIONS) { hb_state = 3; return 2; }
      }
      hb_state = 1; return 1;
    }
    if (st == 429 || st == 503) { hb_state = 3; return 2; }   // kept; next batch
    hb_fallback = true; hb_state = 0;                          // not deployed / refused / unreachable: MQTT burst
    Serial.println("UPLINK batch endpoint unavailable: MQTT burst this boot");
    return 0;
  }
  // collecting
  static Rec r;
  char ts[40], name[70];
  MSPayload::jsonName(the_mesh.getNodePrefs()->node_name, name, sizeof(name));
  drain_now = rtc_clock.getCurrentTime();
  int budget = 1;   // records a pass (see bk_step)
  while (hb_n < HB_MAX && budget-- > 0) {
    uint32_t res;
    int k = MSJournal::next(hb_cur, true, want_hb, nullptr, r, 2, &res);
    if (k == 0) { hb_cur = res; return 1; }
    if (k < 0) { hb_end = true; break; }
    hb_cur = r.seq + 1;
    if (!hb_region[0]) memcpy(hb_region, r.region, 4);
    if (hb_len == 0) hb_len = snprintf(hb_body, HB_BODY, "{\"iata\":\"%s\",\"messages\":[", hb_region);
    MSPayload::isoTime(r.ts, r.ms, ts, sizeof(ts));
    if (HB_BODY - hb_len < 1300) { hb_cur = r.seq; break; }   // full: this record goes in the next POST
    if (hb_n) hb_body[hb_len++] = ',';
    int o = MSPayload::packetBody(hb_body + hb_len, HB_BODY - hb_len - 4, name, key_hex, ts, r.snr4, r.rssi, r.raw, r.len, true);
    if (o < 0) { if (hb_n) hb_len--; continue; }
    hb_len += o; hb_seqs[hb_n++] = r.seq;
  }
  if (!hb_end && hb_n < HB_MAX && HB_BODY - hb_len >= 1300) return 1;   // keep collecting next loop
  if (hb_n == 0) { hb_state = 3; return 2; }   // a pass with nothing left in any region
  hb_body[hb_len++] = ']'; hb_body[hb_len++] = '}'; hb_body[hb_len] = 0;
  make_token();
  snprintf(hb_auth, MSToken::TOKEN_MAX + 8, "Bearer %s", token);
  if (!makeRoom(HB_STACK + 1536)) return 1;   // try again next loop
  jobStart(); hb_running = true; hb_done = false;
  if (xTaskCreatePinnedToCore(hb_task, "msbatch", HB_STACK, nullptr, 0, nullptr, 0) != pdPASS) { jobEnd(); hb_running = false; return 1; }
  hb_state = 2;
  return 1;
}
#else
static void hb_start() {}
static int hb_loop() { return 0; }
#endif

uint32_t handoffAck(uint32_t a, uint32_t b) {
  if (b < a) return 0;
  app_ack_ms = millis() | 1;
  MSJournal::mark(a, b);   // the delivered bytes are written by the journal task; readers skip these at once
  uint32_t n = b - a + 1;
  sent_total += n; backlog_sent += n;
  return n;
}

}  // namespace MSUplink

namespace MSUplink { void setTapDebug(bool on) { tap_debug = on; } }


