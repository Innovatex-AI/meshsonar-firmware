#include "MSWifi.h"
#include <WiFi.h>
#include <esp_log.h>
#include <Preferences.h>
#include <time.h>
#include <target.h>

namespace MSUI { void apply_time_zone(); }

namespace MSWifi {

struct Saved { char ssid[33]; char pass[65]; };   // the NVS blob "nets" (layout kept: older firmware reads it)
static Saved saved[MAX_SAVED];
static uint8_t hid[MAX_SAVED];    // hidden network (NVS "hid", one byte each, same order as saved[])
static uint8_t errs[MAX_SAVED];   // why its last try failed (Err), RAM only
static int nsaved = 0;
// a join from the Wi-Fi screen: saved only once it connects (before, a mistyped password was saved, and a 6th network
// silently pushed out the oldest)
static struct { bool active; char ssid[33]; char pass[65]; char replace[33]; bool hidden; uint8_t tries; bool retry; } pend = {};
static int join_result = 0; static char join_result_ssid[33] = "";
static uint8_t pend_err = 0; static char pend_err_ssid[33] = "";   // the last failed unsaved network (lastError)
static bool user_off = false;   // Disconnect: no auto-join until a network is tapped or Wi-Fi is turned on again
static uint32_t scan_done_ms = 0;
static int hidden_rr = 0;       // which hidden saved network auto-join tries next
static bool en = false;
static char cur_ssid[33] = "";
static char state[64] = "Off";
static uint32_t next_try = 0, connect_started = 0, last_ntp = 0;
static bool s_connecting = false, synced = false, scan_running = false, want_scan_join = false;
static volatile int last_reason = 0;
static int join_idx = 0;
static uint8_t auth_fails = 0;     // auth failures in a row (reset on connect)
static uint8_t silent_fails = 0;   // tries that ended with no answer from the driver at all

static void load() {
  Preferences p;
  if (!p.begin("mswifi", true)) return;
  en = p.getBool("en", false);
  nsaved = p.getBytesLength("nets") / sizeof(Saved);
  if (nsaved > MAX_SAVED) nsaved = MAX_SAVED;
  if (nsaved) p.getBytes("nets", saved, nsaved * sizeof(Saved));
  memset(hid, 0, sizeof(hid));
  if (p.getBytesLength("hid") == sizeof(hid)) p.getBytes("hid", hid, sizeof(hid));
  p.end();
}

static void store() {
  Preferences p;
  if (!p.begin("mswifi", false)) return;
  p.putBool("en", en);
  p.putBytes("nets", saved, nsaved * sizeof(Saved));
  p.putBytes("hid", hid, sizeof(hid));
  p.end();
}

static int find(const char* s) { for (int i = 0; i < nsaved; i++) if (strcmp(saved[i].ssid, s) == 0) return i; return -1; }

static void remove_at(int i) {
  if (i < 0 || i >= nsaved) return;
  int n = nsaved - i - 1;
  memmove(&saved[i], &saved[i + 1], sizeof(Saved) * n);
  memmove(&hid[i], &hid[i + 1], n); memmove(&errs[i], &errs[i + 1], n);
  nsaved--;
  hid[nsaved] = 0; errs[nsaved] = 0;
}
// move entry i to the front (most recently connected first)
static void to_front(int i) {
  if (i <= 0 || i >= nsaved) return;
  Saved s = saved[i]; uint8_t h = hid[i], e = errs[i];
  memmove(&saved[1], &saved[0], sizeof(Saved) * i);
  memmove(&hid[1], &hid[0], i); memmove(&errs[1], &errs[0], i);
  saved[0] = s; hid[0] = h; errs[0] = e;
}

static void start_connect(const char* s, const char* pw) {
  if (strcmp(cur_ssid, s) != 0) auth_fails = 0;   // "refused 3 times" counts one network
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
  s_connecting = true; connect_started = millis(); last_reason = 0;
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
  if (en) { WiFi.mode(WIFI_STA); next_try = millis() + 2000; strcpy(state, "Looking for saved networks"); }
}

bool enabled() { return en; }

// Turning Wi-Fi off disconnects at once but switches the driver off (WIFI_OFF frees its buffers) only 30 s later:
// a TLS socket still reading a frame then freed a buffer the driver had already released and the radio crashed
// (LoadProhibited in esp_wifi_internal_free_rx_buffer, 2.3.1 stress test on Andy's V4, 2026-12-13). By then the
// uplink, brokers and downloads have seen the disconnect and closed their sockets.
// disconnect() must get false here: true switches the driver off at once, which is what 2.3.2 to 2.4.0 still did.
static uint32_t s_off_at = 0;
void setEnabled(bool on) {
  en = on; store();
  user_off = false;
  if (on) { s_off_at = 0; WiFi.mode(WIFI_STA); next_try = 0; strcpy(state, "Looking for saved networks"); }
  else { WiFi.disconnect(false, false); s_off_at = millis() | 1; s_connecting = false; pend.active = false; want_scan_join = false; scan_running = false; strcpy(state, "Off"); cur_ssid[0] = 0; }
}

bool connected() { return en && WiFi.status() == WL_CONNECTED; }
const char* ssid() { return cur_ssid; }
String ip() { return connected() ? WiFi.localIP().toString() : String(""); }
int rssi() { return connected() ? WiFi.RSSI() : 0; }
const char* stateText() { return state; }
bool passwordRefused(const char* ssid) { return auth_fails >= 3 && ssid && strcmp(ssid, cur_ssid) == 0; }
bool timeSynced() { return synced; }

void startScan() {
  if (!en || scan_running || s_connecting) return;   // a scan during a join upsets this driver (see start_connect)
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

const char* errText(uint8_t e) {
  switch (e) {
    case E_WRONG_PASSWORD: return "Wrong password";
    case E_NOT_FOUND: return "Network not found";
    case E_NO_ANSWER: return "No answer from the router";
    default: return "";
  }
}

bool savedInfo(int i, SavedInfo& o) {
  if (i < 0 || i >= nsaved) return false;
  memset(&o, 0, sizeof(o));
  strlcpy(o.ssid, saved[i].ssid, sizeof(o.ssid));
  o.hidden = hid[i]; o.err = errs[i]; o.secure = saved[i].pass[0] != 0;
  for (int k = 0; k < s_ncache; k++) if (strcmp(s_cache[k].ssid, saved[i].ssid) == 0) { o.inRange = true; o.rssi = s_cache[k].rssi; o.secure = s_cache[k].secure; break; }
  return true;
}

uint8_t lastError(const char* s) {
  int i = find(s);
  if (i >= 0) return errs[i];
  return strcmp(pend_err_ssid, s) == 0 ? pend_err : E_NONE;
}

bool connecting() { return en && (s_connecting || (pend.active && pend.retry)); }
const char* connectingSsid() { return s_connecting ? cur_ssid : (pend.active ? pend.ssid : ""); }
int takeJoinResult(char* out) {
  int r = join_result;
  if (!r) return 0;
  join_result = 0;
  if (out) strlcpy(out, join_result_ssid, 33);
  return r;
}
bool userDisconnected() { return user_off; }
uint32_t lastScanMs() { return scan_done_ms; }

static void wifi_on() { if (!en) { en = true; WiFi.mode(WIFI_STA); store(); } }

void join(const char* s, const char* pw, bool hidden, const char* replace) {
  if (!s || !*s) return;
  wifi_on();
  user_off = false;
  memset(&pend, 0, sizeof(pend));
  pend.active = true;
  strlcpy(pend.ssid, s, sizeof(pend.ssid));
  strlcpy(pend.pass, pw ? pw : "", sizeof(pend.pass));
  strlcpy(pend.replace, replace ? replace : "", sizeof(pend.replace));
  pend.hidden = hidden;
  join_result = 0;
  if (strcmp(pend_err_ssid, s) == 0) pend_err = E_NONE;
  auth_fails = 0;   // (silent_fails is kept: a station that went quiet is restarted on this try too)
  start_connect(pend.ssid, pend.pass);
}

void connectTo(const char* s, const char* pw) { join(s, pw, false, nullptr); }

void connectSaved(const char* s) {
  int i = find(s);
  if (i < 0) return;
  wifi_on();
  user_off = false;
  pend.active = false;
  auth_fails = 0;
  start_connect(saved[i].ssid, saved[i].pass);
}

void disconnect() {
  user_off = true;
  pend.active = false;
  s_connecting = false;
  want_scan_join = false;
  WiFi.disconnect(false, false);
  cur_ssid[0] = 0;
  strcpy(state, "Disconnected");
}

void forget(const char* s) {
  int i = find(s);
  if (i < 0) return;
  remove_at(i);
  store();
  if (strcmp(cur_ssid, s) == 0) { WiFi.disconnect(false, false); cur_ssid[0] = 0; s_connecting = false; strcpy(state, "Not connected"); next_try = millis() + 3000; }
  if (nsaved == 0 && !connected()) strcpy(state, "Not connected");
}

// the network just connected was a join from the screen: save it now (password proven)
static void save_pending() {
  int i = find(pend.ssid);
  int res = 1;
  if (i < 0 && pend.replace[0]) { int r = find(pend.replace); if (r >= 0) remove_at(r); }
  if (i < 0 && nsaved < MAX_SAVED) { i = nsaved++; memset(&saved[i], 0, sizeof(Saved)); hid[i] = 0; errs[i] = 0; }
  if (i >= 0) {
    strlcpy(saved[i].ssid, pend.ssid, sizeof(saved[i].ssid));
    strlcpy(saved[i].pass, pend.pass, sizeof(saved[i].pass));
    if (pend.hidden) hid[i] = 1;
    errs[i] = E_NONE;
    to_front(i);
    store();
    Serial.printf("WIFI saved '%s' (%d saved)\n", pend.ssid, nsaved);
  } else { res = 2; Serial.printf("WIFI '%s' connected, not saved: %d networks saved already\n", pend.ssid, nsaved); }
  join_result = res; strlcpy(join_result_ssid, pend.ssid, sizeof(join_result_ssid));
  if (strcmp(pend_err_ssid, pend.ssid) == 0) pend_err = E_NONE;
  memset(&pend, 0, sizeof(pend));
}

// pick the strongest saved network from the last scan; none in range: a saved hidden network, blind (one per pass)
static bool join_best_from_scan() {
  Net nets[20];
  int n = scanResults(nets, 20);
  for (int i = 0; i < n; i++) {
    int s = find(nets[i].ssid);
    if (s >= 0) { start_connect(saved[s].ssid, saved[s].pass); return true; }
  }
  for (int k = 0; k < nsaved; k++) {
    int s = (hidden_rr + k) % nsaved;
    if (!hid[s]) continue;
    hidden_rr = s + 1;
    start_connect(saved[s].ssid, saved[s].pass);
    return true;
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
  if (!en) {
    // signed: "| 1" can put s_off_at 1 ms ahead, and unsigned that read as 49 days, so the driver went off at once
    if (s_off_at && (int32_t)(millis() - s_off_at) > 30000) { s_off_at = 0; WiFi.mode(WIFI_OFF); }
    return;
  }
  uint32_t now = millis();
  if (scan_running && WiFi.scanComplete() != WIFI_SCAN_RUNNING) {
    scan_running = false;
    int found = WiFi.scanComplete();
    s_ncache = found >= 0 ? read_driver_results(s_cache, 20) : 0;
    scan_done_ms = now ? now : 1;
    Serial.printf("WIFI scan done: %d networks (%d after merge)\n", found, s_ncache);
    if (want_scan_join && !connected() && !s_connecting && !pend.active && !user_off) {
      want_scan_join = false;
      if (!join_best_from_scan()) { strcpy(state, nsaved ? "No saved network in range" : "Not connected"); next_try = now + 60000; }
    }
  }
  // a join started just above (after the scan) set connect_started after "now" was read: "now - connect_started"
  // then wrapped to ~4 billion, so the try was ended as "no answer" in the same pass and every join that followed a
  // scan failed (Andy's V4, 5 Dec: Wi-Fi never came back). Read the time again.
  now = millis();
  if (s_connecting) {
    wl_status_t st = WiFi.status();
    static uint32_t last_dbg = 0;
    if (now - last_dbg > 3000) { last_dbg = now; Serial.printf("WIFI status %d after %lus\n", (int)st, (unsigned long)((millis() - connect_started) / 1000)); }
    if (st == WL_CONNECTED) {
      s_connecting = false;
      snprintf(state, sizeof(state), "Connected to %s", cur_ssid);
      auth_fails = 0; silent_fails = 0;
      if (pend.active && strcmp(pend.ssid, cur_ssid) == 0) save_pending();
      else { int i = find(cur_ssid); if (i >= 0) { errs[i] = E_NONE; if (i > 0) { to_front(i); store(); } } }
      // the web server (maps, updates, the app's Wi-Fi API, mDNS) no longer starts here: it opens on demand (MSWeb::open)
    } else if ((st == WL_CONNECT_FAILED && (last_reason != 0 || now - connect_started > 8000)) || now - connect_started > 20000 ||
               last_reason == 15 || last_reason == 202 || last_reason == 204 || last_reason == 201) {
      // WL_CONNECT_FAILED is left over from the previous attempt until the driver reports again: taken at face value,
      // every retry after one real failure ended at 0 s and Wi-Fi never came back (Andy's V4, 2026-11-29). Only a
      // disconnect reason reported since this attempt began (last_reason), or 8 s of it, counts.
      s_connecting = false;
      int r = last_reason;
      silent_fails = r == 0 ? silent_fails + 1 : 0;
      bool auth = r == 15 || r == 202 || r == 204 || r == 2 || (st == WL_CONNECT_FAILED && r != 0);
      uint8_t err = auth ? E_WRONG_PASSWORD : (r == 201 ? E_NOT_FOUND : E_NO_ANSWER);
      Serial.printf("WIFI try on '%s' failed: reason %d -> %s\n", cur_ssid, r, errText(err));
      WiFi.disconnect(false, false);
      if (pend.active && strcmp(pend.ssid, cur_ssid) == 0) {
        // a join from the screen: 2 tries (the first try after a boot can fail with an auth reason on some routers,
        // Greg's R8 2026-11-29), then the screen says why in words and nothing is saved
        pend.tries++;
        if (pend.tries < 2) {
          pend.retry = true; next_try = now + 2000;
          snprintf(state, sizeof(state), "Connecting to %s (try 2)", cur_ssid);
        } else {
          join_result = -(int)err; strlcpy(join_result_ssid, pend.ssid, sizeof(join_result_ssid));
          int i = find(pend.ssid);
          if (i >= 0) errs[i] = err;
          else { pend_err = err; strlcpy(pend_err_ssid, pend.ssid, sizeof(pend_err_ssid)); }
          snprintf(state, sizeof(state), "%s: %s", cur_ssid, errText(err));
          memset(&pend, 0, sizeof(pend));
          cur_ssid[0] = 0;
          next_try = now + 15000;   // then auto-join goes back to the saved networks
        }
      } else {
        int i = find(cur_ssid);
        // The first try after a boot often fails with an auth reason (202) on some routers and the second works
        // (Greg's R8, 2026-11-29). A saved network: retry in 5 s, and only call it a wrong password after 3 in a row.
        if (auth) auth_fails++; else auth_fails = 0;
        if (i >= 0) errs[i] = auth && auth_fails < 3 ? E_NONE : err;
        if (auth && auth_fails < 3) snprintf(state, sizeof(state), "Connecting to %s (try %u)", cur_ssid, (unsigned)auth_fails + 1);
        else snprintf(state, sizeof(state), "%s: %s", cur_ssid, errText(err));
        // a refused password is not tried every 30 s for ever (it locked some routers out): every 5 min, and the Wi-Fi page asks for it again
        next_try = now + (auth && auth_fails < 3 ? 5000 : (auth ? 300000 : 30000));
        if (auth && auth_fails < 3) join_idx = join_idx > 0 ? join_idx - 1 : 0;   // same network again
      }
    }
  } else if (pend.active) {
    if (pend.retry && now > next_try) { pend.retry = false; start_connect(pend.ssid, pend.pass); }
  } else if (WiFi.status() != WL_CONNECTED) {
    if (strncmp(state, "Connected", 9) == 0) { strcpy(state, nsaved ? "Connection lost" : "Not connected"); next_try = now + 5000; }
    if (now > next_try && !scan_running && nsaved > 0 && !user_off) {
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
