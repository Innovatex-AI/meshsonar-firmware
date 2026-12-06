#include "MSWifi.h"
#include <WiFi.h>
#include <esp_log.h>
#include <Preferences.h>
#include <time.h>
#include <target.h>

namespace MSUI { void apply_time_zone(); }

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
static int join_idx = 0;
static uint8_t auth_fails = 0;
static uint8_t silent_fails = 0;   // tries that ended with no answer from the driver at all   // auth failures in a row (reset on connect)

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
  // joining straight after an async scan leaves this driver idle (no events), so clear the scan and reset STA first
  WiFi.scanDelete();
  WiFi.disconnect(false, false);
  delay(50);
  // still idle on Andy's V4 (5 Dec: "begin -> 6", then no event for 20 s, every try): restart the station itself
  // after a failed try, which the driver answers again
  if (silent_fails) { WiFi.mode(WIFI_OFF); delay(100); WiFi.mode(WIFI_STA); delay(100); }
  wl_status_t r = WiFi.begin(s, pw && *pw ? pw : nullptr);
  Serial.printf("WIFI begin '%s' -> %d (pass %d chars)\n", s, (int)r, pw ? (int)strlen(pw) : 0);
  connecting = true; connect_started = millis(); last_reason = 0;
  snprintf(state, sizeof(state), "Connecting to %s", s);
}

static int log_to_serial(const char* fmt, va_list ap) {
  char b[200]; int n = vsnprintf(b, sizeof(b), fmt, ap); Serial.print(b); return n;
}

