#include "MSUplink.h"
#include "MSWifi.h"
#include <helpers/MultiSerialInterface.h>
#include <helpers/BaseSerialInterface.h>
#include <target.h>
#include "MyMesh.h"
#include <SPIFFS.h>
#include <Preferences.h>
#include <esp_heap_caps.h>
#include <mqtt_client.h>
extern "C" esp_err_t esp_crt_bundle_attach(void* conf);   // ESP-IDF bundle (Arduino's WiFiClientSecure shadows the header)
#include <mbedtls/platform.h>
#include <time.h>

extern MyMesh the_mesh;

namespace MSUplink {

// ------------------------------------------------------------------ settings
static bool cap_on = true, share_on = false, wd_on = false;
static char iata_code[8] = "CMH";
static char state[80] = "Off";

static void load_prefs() {
  Preferences p;
  if (!p.begin("msup", true)) return;
  cap_on = p.getBool("cap", true);
  share_on = p.getBool("share", false);
  wd_on = p.getBool("wd", false);
  String s = p.getString("iata", "CMH");
  strncpy(iata_code, s.c_str(), sizeof(iata_code) - 1);
  p.end();
}

static void save_prefs() {
  Preferences p;
  if (!p.begin("msup", false)) return;
  p.putBool("cap", cap_on); p.putBool("share", share_on); p.putBool("wd", wd_on); p.putString("iata", iata_code);
  p.end();
}

// ------------------------------------------------------------------ records
struct Rec {
  uint32_t seq, ts;      // ts: RTC (UTC) seconds
  uint16_t ms;
  int32_t lat, lon;      // 1e-6 degrees, 0 = no fix
  int8_t snr4, rssi;
  uint8_t kind;          // 0 = packet, 1 = GPS point
  uint8_t len;
  uint8_t raw[184];
};
static const int QMAX = 600;             // live queue, in PSRAM
static Rec* queue = nullptr;
static volatile int q_head = 0, q_count = 0;
static portMUX_TYPE q_mux = portMUX_INITIALIZER_UNLOCKED;
static uint32_t next_seq = 1;

// counters
static uint32_t heard_total = 0, sent_total = 0, dropped = 0, logged = 0, gps_points = 0, pending_old = 0;
static int8_t best_snr4 = -128;
static uint16_t hour_bins[24]; static uint32_t hour_base = 0;   // hour_base = epoch hour of bin 23
static uint32_t sent_times[64]; static int sent_idx = 0;        // for "sent in the last hour" (coarse)
static uint32_t sent_hour_count = 0, sent_hour_start = 0;
static uint32_t heard_hour_count = 0, heard_hour_start = 0;
struct HopSeen { uint32_t ts; uint8_t hop; };
static HopSeen hops_seen[256]; static int hops_idx = 0;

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

// called from MeshCore's loop through the tap interface
static void on_rx_frame(const uint8_t* f, size_t len) {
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
  r.len = rawlen;
  memcpy(r.raw, f + 3, rawlen);
  heard_total++;
  if (r.snr4 > best_snr4) best_snr4 = r.snr4;
  bump_hour(r.ts);
  note_last_hop(r.raw, r.len, r.ts);
  if (millis() - heard_hour_start > 3600000UL) { heard_hour_start = millis(); heard_hour_count = 0; }
  heard_hour_count++;

  portENTER_CRITICAL(&q_mux);
  if (pend_n < PEND_MAX) pend[pend_n++] = r;
  if (share_on) {
    if (q_count == QMAX) { q_count--; pending_old++; dropped++; }   // oldest falls to the backlog
    int slot = (q_head + q_count) % QMAX;
    queue[slot] = r;
    q_count++;
  }
  portEXIT_CRITICAL(&q_mux);
}

class MSTap : public BaseSerialInterface {
public:
  void enable() override { }
  void disable() override { }
  bool isEnabled() const override { return cap_on; }
  bool isConnected() const override { return cap_on; }
  bool isWriteBusy() const override { return false; }
  size_t writeFrame(const uint8_t src[], size_t len) override {
    if (len > 3 && src[0] == 0x88) on_rx_frame(src, len);   // PUSH_CODE_LOG_RX_DATA: snr*4, rssi, raw packet
    return len;
  }
  size_t checkRecvFrame(uint8_t dest[]) override { (void)dest; return 0; }
};
static MSTap tap;

// ------------------------------------------------------------------ log file
static Rec* flushbuf = nullptr;
static void flush_log() {
  Rec* local = flushbuf; int n;
  if (!local) return;
  portENTER_CRITICAL(&q_mux);
  n = pend_n; memcpy(local, pend, n * sizeof(Rec)); pend_n = 0;
  portEXIT_CRITICAL(&q_mux);
  if (n == 0) return;
  File f = SPIFFS.open(LOG_PATH, FILE_APPEND);
  if (!f) return;
  if (f.size() > LOG_MAX) {
    f.close();
    SPIFFS.remove(LOG_OLD);
    SPIFFS.rename(LOG_PATH, LOG_OLD);
    f = SPIFFS.open(LOG_PATH, FILE_APPEND);
    if (!f) return;
  }
  for (int i = 0; i < n; i++) {
    const Rec& r = local[i];
    uint8_t hdr[24];
    hdr[0] = 0xA5; hdr[1] = r.kind; hdr[2] = r.len; hdr[3] = (uint8_t)r.snr4;
    memcpy(hdr + 4, &r.seq, 4); memcpy(hdr + 8, &r.ts, 4); memcpy(hdr + 12, &r.ms, 2);
    hdr[14] = (uint8_t)r.rssi; hdr[15] = 0;
    memcpy(hdr + 16, &r.lat, 4); memcpy(hdr + 20, &r.lon, 4);
    f.write(hdr, sizeof(hdr));
    if (r.len) f.write(r.raw, r.len);
    logged++;
  }
  f.close();
  Preferences p;
  if (p.begin("msup", false)) { p.putUInt("seq", next_seq); p.putUInt("pold", pending_old); p.end(); }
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
static char key_hex[65], username[72], client_id[24], token[400];
static uint32_t token_exp = 0, last_status = 0, bucket_ms = 0;
static float bucket = 40;   // messages; refills 50 per minute

static void hex_upper(const uint8_t* b, int n, char* out) {
  static const char* H = "0123456789ABCDEF";
  for (int i = 0; i < n; i++) { out[2 * i] = H[b[i] >> 4]; out[2 * i + 1] = H[b[i] & 15]; }
  out[2 * n] = 0;
}

static int b64url(const uint8_t* in, int n, char* out) {
  static const char* T = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
  int o = 0;
  for (int i = 0; i < n; i += 3) {
    uint32_t v = in[i] << 16 | (i + 1 < n ? in[i + 1] << 8 : 0) | (i + 2 < n ? in[i + 2] : 0);
    out[o++] = T[(v >> 18) & 63]; out[o++] = T[(v >> 12) & 63];
    if (i + 1 < n) out[o++] = T[(v >> 6) & 63];
    if (i + 2 < n) out[o++] = T[v & 63];
  }
  out[o] = 0;
  return o;
}

static void make_token() {
  uint32_t now = rtc_clock.getCurrentTime();
  char payload[220];
  int pl = snprintf(payload, sizeof(payload), "{\"publicKey\":\"%s\",\"aud\":\"mqtt.meshsonar.com\",\"iat\":%lu,\"exp\":%lu,\"client\":\"meshsonar-fw/%s\"}",
                    key_hex, (unsigned long)now, (unsigned long)(now + 85800), MS_FW_VERSION);
  char p64[300];
  b64url((const uint8_t*)payload, pl, p64);
  int n = snprintf(token, sizeof(token), "eyJhbGciOiJFZDI1NTE5IiwidHlwIjoiSldUIn0.%s", p64);   // {"alg":"Ed25519","typ":"JWT"}
  uint8_t sig[64];
  the_mesh.self_id.sign(sig, (const uint8_t*)token, n);
  token[n] = '.';
  hex_upper(sig, 64, token + n + 1);
  token_exp = now + 85800;
}

static void mqtt_event(void* arg, esp_event_base_t base, int32_t id, void* data) {
  (void)arg; (void)base; (void)data;
  if (id == MQTT_EVENT_CONNECTED) { mq_up = true; snprintf(state, sizeof(state), "Connected to MeshSonar (%s)", iata_code); last_status = 0; Serial.println("UPLINK connected"); }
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
  cfg.buffer_size = 1024;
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

static void iso_time(uint32_t ts, uint16_t ms, char* out, size_t n) {
  time_t t = ts; struct tm g; gmtime_r(&t, &g);
  snprintf(out, n, "%04d-%02d-%02dT%02d:%02d:%02d.%03u000+00:00", g.tm_year + 1900, g.tm_mon + 1, g.tm_mday, g.tm_hour, g.tm_min, g.tm_sec, ms);
}

static void json_name(char* out, size_t n) {
  const char* s = the_mesh.getNodePrefs()->node_name;
  size_t o = 0;
  for (; *s && o + 2 < n; s++) { if (*s == '"' || *s == '\\') out[o++] = '\\'; if ((uint8_t)*s >= 0x20) out[o++] = *s; }
  out[o] = 0;
}

static bool publish_packet(const Rec& r) {
  char topic[96], ts[40], name[70];
  snprintf(topic, sizeof(topic), "meshcore/%s/%s/packets", iata_code, key_hex);
  iso_time(r.ts, r.ms, ts, sizeof(ts));
  json_name(name, sizeof(name));
  static char body[700];
  int o = snprintf(body, sizeof(body), "{\"origin\":\"%s\",\"origin_id\":\"%s\",\"timestamp\":\"%s\",\"type\":\"PACKET\",\"direction\":\"rx\",\"SNR\":%.2f,\"RSSI\":%d,\"raw\":\"",
                   name, key_hex, ts, r.snr4 / 4.0f, r.rssi);
  hex_upper(r.raw, r.len, body + o); o += 2 * r.len;
  o += snprintf(body + o, sizeof(body) - o, "\"}");
  return esp_mqtt_client_publish(client, topic, body, o, 0, 0) >= 0;
}

static void publish_status() {
  char topic[96], ts[40], name[70];
  snprintf(topic, sizeof(topic), "meshcore/%s/%s/status", iata_code, key_hex);
  iso_time(rtc_clock.getCurrentTime(), 0, ts, sizeof(ts));
  json_name(name, sizeof(name));
  NodePrefs* p = the_mesh.getNodePrefs();
  char body[600];
  int o = snprintf(body, sizeof(body),
    "{\"status\":\"online\",\"origin\":\"%s\",\"origin_id\":\"%s\",\"timestamp\":\"%s\",\"model\":\"Heltec V4 + Expansion Kit (MeshSonar)\","
    "\"firmware_version\":\"meshsonar-fw %s (MeshCore companion-v1.18.0)\",\"radio\":\"%.3f,%g,%d,%d\","
    "\"stats\":{\"uptime_secs\":%lu,\"battery_mv\":%u,\"packets_received\":%lu}}",
    name, key_hex, ts, MS_FW_VERSION, p->freq, p->bw, p->sf, p->cr, (unsigned long)(millis() / 1000),
    (unsigned)board.getBattMilliVolts(), (unsigned long)heard_total);
  esp_mqtt_client_publish(client, topic, body, o, 0, 0);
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
    if (now - r.ts > 3300) { pending_old++; continue; }   // older than 55 min: the live path would reject it
    if (!publish_packet(r)) { pending_old++; continue; }
    bucket -= 1;
    sent_total++;
    if (millis() - sent_hour_start > 3600000UL) { sent_hour_start = millis(); sent_hour_count = 0; }
    sent_hour_count++;
  }
}

// ------------------------------------------------------------------ public
void begin(MultiSerialInterface* mux) {
  load_prefs();
  queue = (Rec*) heap_caps_calloc(QMAX, sizeof(Rec), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  pend = (Rec*) heap_caps_calloc(PEND_MAX, sizeof(Rec), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  flushbuf = (Rec*) heap_caps_calloc(PEND_MAX, sizeof(Rec), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  Preferences p;
  if (p.begin("msup", true)) { next_seq = p.getUInt("seq", 1) + 100; pending_old = p.getUInt("pold", 0); p.end(); }   // +100: skip any unsaved tail
  hex_upper(the_mesh.self_id.pub_key, 32, key_hex);
  snprintf(username, sizeof(username), "v1_%s", key_hex);
  snprintf(client_id, sizeof(client_id), "meshsonar_%.13s", key_hex);
  mbedtls_platform_set_calloc_free(tls_calloc, free);
  if (mux) mux->addInterface(InterfaceType::NONE, &tap);
  strcpy(state, share_on ? "Waiting for Wi-Fi" : "Sharing off");
}

void loop() {
  uint32_t now = millis();
  if (now - last_flush > 30000 || pend_n > PEND_MAX / 2) { last_flush = now; flush_log(); }

  // wardrive: a GPS point every 15 s while the fix is valid
  static uint32_t last_pt = 0;
  if (cap_on && wd_on && now - last_pt > 15000) {
    last_pt = now;
    Rec r = {};
    fill_position(r);
    if (r.lat || r.lon) {
      r.seq = next_seq++; r.ts = rtc_clock.getCurrentTime(); r.kind = 1; r.len = 0;
      portENTER_CRITICAL(&q_mux);
      if (pend_n < PEND_MAX) pend[pend_n++] = r;
      portEXIT_CRITICAL(&q_mux);
      gps_points++;
    }
  }

  bool want = share_on && MSWifi::connected() && MSWifi::timeSynced();
  if (want && !client) mqtt_start();
  if (!want && client) { mqtt_stop(); strcpy(state, share_on ? "Waiting for Wi-Fi" : "Sharing off"); }
  if (client && rtc_clock.getCurrentTime() + 600 > token_exp) { mqtt_stop(); }   // new token before the old one expires
  if (client && mq_up) {
    drain_queue();
    if (last_status == 0 || now - last_status > 300000) { last_status = now ? now : 1; publish_status(); }
  }
}

bool captureOn() { return cap_on; }
void setCapture(bool on) { cap_on = on; save_prefs(); }
bool shareOn() { return share_on; }
void setShare(bool on) { share_on = on; save_prefs(); if (!on) strcpy(state, "Sharing off"); }
bool wardriveOn() { return wd_on; }
void setWardrive(bool on) { wd_on = on; save_prefs(); }
const char* iata() { return iata_code; }
void setIata(const char* c) { strncpy(iata_code, c, sizeof(iata_code) - 1); save_prefs(); }
const char* stateText() { return state; }

void getStats(Stats& s) {
  s.heard_total = heard_total;
  s.heard_hour = (millis() - heard_hour_start > 3600000UL) ? 0 : heard_hour_count;
  s.sent_total = sent_total;
  s.sent_hour = (millis() - sent_hour_start > 3600000UL) ? 0 : sent_hour_count;
  s.dropped = dropped; s.logged = logged; s.pending_old = pending_old; s.gps_points = gps_points;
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

}  // namespace MSUplink
