#include "MSNetGate.h"
#include "MSTlsWdt.h"
#include "MSNetStats.h"
#include "MSWifi.h"
#include "MSUplink.h"
#include "MSMapNet.h"
#include "MSRegions.h"
#include <esp_http_client.h>
#include <esp_heap_caps.h>
#include <Preferences.h>
#include <target.h>
#include <math.h>

extern "C" esp_err_t esp_crt_bundle_attach(void* conf);   // ESP-IDF bundle (Arduino's WiFiClientSecure shadows the header)

namespace MSNetStats {

static const uint32_t VERSION = 2;
static const char* HOST = "https://meshsonar.com";
// once an hour in the background, and when Home is opened with values older than 15 minutes (refreshIfOlder)
static const uint32_t EVERY_MS = 60UL * 60 * 1000, RETRY_MS = 5UL * 60 * 1000;
static const uint32_t STACK = 7168;   // TLS handshake + certificate check; the task exists only during a fetch

static Data cur = {};                 // shown
static Data* wk = nullptr;            // the task's copy (PSRAM)
#define work (*wk)
static bool loaded = false;
static char state[64] = "Waiting for Wi-Fi";
static volatile bool task_running = false, task_done = false, task_ok = false;
static char task_state[64];
static uint32_t task_hw = 0, done_ms = 0, next_ms = 0, wifi_since = 0;
static bool need_region = true, region_by_code = false, force = false;
static bool pos_valid = false; static double pos_lat = 0, pos_lon = 0;
static char manual[24] = "";          // region picked by the owner (slug), empty = automatic
static char* sbuf = nullptr;          // summary body (PSRAM)
static const int SBUF = 16384;
static char* rbuf = nullptr;          // read chunk (PSRAM)

static Checkup ck = {};               // shown
static Checkup* ckw = nullptr;        // the task's copy (PSRAM)
static volatile bool ck_want = false, ck_mode = false;
const Checkup& checkup() { return ck; }
void requestCheckup(const uint8_t* pub32) {
  uint32_t t = rtc_clock.getCurrentTime();
  bool same = memcmp(ck.pub, pub32, 32) == 0;
  if (same && (ck.state == 2 || (ck.state == 3 && t > ck.at && t - ck.at < 120))) return;
  if (!same) { memset(&ck, 0, sizeof(ck) - sizeof(ck.seq)); memcpy(ck.pub, pub32, 32); }
  ck.state = MSWifi::connected() ? 2 : 1;
  ck.seq++;
  ck_want = true;
}

const Data& data() { return cur; }
const char* stateText() { return state; }
bool busy() { return task_running; }
void refreshIfOlder(uint32_t sec) {
  if (task_running || force) return;
  uint32_t t = rtc_clock.getCurrentTime();
  if (cur.fetched_at && t > cur.fetched_at && t - cur.fetched_at < sec) return;
  if (done_ms && millis() - done_ms < 60000) return;   // not again within a minute of the last try
  force = true;
}
void refreshNow() { force = true; }
static bool pos_gps = false;
void setPositionGps(bool gps) { pos_gps = gps; }
void forgetRegion() { need_region = true; force = true; }
const char* manualRegion() { return manual; }
void setManualRegion(const char* in) {
  char t[24]; int o = 0;
  for (; in && *in && o < (int)sizeof(t) - 1; in++) { char c = tolower(*in); if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-') t[o++] = c; }
  t[o] = 0;
  strcpy(manual, t);
  Preferences p;
  if (p.begin("msnet", false)) { p.putString("manual", manual); p.end(); }
  need_region = true; force = true;
}

static void load() {
  loaded = true;
  if (!wk) wk = (Data*) heap_caps_calloc(1, sizeof(Data), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  Preferences p;
  if (p.begin("msnet", true)) {
    if (p.getBytesLength("d") == sizeof(Data)) { Data d; p.getBytes("d", &d, sizeof(d)); if (d.version == VERSION) cur = d; }
    region_by_code = p.getBool("bycode", false);
    String m = p.getString("manual", ""); strncpy(manual, m.c_str(), sizeof(manual) - 1);
    p.end();
  }
  need_region = cur.slug[0] == 0;
  if (cur.fetched_at) snprintf(state, sizeof(state), "Saved figures");
}

static void save() {
  Preferences p;
  if (!p.begin("msnet", false)) return;
  p.putBytes("d", &cur, sizeof(cur)); p.putBool("bycode", region_by_code);
  p.end();
}

void setPosition(bool valid, double lat, double lon) {
  if (!loaded) load();
  bool was = pos_valid;
  pos_valid = valid; pos_lat = lat; pos_lon = lon;
  if (valid && manual[0] && pos_gps && cur.slug[0] && (strcasecmp(cur.slug, manual) == 0 || strcasecmp(cur.code, manual) == 0)) {
    // a region set by hand used to hold for ever: Andy's V4 kept "ord" (set in Chicago) for a day in Columbus. A GPS
    // fix more than ~100 km outside that region now hands the choice back to the position.
    const float m = 1.0f;
    if (lon < cur.bbox[0] - m || lon > cur.bbox[2] + m || lat < cur.bbox[1] - m || lat > cur.bbox[3] + m) {
      Serial.printf("NETSTATS GPS fix %.3f,%.3f is far outside the region set by hand (%s): back to automatic\n", lat, lon, manual);
      setManualRegion("");
    }
  }
  if (!valid || manual[0]) return;   // a region the owner picked holds while the radio is in or near it
  if (!was && region_by_code) need_region = true;   // first position: pick by position rather than by code
  if (cur.slug[0] && !region_by_code) {
    const float m = 0.2f;   // about 20 km outside the box: the radio has moved to another region
    if (lon < cur.bbox[0] - m || lon > cur.bbox[2] + m || lat < cur.bbox[1] - m || lat > cur.bbox[3] + m) need_region = true;
  }
}

// ------------------------------------------------------------------ HTTP
typedef void (*ChunkFn)(const char* p, int n, void* ud);

static int http_get(const char* url, ChunkFn fn, void* ud) {
  esp_http_client_config_t cfg = {};
  cfg.url = url;
  cfg.crt_bundle_attach = esp_crt_bundle_attach;
  cfg.timeout_ms = 12000;
  cfg.buffer_size = 1024;
  cfg.buffer_size_tx = 512;
  cfg.user_agent = "meshsonar-fw/" MS_FW_VERSION;
  esp_http_client_handle_t c = esp_http_client_init(&cfg);
  if (!c) return -1;
  int status = -2;
  if (esp_http_client_open(c, 0) == ESP_OK) {
    esp_http_client_fetch_headers(c);
    status = esp_http_client_get_status_code(c);
    if (status == 200) {
      int r;
      while ((r = esp_http_client_read(c, rbuf, 1024)) > 0) fn(rbuf, r, ud);
      if (r < 0) status = -3;
    }
    esp_http_client_close(c);
  }
  esp_http_client_cleanup(c);
  return status;
}

// ------------------------------------------------------------------ /v1/regions, read as a stream (about 280 KB)
// Each region row starts with "code", then "slug", "name", ..., "bbox":[w,s,e,n]; the group list ("groups") follows.
struct Scan {
  char want[8]; char want_slug[24];
  char code[8], slug[24], name[48]; bool name_set; float bb[4]; int nb;
  char tail[12]; int mode; char* dest; int cap, len; bool esc; char num[24]; int nl; bool done;
  bool found; double best_area; char b_code[8], b_slug[24], b_name[48]; float b_bb[4];
  bool by_code; char c_code[8], c_slug[24], c_name[48]; float c_bb[4];
  bool by_slug; char m_code[8], m_slug[24], m_name[48]; float m_bb[4];
  double near_d; char n_code[8], n_slug[24], n_name[48]; float n_bb[4];
};
static Scan* sc = nullptr;   // PSRAM

static bool ends(const char* t, const char* suf) { size_t a = strlen(t), b = strlen(suf); return a >= b && memcmp(t + a - b, suf, b) == 0; }

static void region_done(Scan& s) {
  if (!s.slug[0] || s.nb != 4) return;
  MSRegions::collectAdd(s.code, s.bb);   // the radio keeps every region's box for offline use (MSRegions)
  if (s.want_slug[0] && !s.by_slug && (strcasecmp(s.slug, s.want_slug) == 0 || strcasecmp(s.code, s.want_slug) == 0)) {
    s.by_slug = true; strcpy(s.m_code, s.code); strcpy(s.m_slug, s.slug); strcpy(s.m_name, s.name); memcpy(s.m_bb, s.bb, sizeof(s.bb));
  }
  if (strcasecmp(s.code, s.want) == 0 && !s.by_code) {
    s.by_code = true; strcpy(s.c_code, s.code); strcpy(s.c_slug, s.slug); strcpy(s.c_name, s.name); memcpy(s.c_bb, s.bb, sizeof(s.bb));
  }
  if (!pos_valid) return;
  if (pos_lon >= s.bb[0] && pos_lon <= s.bb[2] && pos_lat >= s.bb[1] && pos_lat <= s.bb[3]) {
    double area = (double)(s.bb[2] - s.bb[0]) * (s.bb[3] - s.bb[1]);
    if (!s.found || area < s.best_area) {
      s.found = true; s.best_area = area;
      strcpy(s.b_code, s.code); strcpy(s.b_slug, s.slug); strcpy(s.b_name, s.name); memcpy(s.b_bb, s.bb, sizeof(s.bb));
    }
  }
  double cy = (s.bb[1] + s.bb[3]) / 2, cx = (s.bb[0] + s.bb[2]) / 2;
  double dy = cy - pos_lat, dx = (cx - pos_lon) * cos(pos_lat * M_PI / 180);
  double d = sqrt(dx * dx + dy * dy) * 111.2;
  if (d < s.near_d) { s.near_d = d; strcpy(s.n_code, s.code); strcpy(s.n_slug, s.slug); strcpy(s.n_name, s.name); memcpy(s.n_bb, s.bb, sizeof(s.bb)); }
}

static void scan_chunk(const char* p, int n, void* ud) {
  Scan& s = *(Scan*)ud;
  for (int i = 0; i < n && !s.done; i++) {
    char ch = p[i];
    if (s.mode == 1) {   // inside a string value
      if (s.esc) { s.esc = false; if (s.len < s.cap - 1) s.dest[s.len++] = ch; }
      else if (ch == '\\') s.esc = true;
      else if (ch == '"') { s.dest[s.len] = 0; s.mode = 0; }
      else if (s.len < s.cap - 1) s.dest[s.len++] = ch;
      continue;
    }
    if (s.mode == 2) {   // inside the bbox array
      if (ch == ',' || ch == ']') {
        s.num[s.nl] = 0;
        if (s.nb < 4 && s.nl) s.bb[s.nb++] = atof(s.num);
        s.nl = 0;
        if (ch == ']') { s.mode = 0; region_done(s); }
      } else if (s.nl < (int)sizeof(s.num) - 1 && ch != ' ') s.num[s.nl++] = ch;
      continue;
    }
    size_t tl = strlen(s.tail);
    if (tl == sizeof(s.tail) - 1) { memmove(s.tail, s.tail + 1, tl - 1); tl--; }
    s.tail[tl] = ch; s.tail[tl + 1] = 0;
    if (ch == '"') {
      auto start = [&](char* d, int cap) { s.mode = 1; s.dest = d; s.cap = cap; s.len = 0; s.esc = false; s.tail[0] = 0; };
      if (ends(s.tail, "\"code\":\"")) { s.slug[0] = 0; s.name[0] = 0; s.name_set = false; s.nb = 0; start(s.code, sizeof(s.code)); }
      else if (ends(s.tail, "\"slug\":\"")) start(s.slug, sizeof(s.slug));
      else if (ends(s.tail, "\"name\":\"") && !s.name_set) { s.name_set = true; start(s.name, sizeof(s.name)); }
    } else if (ch == '[' && ends(s.tail, "\"bbox\":[")) { s.mode = 2; s.nb = 0; s.nl = 0; s.tail[0] = 0; }
    else if (ch == ':' && ends(s.tail, "\"groups\":")) s.done = true;
  }
}

static bool resolve_region() {
  if (!sc) sc = (Scan*) heap_caps_malloc(sizeof(Scan), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!sc) { snprintf(task_state, sizeof(task_state), "Out of memory"); return false; }
  memset(sc, 0, sizeof(Scan));
  sc->near_d = 1e9;
  strncpy(sc->want, MSUplink::iata(), sizeof(sc->want) - 1);
  strncpy(sc->want_slug, manual, sizeof(sc->want_slug) - 1);
  char url[96]; snprintf(url, sizeof(url), "%s/v1/regions", HOST);
  MSRegions::collectBegin();
  int st = http_get(url, scan_chunk, sc);
  if (st == 200 && sc->done) MSRegions::collectCommit(rtc_clock.getCurrentTime());   // whole list read (up to "groups")
  if (st != 200) { snprintf(task_state, sizeof(task_state), st < 0 ? "Can't reach MeshSonar" : "MeshSonar answered %d", st); return false; }
  const char *c, *sl, *nm; const float* bb;
  if (manual[0]) {
    if (!sc->by_slug) { snprintf(task_state, sizeof(task_state), "No MeshSonar region \"%s\"", manual); return false; }
    c = sc->m_code; sl = sc->m_slug; nm = sc->m_name; bb = sc->m_bb; region_by_code = false;
  } else if (sc->found) { c = sc->b_code; sl = sc->b_slug; nm = sc->b_name; bb = sc->b_bb; region_by_code = false; }
  else if (pos_valid && sc->near_d < 150) { c = sc->n_code; sl = sc->n_slug; nm = sc->n_name; bb = sc->n_bb; region_by_code = false; }
  else if (sc->by_code) { c = sc->c_code; sl = sc->c_slug; nm = sc->c_name; bb = sc->c_bb; region_by_code = true; }
  else { snprintf(task_state, sizeof(task_state), "No MeshSonar region here yet"); return false; }
  if (strcmp(work.slug, sl) != 0) {   // another region: the old figures are not about it
    work.fetched_at = 0;
    work.repeaters24h = work.companions24h = work.rooms24h = work.repeaters_total = -1;
    work.observers_online = work.packets24h = work.packets_hour = work.messages24h = -1;
  }
  strncpy(work.code, c, sizeof(work.code) - 1); strncpy(work.slug, sl, sizeof(work.slug) - 1); strncpy(work.name, nm, sizeof(work.name) - 1);
  memcpy(work.bbox, bb, sizeof(work.bbox));
  return true;
}

// ------------------------------------------------------------------ /v1/summary
struct Body { int len; bool over; };
static void body_chunk(const char* p, int n, void* ud) {
  Body& b = *(Body*)ud;
  if (b.len + n >= SBUF) { b.over = true; n = SBUF - 1 - b.len; }
  if (n > 0) { memcpy(sbuf + b.len, p, n); b.len += n; }
  sbuf[b.len] = 0;
}

// the value of "key" at the top level of the object that starts at from ('{'), searching up to to; returns its start
// and, for an object, its end (a key of the same name inside a nested object or array is not matched)
static bool span(const char* from, const char* to, const char* key, const char** a, const char** b) {
  char k[40]; snprintf(k, sizeof(k), "\"%s\":", key);
  size_t kl = strlen(k);
  int depth = 0; bool str = false, esc = false;
  const char* p = nullptr;
  for (const char* q = from; q < to; q++) {
    char ch = *q;
    if (str) { if (esc) esc = false; else if (ch == '\\') esc = true; else if (ch == '"') str = false; continue; }
    if (ch == '"') {
      if (depth == 1 && q + kl <= to && memcmp(q, k, kl) == 0) { p = q + kl; break; }
      str = true;
    } else if (ch == '{' || ch == '[') depth++;
    else if (ch == '}' || ch == ']') { if (--depth == 0) return false; }
  }
  if (!p) return false;
  if (*p != '{') { *a = p; *b = p; return true; }
  depth = 0; str = false; esc = false;
  for (const char* q = p; q < to; q++) {
    char ch = *q;
    if (str) { if (esc) esc = false; else if (ch == '\\') esc = true; else if (ch == '"') str = false; continue; }
    if (ch == '"') str = true;
    else if (ch == '{' || ch == '[') depth++;
    else if (ch == '}' || ch == ']') { if (--depth == 0) { *a = p; *b = q + 1; return true; } }
  }
  return false;
}
static int32_t num_in(const char* from, const char* to, const char* key) {
  const char *a, *b;
  if (!span(from, to, key, &a, &b)) return -1;
  if (*a == 'n') return -1;   // null
  return (int32_t)atol(a);
}

static bool fetch_summary() {
  if (!sbuf) { snprintf(task_state, sizeof(task_state), "Out of memory"); return false; }
  char url[128]; snprintf(url, sizeof(url), "%s/v1/summary?region=%s&window=24h", HOST, work.slug);
  Body b = {};
  sbuf[0] = 0;
  int st = http_get(url, body_chunk, &b);
  if (st != 200) { snprintf(task_state, sizeof(task_state), st < 0 ? "Can't reach MeshSonar" : "MeshSonar answered %d", st); if (st == 404) need_region = true; return false; }
  const char* all = sbuf; const char* end = sbuf + b.len;
  const char *d0, *d1;
  if (!span(all, end, "data", &d0, &d1) || *d0 != '{') { snprintf(task_state, sizeof(task_state), "Unexpected answer from MeshSonar"); return false; }
  const char *n0, *n1, *x0, *x1;
  if (span(d0, d1, "nodes", &n0, &n1) && *n0 == '{') {
    if (span(n0, n1, "active24h", &x0, &x1) && *x0 == '{') {
      work.repeaters24h = num_in(x0, x1, "repeater"); work.companions24h = num_in(x0, x1, "companion"); work.rooms24h = num_in(x0, x1, "room");
    }
    if (span(n0, n1, "total", &x0, &x1) && *x0 == '{') work.repeaters_total = num_in(x0, x1, "repeater");
  }
  if (span(d0, d1, "observers", &n0, &n1) && *n0 == '{' && span(n0, n1, "online", &x0, &x1) && *x0 == '{') {
    int32_t f = num_in(x0, x1, "fixed"), ph = num_in(x0, x1, "phone"), o = num_in(x0, x1, "outside");
    work.observers_online = (f < 0 && ph < 0 && o < 0) ? -1 : (f > 0 ? f : 0) + (ph > 0 ? ph : 0) + (o > 0 ? o : 0);
  } else work.observers_online = -1;
  if (span(d0, d1, "packets", &n0, &n1) && *n0 == '{') { work.packets24h = num_in(n0, n1, "last24h"); work.packets_hour = num_in(n0, n1, "lastHour"); }
  if (span(d0, d1, "channels", &n0, &n1) && *n0 == '{') work.messages24h = num_in(n0, n1, "messages24h");
  work.fetched_at = rtc_clock.getCurrentTime();
  return true;
}

// ------------------------------------------------------------------ /v1/nodes/<key>/checkup
// the end of the object or array that starts at p ('{' or '['), or nullptr
static const char* group_end(const char* p, const char* to) {
  int depth = 0; bool str = false, esc = false;
  for (const char* q = p; q < to; q++) {
    char ch = *q;
    if (str) { if (esc) esc = false; else if (ch == '\\') esc = true; else if (ch == '"') str = false; continue; }
    if (ch == '"') str = true;
    else if (ch == '{' || ch == '[') depth++;
    else if (ch == '}' || ch == ']') { if (--depth == 0) return q + 1; }
  }
  return nullptr;
}
// a JSON string value at the top level of the object [from, to) into out (UTF-8, escapes undone); false when absent/null
static bool str_in(const char* from, const char* to, const char* key, char* out, size_t n) {
  const char *a, *b;
  out[0] = 0;
  if (!span(from, to, key, &a, &b) || *a != '"') return false;
  size_t o = 0;
  for (const char* q = a + 1; q < to && *q != '"' && o + 4 < n; q++) {
    if (*q != '\\') { out[o++] = *q; continue; }
    if (++q >= to) break;
    switch (*q) {
      case 'n': out[o++] = ' '; break;
      case 't': out[o++] = ' '; break;
      case 'u': {
        if (q + 4 >= to) { q = to; break; }
        char h[5] = { q[1], q[2], q[3], q[4], 0 }; q += 4;
        unsigned cp = (unsigned) strtoul(h, nullptr, 16);
        if (cp < 0x80) out[o++] = (char) cp;
        else if (cp < 0x800) { out[o++] = (char)(0xC0 | (cp >> 6)); out[o++] = (char)(0x80 | (cp & 0x3F)); }
        else if (cp < 0xD800 || cp > 0xDFFF) { out[o++] = (char)(0xE0 | (cp >> 12)); out[o++] = (char)(0x80 | ((cp >> 6) & 0x3F)); out[o++] = (char)(0x80 | (cp & 0x3F)); }
        break;
      }
      default: out[o++] = *q;   // \" \\ \/
    }
  }
  out[o] = 0;
  return true;
}

static bool fetch_checkup() {
  Checkup& w = *ckw;
  if (!sbuf) { w.state = 5; return false; }
  char hex[65];
  for (int i = 0; i < 32; i++) snprintf(hex + i * 2, 3, "%02x", w.pub[i]);
  char url[192];
  if (cur.slug[0]) snprintf(url, sizeof(url), "%s/v1/nodes/%s/checkup?region=%s", HOST, hex, cur.slug);
  else snprintf(url, sizeof(url), "%s/v1/nodes/%s/checkup", HOST, hex);
  Body b = {};
  sbuf[0] = 0;
  int st = http_get(url, body_chunk, &b);
  if (st == 404) { w.state = 4; return true; }
  if (st != 200 || b.over) { w.state = 5; return false; }
  const char* end = sbuf + b.len;
  const char *d0, *d1;
  if (!span(sbuf, end, "data", &d0, &d1) || *d0 != '{') { w.state = 5; return false; }
  str_in(d0, d1, "verdict", w.verdict, sizeof(w.verdict));
  str_in(d0, d1, "headline", w.headline, sizeof(w.headline));
  w.fix[0] = 0;
  // findings come worst first: the first bad or warn one that says what to do
  const char *f0, *f1;
  if (span(d0, d1, "findings", &f0, &f1) && *f0 == '[') {
    const char* fe = group_end(f0, d1);
    for (const char* q = f0 + 1; fe && q < fe && !w.fix[0]; ) {
      while (q < fe && *q != '{') q++;
      if (q >= fe) break;
      const char* oe = group_end(q, fe);
      if (!oe) break;
      char sev[8];
      if (str_in(q, oe, "severity", sev, sizeof(sev)) && (!strcmp(sev, "bad") || !strcmp(sev, "warn"))) str_in(q, oe, "fix", w.fix, sizeof(w.fix));
      q = oe;
    }
  }
  w.at = rtc_clock.getCurrentTime();
  w.state = 3;
  return true;
}

static void fetch_task(void*) {
  MSTlsWdt::begin();   // see MSTlsWdt.h
  bool gated = MSNetGate::take();   // one background HTTPS job at a time (internal RAM)
  bool ok = true;
  task_state[0] = 0;
  // the region list is also read when the radio's saved copy (MSRegions) is missing or a day old
  uint32_t t = rtc_clock.getCurrentTime();
  bool table_old = MSRegions::count() == 0 || (t > 1700000000 && t - MSRegions::savedAt() > 86400);
  if (ck_mode) ok = fetch_checkup();
  else {
    if (need_region || !work.slug[0] || table_old) { ok = resolve_region(); if (ok) need_region = false; }
    if (ok) ok = fetch_summary();
  }
  task_ok = ok;
  task_hw = uxTaskGetStackHighWaterMark(nullptr);
  task_done = true;
  if (gated) MSNetGate::give();
  MSTlsWdt::end();
  MSUplink::jobEnd();
  vTaskDelete(nullptr);
}

void loop() {
  if (!loaded) load();
  uint32_t now = millis();
  // the uplink files packets under this region: by position or by hand only (by code is our own IATA, circular)
  { // a region set by hand counts only once the loaded region is that one (before, a stale saved region was used)
    bool man_ok = manual[0] && (strcasecmp(cur.slug, manual) == 0 || strcasecmp(cur.code, manual) == 0);
    bool trusted = cur.slug[0] && !need_region && (manual[0] ? man_ok : !region_by_code);
    MSUplink::setRegion(cur.code, cur.bbox, trusted, manual[0] != 0);
  }
  if (task_done && ck_mode) {
    task_done = false; task_running = false; done_ms = now; ck_mode = false;
    if (memcmp(ckw->pub, ck.pub, 32) == 0) { uint32_t sq = ck.seq; ck = *ckw; ck.seq = sq + 1; }
    Serial.printf("NETSTATS checkup %s state=%u stack_free=%u\n", ck.verdict, (unsigned) ck.state, (unsigned) task_hw);
  }
  if (task_done) {
    task_done = false; task_running = false; done_ms = now;
    if (task_ok) {
      cur = work; cur.version = VERSION;
      save();
      // the map overlays and repeater names follow this region
      if (cur.slug[0] && strcmp(MSMapNet::region(), cur.slug) != 0) MSMapNet::setRegion(cur.slug);
      snprintf(state, sizeof(state), "Updated");
      next_ms = now + EVERY_MS;
    } else {
      strncpy(state, task_state[0] ? task_state : "Update failed", sizeof(state) - 1);
      next_ms = now + RETRY_MS;
    }
    Serial.printf("NETSTATS %s region=%s stack_free=%u\n", task_ok ? "ok" : state, cur.slug, (unsigned)task_hw);
  }
  if (task_running) return;
  if (!MSWifi::connected()) {
    wifi_since = 0; if (!cur.fetched_at) snprintf(state, sizeof(state), "Waiting for Wi-Fi");
    if (ck_want && ck.state == 2) { ck.state = 1; ck.seq++; }
    return;
  }
  // a check-up the owner is looking at goes before the hourly figures
  if (ck_want && !(done_ms && now - done_ms < 5000)) {
    if (!ckw) ckw = (Checkup*) heap_caps_calloc(1, sizeof(Checkup), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!sbuf) sbuf = (char*) heap_caps_malloc(SBUF, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!rbuf) rbuf = (char*) heap_caps_malloc(1024, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (ckw && sbuf && rbuf && !MSUplink::makeRoom(STACK + 1536) && MSUplink::roomComing()) return;   // RAM on its way: next pass
    if (!ckw || !sbuf || !rbuf || !MSUplink::makeRoom(STACK + 1536)) { ck_want = false; ck.state = 5; ck.seq++; return; }
    ck_want = false;
    *ckw = ck; ckw->state = 2;
    if (ck.state != 2) { ck.state = 2; ck.seq++; }
    ck_mode = true; task_running = true;
    MSUplink::jobStart();
    if (xTaskCreatePinnedToCore(fetch_task, "msnet", STACK, nullptr, 0, nullptr, 0) != pdPASS) {
      MSUplink::jobEnd(); task_running = false; ck_mode = false; ck.state = 5; ck.seq++;
    }
    return;
  }
  if (!wifi_since) { wifi_since = now; if (!force) next_ms = now + 10000; }   // let Wi-Fi and time settle first
  if (!force && (int32_t)(now - next_ms) < 0) return;
  if (done_ms && now - done_ms < 5000) return;   // the previous task's memory is released by the idle task first
  if (!MSUplink::makeRoom(STACK + 1536)) {
    snprintf(state, sizeof(state), "Waiting for free memory");
    if (MSUplink::roomComing()) return;   // the uplink is closing to make room: try again on the next pass
    next_ms = now + 30000; force = false;
    return;
  }
  if (!sbuf) sbuf = (char*) heap_caps_malloc(SBUF, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!rbuf) rbuf = (char*) heap_caps_malloc(1024, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!sbuf || !rbuf || !wk) { snprintf(state, sizeof(state), "Out of memory"); next_ms = now + RETRY_MS; return; }
  force = false;
  work = cur;
  task_running = true;
  snprintf(state, sizeof(state), "Updating");
  MSUplink::jobStart();
  if (xTaskCreatePinnedToCore(fetch_task, "msnet", STACK, nullptr, 0,   /* idle priority: long TLS handshakes must not starve the CPU 0 idle task (task watchdog) */ nullptr, 0) != pdPASS) {
    MSUplink::jobEnd(); task_running = false; snprintf(state, sizeof(state), "Waiting for free memory"); next_ms = now + 30000;
  }
}

}  // namespace MSNetStats