void begin() {
  load();
  esp_log_set_vprintf(log_to_serial);
  esp_log_level_set("wifi", ESP_LOG_INFO);
  esp_log_level_set("*", ESP_LOG_WARN);
  WiFi.onEvent([](arduino_event_id_t ev, arduino_event_info_t info) { (void)info; Serial.printf("WIFI event %d\n", (int)ev); });
  WiFi.onEvent([](arduino_event_id_t ev, arduino_event_info_t info) {
    last_reason = info.wifi_sta_disconnected.reason;
    Serial.printf("WIFI disconnected reason=%d\n", last_reason);
  }, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
  WiFi.persistent(false);       // our own list in NVS, not the SDK's
  WiFi.setAutoReconnect(false); // reconnects are driven from loop()
  if (en) { WiFi.mode(WIFI_STA); next_try = millis() + 2000; strcpy(state, "Searching"); }
}

bool enabled() { return en; }

void setEnabled(bool on) {
  en = on; store();
  if (on) { WiFi.mode(WIFI_STA); next_try = 0; strcpy(state, "Searching"); }
  else { WiFi.disconnect(true, false); WiFi.mode(WIFI_OFF); connecting = false; strcpy(state, "Off"); cur_ssid[0] = 0; }
}

bool connected() { return en && WiFi.status() == WL_CONNECTED; }
const char* ssid() { return cur_ssid; }
String ip() { return connected() ? WiFi.localIP().toString() : String(""); }
int rssi() { return connected() ? WiFi.RSSI() : 0; }
const char* stateText() { return state; }
bool passwordRefused(const char* ssid) { return auth_fails >= 3 && ssid && strcmp(ssid, cur_ssid) == 0; }
bool timeSynced() { return synced; }

void startScan() {
  if (!en || scan_running) return;
  WiFi.scanDelete();
  WiFi.scanNetworks(true, false);
  scan_running = true;
}

bool scanning() { return scan_running; }

// The last finished scan, kept here: joining a network deletes the driver's scan list (start_connect), and the screen
// should still show what was found.
static Net s_cache[20];
static int s_ncache = 0;
static int read_driver_results(Net* out, int max);
int scanResults(Net* out, int max) {
  int k = s_ncache < max ? s_ncache : max;
  for (int i = 0; i < k; i++) { out[i] = s_cache[i]; out[i].saved = find(out[i].ssid) >= 0; }
  return k;
}

static int read_driver_results(Net* out, int max) {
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
  if (strcmp(cur_ssid, s) == 0) { WiFi.disconnect(false, false); cur_ssid[0] = 0; connecting = false; }
  if (nsaved == 0) strcpy(state, "No saved networks: tap Scan to join one");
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
    MSUI::apply_time_zone();   // configTime resets TZ; keep the zone chosen in Settings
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
  if (scan_running && WiFi.scanComplete() != WIFI_SCAN_RUNNING) {
    scan_running = false;
    int found = WiFi.scanComplete();
    s_ncache = found >= 0 ? read_driver_results(s_cache, 20) : 0;
    Serial.printf("WIFI scan done: %d networks (%d after merge)\n", found, s_ncache);
    if (want_scan_join && !connected() && !connecting) {
      want_scan_join = false;
      if (!join_best_from_scan()) { strcpy(state, nsaved ? "No saved network in range" : "Not connected"); next_try = now + 60000; }
    }
  }
  // a join started just above (after the scan) set connect_started after "now" was read: "now - connect_started"
  // then wrapped to ~4 billion, so the try was ended as "no answer" in the same pass and every join that followed a
  // scan failed (Andy's V4, 5 Dec: Wi-Fi never came back). Read the time again.
  now = millis();
  if (connecting) {
    wl_status_t st = WiFi.status();
    static uint32_t last_dbg = 0;
    if (now - last_dbg > 3000) { last_dbg = now; Serial.printf("WIFI status %d after %lus\n", (int)st, (unsigned long)((millis() - connect_started) / 1000)); }
    if (st == WL_CONNECTED) {
      connecting = false;
      snprintf(state, sizeof(state), "Connected to %s", cur_ssid);
      auth_fails = 0;
      // the web server (maps, updates, the app's Wi-Fi API, mDNS) no longer starts here: it opens on demand (MSWeb::open)
    } else if ((st == WL_CONNECT_FAILED && (last_reason != 0 || now - connect_started > 8000)) || now - connect_started > 20000 ||
               last_reason == 15 || last_reason == 202 || last_reason == 204 || last_reason == 201) {
      // WL_CONNECT_FAILED is left over from the previous attempt until the driver reports again: taken at face value,
      // every retry after one real failure ended at 0 s and Wi-Fi never came back (Andy's V4, 2026-11-29). Only a
      // disconnect reason reported since this attempt began (last_reason), or 8 s of it, counts.
      connecting = false;
      int r = last_reason;
      silent_fails = r == 0 ? silent_fails + 1 : 0;
      bool auth = r == 15 || r == 202 || r == 204 || r == 2 || (st == WL_CONNECT_FAILED && r != 0);
      // The first try after a boot often fails with an auth reason (202) on some routers and the second works
      // (Greg's R8, 2026-11-29). A saved network: retry in 5 s, and only call it a wrong password after 3 in a row.
      if (auth) auth_fails++; else auth_fails = 0;
      if (auth && auth_fails < 3) snprintf(state, sizeof(state), "Connecting to %s (try %u)", cur_ssid, (unsigned)auth_fails + 1);
      else if (auth) snprintf(state, sizeof(state), "%s refused the password: retrying (check it if this stays)", cur_ssid);
      else if (r == 201) snprintf(state, sizeof(state), "%s not found", cur_ssid);
      else snprintf(state, sizeof(state), "No answer from %s (reason %d)", cur_ssid, r);
      WiFi.disconnect(false, false);
      // a refused password is not tried every 30 s for ever (it locked some routers out): every 5 min, and the Wi-Fi page asks for it again
      next_try = now + (auth && auth_fails < 3 ? 5000 : (auth ? 300000 : 30000));
      if (auth && auth_fails < 3) join_idx = join_idx > 0 ? join_idx - 1 : 0;   // same network again
    }
  } else if (WiFi.status() != WL_CONNECTED) {
    if (strncmp(state, "Connected", 9) == 0) { strcpy(state, nsaved ? "Connection lost" : "No saved networks: tap Scan to join one"); next_try = now + 5000; }
    if (now > next_try && !scan_running && nsaved > 0) {
      // scan, then join the strongest saved network in range (was: try each saved network blind, every 30 s, which
      // also wiped the scan list the Wi-Fi page shows). Nothing saved in range: look again in 60 s.
      want_scan_join = true;
      startScan();
      next_try = now + 60000;
    }
  }
  ntp_check();
}

}  // namespace MSWifi
