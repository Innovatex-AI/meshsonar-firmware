#include "MSWifi.h"
#include <WiFi.h>
#include <Preferences.h>
#include <time.h>
#include <target.h>

namespace MSWifi {

static const int MAX_SAVED = 5;
struct Saved { char ssid[33]; char pass[65]; };
static Saved saved[MAX_SAVED];
static int nsaved = 0;
static bool en = false;
static char cur_ssid[33] = "";
static char state[64] = "Off";
static uint32_t next_try = 0, connect_started = 0, last_ntp = 0;
static bool connecting = false, synced = false, scan_running = false, want_scan_join = false;
static volatile int last_reason = 0;

static void load() {
  Preferences p;
  if (!p.begin("mswifi", true)) return;
  en = p.getBool("en", false);
  nsaved = p.getBytesLength("nets") / sizeof(Saved);
  if (nsaved > MAX_SAVED) nsaved = MAX_SAVED;
  if (nsaved) p.getBytes("nets", saved, nsaved * sizeof(Saved));
  p.end();
}

static void store() {
  Preferences p;
  if (!p.begin("mswifi", false)) return;
  p.putBool("en", en);
  p.putBytes("nets", saved, nsaved * sizeof(Saved));
  p.end();
}

static int find(const char* s) { for (int i = 0; i < nsaved; i++) if (strcmp(saved[i].ssid, s) == 0) return i; return -1; }

static void start_connect(const char* s, const char* pw) {
  strncpy(cur_ssid, s, 32); cur_ssid[32] = 0;
  WiFi.disconnect(false, false);
  WiFi.begin(s, pw && *pw ? pw : nullptr);
  connecting = true; connect_started = millis(); last_reason = 0;
  snprintf(state, sizeof(state), "Connecting to %s", s);
}

void begin() {
  load();
  WiFi.onEvent([](arduino_event_id_t ev, arduino_event_info_t info) {
    last_reason = info.wifi_sta_disconnected.reason;
    Serial.printf("WIFI disconnected reason=%d\n", last_reason);
  }, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
  WiFi.persistent(false);       // our own list in NVS, not the SDK's
  WiFi.setAutoReconnect(false); // reconnects are driven from loop()
  if (en) { WiFi.mode(WIFI_STA); want_scan_join = true; next_try = millis() + 3000; strcpy(state, "Searching"); }
}

bool enabled() { return en; }

void setEnabled(bool on) {
  en = on; store();
  if (on) { WiFi.mode(WIFI_STA); want_scan_join = true; next_try = 0; strcpy(state, "Searching"); }
  else { WiFi.disconnect(true, false); WiFi.mode(WIFI_OFF); connecting = false; strcpy(state, "Off"); cur_ssid[0] = 0; }
}

bool connected() { return en && WiFi.status() == WL_CONNECTED; }
const char* ssid() { return cur_ssid; }
String ip() { return connected() ? WiFi.localIP().toString() : String(""); }
int rssi() { return connected() ? WiFi.RSSI() : 0; }
const char* stateText() { return state; }
bool timeSynced() { return synced; }

void startScan() {
  if (!en || scan_running) return;
  WiFi.scanDelete();
  WiFi.scanNetworks(true, false);
  scan_running = true;
}

bool scanning() { return scan_running; }

int scanResults(Net* out, int max) {
  int n = WiFi.scanComplete();
  if (n < 0) return 0;
  int k = 0;
  for (int i = 0; i < n && k < max; i++) {
    String s = WiFi.SSID(i);
    if (s.length() == 0) continue;
    bool dup = false;
    for (int j = 0; j < k; j++) if (strcmp(out[j].ssid, s.c_str()) == 0) { dup = true; if (WiFi.RSSI(i) > out[j].rssi) out[j].rssi = WiFi.RSSI(i); }
    if (dup) continue;
    strncpy(out[k].ssid, s.c_str(), 32); out[k].ssid[32] = 0;
    out[k].rssi = WiFi.RSSI(i);
    out[k].secure = WiFi.encryptionType(i) != WIFI_AUTH_OPEN;
    out[k].saved = find(out[k].ssid) >= 0;
    k++;
  }
  for (int i = 1; i < k; i++) for (int j = i; j > 0 && out[j].rssi > out[j - 1].rssi; j--) { Net t = out[j]; out[j] = out[j - 1]; out[j - 1] = t; }
  return k;
}

bool isSaved(const char* s) { return find(s) >= 0; }
int savedCount() { return nsaved; }
const char* savedSsid(int i) { return (i >= 0 && i < nsaved) ? saved[i].ssid : ""; }

void connectTo(const char* s, const char* pw) {
  int i = find(s);
  if (i < 0) {
    if (nsaved == MAX_SAVED) { memmove(&saved[0], &saved[1], sizeof(Saved) * (MAX_SAVED - 1)); nsaved--; }   // drop the oldest
    i = nsaved++;
  }
  strncpy(saved[i].ssid, s, 32); saved[i].ssid[32] = 0;
  strncpy(saved[i].pass, pw ? pw : "", 64); saved[i].pass[64] = 0;
  if (!en) { en = true; WiFi.mode(WIFI_STA); }
  store();
  start_connect(saved[i].ssid, saved[i].pass);
}

void connectSaved(const char* s) {
  int i = find(s);
  if (i < 0) return;
  start_connect(saved[i].ssid, saved[i].pass);
}

void forget(const char* s) {
  int i = find(s);
  if (i < 0) return;
  memmove(&saved[i], &saved[i + 1], sizeof(Saved) * (nsaved - i - 1));
  nsaved--;
  store();
  if (strcmp(cur_ssid, s) == 0) { WiFi.disconnect(false, false); cur_ssid[0] = 0; }
}

// pick the strongest saved network from the last scan
static bool join_best_from_scan() {
  Net nets[20];
  int n = scanResults(nets, 20);
  for (int i = 0; i < n; i++) {
    int s = find(nets[i].ssid);
    if (s >= 0) { start_connect(saved[s].ssid, saved[s].pass); return true; }
  }
  return false;
}

static void ntp_check() {
  if (!connected()) return;
  uint32_t now = millis();
  if (last_ntp == 0 || now - last_ntp > 6UL * 3600 * 1000) {
    configTime(0, 0, "pool.ntp.org", "time.google.com");
    setenv("TZ", "EST5EDT,M3.2.0,M11.1.0", 1);   // configTime resets TZ; keep the display zone
    tzset();
    last_ntp = now ? now : 1;
    synced = false;
  }
  if (!synced) {
    time_t t = time(nullptr);
    if (t > 1700000000) {
      rtc_clock.setCurrentTime((uint32_t)t);
      synced = true;
      Serial.printf("WIFI time set %lu\n", (unsigned long)t);
    }
  }
}

void loop() {
  if (!en) return;
  uint32_t now = millis();
  if (scan_running && WiFi.scanComplete() >= 0) {
    scan_running = false;
    if (want_scan_join && !connected() && !connecting) {
      want_scan_join = false;
      if (!join_best_from_scan()) { strcpy(state, nsaved ? "No saved network in range" : "Not connected"); next_try = now + 60000; }
    }
  }
  if (connecting) {
    wl_status_t st = WiFi.status();
    if (st == WL_CONNECTED) {
      connecting = false;
      snprintf(state, sizeof(state), "Connected to %s", cur_ssid);
      MSWeb::begin();
    } else if (st == WL_CONNECT_FAILED || now - connect_started > 20000 ||
               last_reason == 15 || last_reason == 202 || last_reason == 204 || last_reason == 201) {
      connecting = false;
      int r = last_reason;
      if (r == 15 || r == 202 || r == 204 || r == 2 || st == WL_CONNECT_FAILED) snprintf(state, sizeof(state), "Wrong password for %s", cur_ssid);
      else if (r == 201) snprintf(state, sizeof(state), "%s not found", cur_ssid);
      else snprintf(state, sizeof(state), "No answer from %s (reason %d)", cur_ssid, r);
      WiFi.disconnect(false, false);
      next_try = now + 30000;
    }
  } else if (WiFi.status() != WL_CONNECTED) {
    if (strncmp(state, "Connected", 9) == 0) { strcpy(state, "Connection lost"); next_try = now + 5000; }
    if (now > next_try && !scan_running && nsaved > 0) {
      want_scan_join = true;
      startScan();
      next_try = now + 60000;
    }
  }
  ntp_check();
}

}  // namespace MSWifi
