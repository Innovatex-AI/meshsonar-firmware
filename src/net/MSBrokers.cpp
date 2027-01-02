// MeshSonar Firmware (GPL-3.0). See MSBrokers.h.
#include "MSBrokers.h"
#include <Arduino.h>
#include <Preferences.h>
#include <mqtt_client.h>
extern "C" esp_err_t esp_crt_bundle_attach(void* conf);   // ESP-IDF bundle (Arduino shadows the header)
#include <esp_heap_caps.h>
#include <target.h>
#include "MyMesh.h"
#include "MSUplink.h"
#include "MSMqttWorker.h"
#include "MSWifi.h"
#include "MSPayload.h"
#include "MSToken.h"
#include "MSNetGate.h"
#include "MSTlsWdt.h"

#ifndef MS_FW_VERSION
#define MS_FW_VERSION "?"
#endif
extern MyMesh the_mesh;

namespace MSBrokers {

// From agessaman/MeshCore observer-firmware src/helpers/MQTTPresets.h (MIT): JWT + TLS presets only. Labels are ours.
static const Preset PRESETS[] = {
  { "analyzer-us", "LetsMesh Analyzer (US)", "wss://mqtt-us-v1.letsmesh.net:443/mqtt", "mqtt-us-v1.letsmesh.net", 0 },
  { "analyzer-eu", "LetsMesh Analyzer (EU)", "wss://mqtt-eu-v1.letsmesh.net:443/mqtt", "mqtt-eu-v1.letsmesh.net", 0 },
  { "meshmapper", "MeshMapper", "wss://mqtt.meshmapper.net:443/mqtt", "mqtt.meshmapper.net", 0 },
  { "chimesh", "CHIMesh (Chicago)", "wss://mqtt.chimesh.org:443", "mqtt.chimesh.org", 0 },
  { "meshomatic", "Meshomatic (US East)", "wss://us-east.meshomatic.net:443/mqtt", "us-east.meshomatic.net", 0 },
  { "cascadiamesh", "Cascadia Mesh", "wss://mqtt-v1.cascadiamesh.org:443/mqtt", "mqtt-v1.cascadiamesh.org", 0 },
  { "coloradomesh", "Colorado Mesh", "wss://mqtt.meshcore.coloradomesh.org:443", "mqtt.meshcore.coloradomesh.org", 0 },
  { "okimesh-1", "OKI Mesh", "wss://mqtt1.okimesh.org:9002/mqtt", "mqtt1.okimesh.org", 0 },
  { "bostonmesh", "Boston Mesh", "wss://mqttmc01.bostonme.sh:443/mqtt", "mqttmc01.bostonme.sh", 0 },
  { "flmesh", "Florida Mesh", "wss://mcmqtt.jntconnections.com:443", "mcmqtt.jntconnections.com", 0 },
  { "meshtexas", "Mesh Texas", "wss://mqtt.meshtexas.org:443/mqtt", "mqtt.meshtexas.org", 0 },
  { "comchan", "Comchan (Central Texas)", "wss://obs.comchan.net:443/", "obs.comchan.net", 0 },
  { "idahomesh", "Idaho Mesh", "wss://mqtt.idahomesh.org:443/mqtt", "mqtt.idahomesh.org", 0 },
  { "sacmesh", "Sacramento Mesh", "wss://mqtt.sacmesh.org:443/", "mqtt.sacmesh.org", 0 },
  { "upstatemesh", "Upstate Mesh (NY)", "wss://mqtt.upst8me.sh:443/mqtt", "mqtt.upst8me.sh", 0 },
  { "westmichmesh", "West Michigan Mesh", "wss://mqtt.westmichmesh.org:443", "mqtt.westmichmesh.org", 0 },
  { "nodakmesh", "NoDak Mesh", "wss://mqtt.nodakmesh.org:443", "mqtt.nodakmesh.org", 0 },
  { "gomesh", "GoMesh", "wss://mqtt.gomesh.dev:443", "mqtt.gomesh.dev", 0 },
  { "wcmesh", "WC Mesh", "wss://mqtt.wcmesh.com:443", "mqtt.wcmesh.com", 0 },
  { "meshcore-ca-1", "MeshCore Canada", "wss://mqtt1.meshcore.ca:443/mqtt", "mqtt1.meshcore.ca", 0 },
  { "meshcore-analyzer-eu", "MeshCore Analyzer (EU)", "wss://mqtt.meshcore-analyzer.eu:443", "mqtt.meshcore-analyzer.eu", 0 },
  { "nz-analyzer", "NZ Analyzer", "wss://meshcore-mqtt-1.baird.io:443", "meshcore-mqtt-1.baird.io", 0 },
};
static const int NPRESETS = sizeof(PRESETS) / sizeof(PRESETS[0]);
int presetCount() { return NPRESETS; }
const Preset& preset(int i) { return PRESETS[i < 0 ? 0 : i >= NPRESETS ? NPRESETS - 1 : i]; }
int findPreset(const char* id) { for (int i = 0; i < NPRESETS; i++) if (id && strcmp(PRESETS[i].id, id) == 0) return i; return -1; }

static const int MAXSLOTS = 2;
static const uint32_t STATUS_EVERY_MS = 5UL * 60 * 1000;
static const uint32_t HANDSHAKE_MAX_MS = 40000;

struct Slot {
  int preset = -1;
  esp_mqtt_client_handle_t c = nullptr;
  volatile bool up = false, ended = false;   // ended: the client hit an error or disconnect (loop tears it down)
  bool gate = false;                         // holds MSNetGate + the TLS watchdog exemption during the handshake
  uint32_t started_ms = 0, next_try_ms = 0, last_status_ms = 0, token_exp = 0;
  uint8_t fails = 0;
  char state[64] = "Off";
  char* token = nullptr;
  // a client being stopped on the worker (MSMqttWorker): no new one until it is destroyed; it keeps the handshake gate
  // and the watchdog exemption it held until then
  volatile bool retiring = false; bool wdt_on_retire = false, give_on_retire = false;
};
static Slot S[MAXSLOTS];
static int nslots = 0;
static char key_hex[65], username[72];
static int (*status_builder)(char*, size_t) = nullptr;

// Worked out on first use: the Sharing page is built before begin() runs, and it makes one row per slot.
int slots() {
  if (!nslots) nslots = heap_caps_get_total_size(MALLOC_CAP_SPIRAM) > 4 * 1024 * 1024 ? 2 : 1;
  return nslots;
}
int slotPreset(int i) { return i >= 0 && i < nslots ? S[i].preset : -1; }
const char* slotState(int i) { return i >= 0 && i < nslots ? S[i].state : "Off"; }
bool slotConnected(int i) { return i >= 0 && i < nslots && S[i].up; }
void setStatusBuilder(int (*b)(char*, size_t)) { status_builder = b; }

static void save() {
  Preferences p;
  if (!p.begin("msbrk", false)) return;
  for (int i = 0; i < MAXSLOTS; i++) { char k[4] = { 's', (char)('0' + i), 0 }; p.putString(k, S[i].preset >= 0 ? PRESETS[S[i].preset].id : ""); }
  p.end();
}

static void release_gate(Slot& s) { if (s.gate) { s.gate = false; MSTlsWdt::end(); MSNetGate::give(); } }

static void slot_retired(void* arg) {   // on the worker, after the client is destroyed
  Slot* s = (Slot*)arg;
  if (s->wdt_on_retire) { s->wdt_on_retire = false; MSTlsWdt::end(); }
  s->retiring = false;
}
// never waits: esp_mqtt_client_stop blocks while the client connects, so the worker does it
static void stop(Slot& s, const char* why) {
  if (s.c) {
    s.wdt_on_retire = s.gate; s.give_on_retire = s.gate; s.gate = false;   // the gate is given back on the loop (mutex owner)
    s.retiring = true;
    MSMqttWorker::retire(s.c, slot_retired, &s);
    s.c = nullptr;
  }
  release_gate(s);
  s.up = false; s.ended = false;
  if (why) strncpy(s.state, why, sizeof(s.state) - 1);
}

void setSlotPreset(int i, int p) {
  if (i < 0 || i >= nslots) return;
  if (p < -1 || p >= NPRESETS) p = -1;
  if (S[i].preset == p) return;
  stop(S[i], p < 0 ? "Off" : "Starting");
  S[i].preset = p; S[i].fails = 0; S[i].next_try_ms = 0;
  save();
}

static void event(void* arg, esp_event_base_t base, int32_t id, void* data) {
  (void)base; (void)data;
  Slot& s = *(Slot*)arg;
  if (id == MQTT_EVENT_CONNECTED) { s.up = true; s.fails = 0; s.last_status_ms = 0; }
  else if (id == MQTT_EVENT_DISCONNECTED || id == MQTT_EVENT_ERROR) {
    s.up = false; s.ended = true;
    esp_mqtt_event_handle_t ev = (esp_mqtt_event_handle_t)data;
    if (ev && ev->error_handle && ev->error_handle->error_type == MQTT_ERROR_TYPE_CONNECTION_REFUSED)
      snprintf(s.state, sizeof(s.state), "Refused the login (%d)", ev->error_handle->connect_return_code);
  }
}

static bool start(Slot& s) {
  const Preset& p = PRESETS[s.preset];
  if (!s.token) s.token = (char*) heap_caps_malloc(MSToken::TOKEN_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!s.token) { strcpy(s.state, "Out of memory"); return false; }
  uint32_t now = rtc_clock.getCurrentTime(), life = p.lifetime_s ? p.lifetime_s : MSToken::LIFETIME_S;
  char payload[300];
  int pl = MSToken::payloadFor(payload, sizeof(payload), key_hex, now, MS_FW_VERSION, nullptr, p.aud, life);
  int n = pl < 0 ? -1 : MSToken::signingInput(s.token, MSToken::TOKEN_MAX, payload, pl);
  if (n < 0) { strcpy(s.state, "Token failed"); return false; }
  uint8_t sig[64];
  the_mesh.self_id.sign(sig, (const uint8_t*)s.token, n);
  MSToken::finish(s.token, MSToken::TOKEN_MAX, n, sig);
  s.token_exp = now + life;
  static char cid[2][24];
  int idx = (int)(&s - S);
  snprintf(cid[idx], sizeof(cid[idx]), "meshsonar%d_%.12s", idx + 1, key_hex);
  esp_mqtt_client_config_t cfg = {};
  cfg.uri = p.url;
  cfg.username = username;
  cfg.password = s.token;
  cfg.client_id = cid[idx];
  cfg.keepalive = 55;
  cfg.crt_bundle_attach = esp_crt_bundle_attach;
  cfg.buffer_size = 1536;
  cfg.task_stack = 6144;   // TLS handshake with the certificate bundle (ECDSA verify, software SHA when the DMA buffer cannot be had) overflowed 4608 on the V4 (2.3.1 test, 2026-12-13)
  cfg.network_timeout_ms = 15000;
  cfg.disable_auto_reconnect = true;   // reconnects go through loop(), one TLS handshake at a time
  s.c = esp_mqtt_client_init(&cfg);
  if (!s.c) { strcpy(s.state, "Could not start"); return false; }
  esp_mqtt_client_register_event(s.c, (esp_mqtt_event_id_t)ESP_EVENT_ANY_ID, event, &s);
  s.up = false; s.ended = false; s.started_ms = millis();
  esp_mqtt_client_start(s.c);
  snprintf(s.state, sizeof(s.state), "Connecting to %s", p.label);
  return true;
}

void begin(const char* kh) {
  strncpy(key_hex, kh, sizeof(key_hex) - 1);
  snprintf(username, sizeof(username), "v1_%s", key_hex);
  slots();
  Preferences p;
  if (p.begin("msbrk", true)) {
    for (int i = 0; i < nslots; i++) {
      char k[4] = { 's', (char)('0' + i), 0 };
      if (p.isKey(k)) { String v = p.getString(k, ""); S[i].preset = findPreset(v.c_str()); }
    }
    p.end();
  }
  for (int i = 0; i < nslots; i++) strcpy(S[i].state, S[i].preset < 0 ? "Off" : "Waiting for Wi-Fi");
}

void loop() {
  uint32_t now = millis();
  bool ok = MSUplink::shareOn() && MSWifi::connected() && MSWifi::timeSynced() && MSUplink::regionKnown();
  for (int i = 0; i < nslots; i++) {
    Slot& s = S[i];
    if (s.give_on_retire && !s.retiring) { s.give_on_retire = false; MSNetGate::give(); }
    if (s.preset < 0) { if (s.c) stop(s, "Off"); continue; }
    if (!ok) {
      if (s.c) stop(s, nullptr);
      strcpy(s.state, !MSUplink::shareOn() ? "Paused: MeshSonar sharing is off" : !MSWifi::connected() ? "Waiting for Wi-Fi"
                      : !MSUplink::regionKnown() ? "Waiting for a GPS fix" : "Waiting for the clock");
      continue;
    }
    if (s.c && s.gate && (s.up || s.ended || now - s.started_ms > HANDSHAKE_MAX_MS)) release_gate(s);
    if (s.c && s.up) {
      snprintf(s.state, sizeof(s.state), "Connected to %s", PRESETS[s.preset].label);
      if (rtc_clock.getCurrentTime() + 600 > s.token_exp) { stop(s, "Renewing the login"); s.next_try_ms = now; continue; }
      if (status_builder && (!s.last_status_ms || now - s.last_status_ms > STATUS_EVERY_MS)) {
        static char* sb = nullptr; if (!sb) sb = (char*) heap_caps_malloc(800, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        char topic[100];
        int n = sb ? status_builder(sb, 800) : -1;
        if (n > 0 && MSPayload::topic(topic, sizeof(topic), MSUplink::iata(), key_hex, "status") > 0) MSMqttWorker::publish(s.c, topic, sb, n, 0, 0, false);
        s.last_status_ms = now;
      }
      continue;
    }
    if (s.c && (s.ended || now - s.started_ms > HANDSHAKE_MAX_MS)) {
      bool refused = strncmp(s.state, "Refused", 7) == 0;
      stop(s, nullptr);
      s.fails++;
      // back off: 1, 2, 4 ... minutes, at most 30; a refused login waits 30 min at once
      uint32_t wait = refused ? 30 : (1u << (s.fails < 5 ? s.fails - 1 : 5));
      if (wait > 30) wait = 30;
      s.next_try_ms = now + wait * 60000UL;
      if (!refused) snprintf(s.state, sizeof(s.state), "Can't reach %s: retry in %lu min", PRESETS[s.preset].label, (unsigned long)wait);
      continue;
    }
    if (!s.c && !s.retiring && !s.give_on_retire && (int32_t)(now - s.next_try_ms) >= 0) {
      // one TLS handshake at a time: wait for the gate, and for MeshSonar's own uplink to be settled
      if (!MSNetGate::take(0)) continue;
      MSTlsWdt::begin(); s.gate = true;
      if (!start(s)) { release_gate(s); s.next_try_ms = now + 60000; }
    }
  }
}

void onPacket(uint32_t ts, uint16_t ms, int8_t snr4, int8_t rssi, const uint8_t* raw, int len) {
  bool any = false;
  for (int i = 0; i < nslots; i++) if (S[i].c && S[i].up) any = true;
  if (!any) return;
  char topic[100], t[40], name[70];
  if (MSPayload::topic(topic, sizeof(topic), MSUplink::iata(), key_hex, "packets") < 0) return;
  MSPayload::isoTime(ts, ms, t, sizeof(t));
  MSPayload::jsonName(the_mesh.getNodePrefs()->node_name, name, sizeof(name));
  static char* body = nullptr; if (!body) body = (char*) heap_caps_malloc(1280, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!body) return;
  int n = MSPayload::packetBody(body, 1280, name, key_hex, t, snr4, rssi, raw, len, false);
  if (n < 0) return;
  // enqueue, never publish inline: this runs in the mesh receive path and must not wait on a socket
  for (int i = 0; i < nslots; i++) if (S[i].c && S[i].up) MSMqttWorker::publish(S[i].c, topic, body, n, 0, 0, false);
}

}  // namespace MSBrokers
