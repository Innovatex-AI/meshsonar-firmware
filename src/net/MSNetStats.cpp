#include "MSNetGate.h"
#include "MSTlsWdt.h"
#include "MSNetStats.h"
#include "MSWifi.h"
#include "MSUplink.h"
#include "MSMapNet.h"
#include "MSRegions.h"
#ifdef MS_TDECK_UI
#include "MSJson.h"
#include "MSJOut.h"
#endif
#include "MSJson.h"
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

static NodeFacts nf = {};               // shown
static NodeFacts* nfw = nullptr;        // the task's copy (PSRAM)
static volatile bool nf_want = false, nf_mode = false;
const NodeFacts& nodeFacts() { return nf; }
#ifdef MS_TDECK_UI
static NameHit* fn_hits = nullptr; static int fn_n = 0; static char fn_name[32], fn_job[32];
static volatile bool fn_want = false, fn_mode = false; static FindState fn_state = FIND_NONE; static uint32_t fn_since = 0;
void findName(const char* name) {
  strlcpy(fn_name, name, sizeof(fn_name));
  if (!MSWifi::connected()) { fn_state = FIND_NO_WIFI; return; }
  if (strlen(fn_name) < 2) { if (!task_running) fn_n = 0; fn_state = task_running ? FIND_FAILED : FIND_DONE; return; }   // the site searches from two letters on
  fn_state = FIND_BUSY; fn_want = true; fn_since = millis();
}
void findStop() { fn_want = false; fn_state = FIND_NONE; }
FindState findState() { return fn_state; }
int findHits(const NameHit** out) { *out = fn_hits; return fn_state == FIND_DONE && fn_hits ? fn_n : 0; }
#endif
void requestNodeFacts(const uint8_t* pub32) {
  uint32_t t = rtc_clock.getCurrentTime();
  bool same = memcmp(nf.pub, pub32, 32) == 0;
  if (same && (nf.state == 2 || (nf.state == 3 && t > nf.at && t - nf.at < 120))) return;
  if (!same) { memset(&nf, 0, sizeof(nf) - sizeof(nf.seq)); memcpy(nf.pub, pub32, 32); }
  nf.state = MSWifi::connected() ? 2 : 1;
  nf.seq++;
  nf_want = true;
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
static bool fetch_facts() {
  NodeFacts& w = *nfw;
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
  if (!MSNodeFacts::parse(sbuf, sbuf + b.len, w.f)) { w.state = 5; return false; }
  w.at = rtc_clock.getCurrentTime();
  w.state = 3;
  return true;
}

#ifdef MS_TDECK_UI
// "2027-01-01T18:04:11.769Z" -> seconds since 1970, 0 when it is not that
static uint32_t iso_time(const char* s) {
  int y, m, d, h, mi, se; if (sscanf(s, "%d-%d-%dT%d:%d:%d", &y, &m, &d, &h, &mi, &se) != 6 || y < 2020) return 0;
  y -= m <= 2; int era = y / 400, yoe = y - era * 400, doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1, doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return (uint32_t)(era * 146097 + doe - 719468) * 86400u + h * 3600 + mi * 60 + se;
}
static bool fetch_name() {
  fn_n = 0;
  char q[100]; int o = 0;
  for (const uint8_t* s = (const uint8_t*)fn_job; *s && o < (int)sizeof(q) - 4; s++) { if (isalnum(*s) || *s == '-' || *s == '_' || *s == '.') q[o++] = *s; else o += snprintf(q + o, 4, "%%%02X", *s); }
  q[o] = 0;
  char url[220];
  if (cur.slug[0]) snprintf(url, sizeof(url), "%s/v1/nodes?region=%s&role=companion&q=%s&limit=10", HOST, cur.slug, q);
  else snprintf(url, sizeof(url), "%s/v1/nodes?role=companion&q=%s&limit=10", HOST, q);
  Body b = {}; sbuf[0] = 0;
  if (http_get(url, body_chunk, &b) != 200) return false;
  const char* e = sbuf + b.len; const char* d = MSJson::get(sbuf, e, "data");
  size_t n = strlen(fn_job);
  for (const char* p = d ? MSJson::first(d, e) : nullptr; p && fn_n < 10; p = MSJson::next(p, e)) {
    NameHit& h = fn_hits[fn_n]; char k[68], t[32];
    if (!MSJson::getStr(p, e, "key", k, sizeof(k)) || strlen(k) != 64 || !MSJson::getStr(p, e, "name", h.name, sizeof(h.name))) continue;
    if (strcmp(h.name, fn_job) && !(n >= 20 && strlen(h.name) > 23 && !strncmp(h.name, fn_job, n))) continue;   // a name of over 23 bytes is kept shortened with a message
    if (!MSWeb::hexTo(k, h.key, 32)) continue;
    h.last = MSJson::getStr(p, e, "lastHeardAt", t, sizeof(t)) ? iso_time(t) : 0;
    h.lat = h.lon = 0;
    const char* ps = MSJson::get(p, e, "position");
    if (ps && *MSJson::ws(ps, e) == '{') { h.lat = (int32_t)lround(MSJson::getNum(ps, e, "lat", 0) * 1e6); h.lon = (int32_t)lround(MSJson::getNum(ps, e, "lon", 0) * 1e6); }
    fn_n++;
  }
  return true;
}
#endif
#ifdef MS_TDECK_UI
static Overview* ovs = nullptr;         // [3] shown, [3] = the task's copy (PSRAM)
static volatile int ov_want = -1, ov_mode = -1;
const Overview* overview(int w) {
  if (!ovs) ovs = (Overview*) heap_caps_calloc(4, sizeof(Overview), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  return ovs && w >= 0 && w < 3 ? &ovs[w] : nullptr;
}
void requestOverview(int w) {
  if (!overview(w) || ov_want == w || ov_mode == w) return;
  static uint32_t tried[3] = { 0 };
  uint32_t t = rtc_clock.getCurrentTime();
  if (ovs[w].state == 3 && t >= ovs[w].at && t - ovs[w].at < 300) return;
  if (tried[w] && millis() - tried[w] < 60000 && ovs[w].state != 0) return;   // one try a minute
  tried[w] = millis() | 1;
  ov_want = w; if (ovs[w].state != 3) ovs[w].state = 1;
}
static bool fetch_overview() {
  Overview& o = ovs[3]; memset(&o, 0, sizeof(o)); o.state = 5;
  static const char* W[3] = { "1h", "24h", "7d" };
  char url[140]; snprintf(url, sizeof(url), "%s/v1/insights/overview?region=%s&window=%s", HOST, work.slug, W[ov_mode]);
  Body b = {}; sbuf[0] = 0;
  if (http_get(url, body_chunk, &b) != 200 || b.over) return false;
  const char* e = sbuf + b.len; const char* d = MSJson::get(sbuf, e, "data"); if (!d) return false;
  const char* st = MSJson::get(d, e, "stats"); if (!st) return false;
  o.packets = (int32_t)MSJson::getNum(st, e, "transmissions", 0); o.nodes = (int32_t)MSJson::getNum(st, e, "uniqueNodes", 0);
  const char* x = MSJson::get(st, e, "snr"); o.snr = x ? (float)MSJson::getNum(x, e, "mean", 0) : 0;
  x = MSJson::get(st, e, "rssi"); o.rssi = x ? (float)MSJson::getNum(x, e, "mean", 0) : 0;
  const char* pb = MSJson::get(d, e, "perBucket"); const char* rows = pb ? MSJson::get(pb, e, "rows") : nullptr;
  for (const char* r = rows ? MSJson::first(rows, e) : nullptr; r; r = MSJson::next(r, e)) {
    const char* c = MSJson::first(r, e); c = c ? MSJson::next(c, e) : nullptr; double v = 0;   // [at, packets, observations]
    if (!c || !MSJson::num(c, e, v)) continue;
    if (o.nper == 30) { memmove(o.per, o.per + 1, 29 * sizeof(o.per[0])); o.nper--; }
    o.per[o.nper++] = (uint32_t)v;
  }
  const char* hd = MSJson::get(d, e, "hopDistribution");
  for (const char* r = hd ? MSJson::first(hd, e) : nullptr; r; r = MSJson::next(r, e)) {
    const char* a = MSJson::first(r, e); const char* c = a ? MSJson::next(a, e) : nullptr; double h = 0, v = 0;
    if (c && MSJson::num(a, e, h) && MSJson::num(c, e, v)) o.hops[h > 8 ? 8 : h < 0 ? 0 : (int)h] += (uint32_t)v;
  }
  const char* tm = MSJson::get(d, e, "typeMix");
  for (const char* r = tm ? MSJson::first(tm, e) : nullptr; r && o.ntype < 8; r = MSJson::next(r, e)) {
    MSJson::getStr(r, e, "type", o.type[o.ntype].name, sizeof(o.type[0].name)); o.type[o.ntype].n = (uint32_t)MSJson::getNum(r, e, "packets", 0); o.ntype++;
  }
  o.at = rtc_clock.getCurrentTime(); o.state = 3;
  return true;
}
#endif

static void fetch_task(void*) {
  MSTlsWdt::begin();   // see MSTlsWdt.h
  bool gated = MSNetGate::take();   // one background HTTPS job at a time (internal RAM)
  bool ok = true;
  task_state[0] = 0;
  // the region list is also read when the radio's saved copy (MSRegions) is missing or a day old
  uint32_t t = rtc_clock.getCurrentTime();
  bool table_old = MSRegions::count() == 0 || (t > 1700000000 && t - MSRegions::savedAt() > 86400);
#ifdef MS_TDECK_UI
  if (fn_mode) ok = fetch_name(); else
#endif
  if (nf_mode) ok = fetch_facts();
#ifdef MS_TDECK_UI
  else if (ov_mode >= 0) ok = fetch_overview();
#endif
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
#ifdef MS_TDECK_UI
  if (task_done && fn_mode) {
    task_done = false; task_running = false; done_ms = now; fn_mode = false;
    if (fn_state == FIND_BUSY && !fn_want) fn_state = task_ok ? FIND_DONE : FIND_FAILED;
    Serial.printf("NETSTATS name search %s, %d\n", task_ok ? "done" : "failed", fn_n);
  }
#endif
  if (task_done && nf_mode) {
    task_done = false; task_running = false; done_ms = now; nf_mode = false;
    if (memcmp(nfw->pub, nf.pub, 32) == 0) { uint32_t sq = nf.seq; nf = *nfw; nf.seq = sq + 1; }
    Serial.printf("NETSTATS facts state=%u stack_free=%u\n", (unsigned) nf.state, (unsigned) task_hw);
  }
#ifdef MS_TDECK_UI
  if (task_done && ov_mode >= 0) {
    task_done = false; task_running = false; done_ms = now;
    if (task_ok) ovs[ov_mode] = ovs[3]; else if (ovs[ov_mode].state != 3) ovs[ov_mode].state = 5;
    Serial.printf("NETSTATS overview %d %s stack_free=%u\n", (int)ov_mode, task_ok ? "ok" : "failed", (unsigned)task_hw);
    ov_mode = -1;
  }
#endif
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
#ifdef MS_TDECK_UI
  if (fn_want && now - fn_since > 25000) { fn_want = false; fn_state = FIND_FAILED; }
#endif
  if (task_running) return;
  if (!MSWifi::connected()) {
    wifi_since = 0; if (!cur.fetched_at) snprintf(state, sizeof(state), "Waiting for Wi-Fi");
    if (nf_want && nf.state == 2) { nf.state = 1; nf.seq++; }
    return;
  }
#ifdef MS_TDECK_UI
  if (fn_want && !(done_ms && now - done_ms < 2500)) {   // somebody waits for it: before everything else
    if (!fn_hits) fn_hits = (NameHit*) heap_caps_calloc(10, sizeof(NameHit), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!sbuf) sbuf = (char*) heap_caps_malloc(SBUF, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!rbuf) rbuf = (char*) heap_caps_malloc(1024, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (fn_hits && sbuf && rbuf && !MSUplink::makeRoom(STACK + 1536) && MSUplink::roomComing()) return;
    fn_want = false;
    if (!fn_hits || !sbuf || !rbuf || !MSUplink::makeRoom(STACK + 1536)) { fn_state = FIND_FAILED; return; }
    strlcpy(fn_job, fn_name, sizeof(fn_job));
    fn_mode = true; task_running = true;
    MSUplink::jobStart();
    if (xTaskCreatePinnedToCore(fetch_task, "msnet", STACK, nullptr, 0, nullptr, 0) != pdPASS) { MSUplink::jobEnd(); task_running = false; fn_mode = false; fn_state = FIND_FAILED; }
    return;
  }
  if (fn_want) return;
#endif
  // the repeater on the screen goes before the hourly figures
  if (nf_want && !(done_ms && now - done_ms < 5000)) {
    if (!nfw) nfw = (NodeFacts*) heap_caps_calloc(1, sizeof(NodeFacts), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!sbuf) sbuf = (char*) heap_caps_malloc(SBUF, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!rbuf) rbuf = (char*) heap_caps_malloc(1024, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (nfw && sbuf && rbuf && !MSUplink::makeRoom(STACK + 1536) && MSUplink::roomComing()) return;   // RAM on its way: next pass
    if (!nfw || !sbuf || !rbuf || !MSUplink::makeRoom(STACK + 1536)) { nf_want = false; nf.state = 5; nf.seq++; return; }
    nf_want = false;
    *nfw = nf; nfw->state = 2;
    if (nf.state != 2) { nf.state = 2; nf.seq++; }
    nf_mode = true; task_running = true;
    MSUplink::jobStart();
    if (xTaskCreatePinnedToCore(fetch_task, "msnet", STACK, nullptr, 0, nullptr, 0) != pdPASS) {
      MSUplink::jobEnd(); task_running = false; nf_mode = false; nf.state = 5; nf.seq++;
    }
    return;
  }
#ifdef MS_TDECK_UI
  if (ov_want >= 0 && cur.slug[0] && !need_region && !(done_ms && now - done_ms < 5000)) {
    if (!sbuf) sbuf = (char*) heap_caps_malloc(SBUF, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!rbuf) rbuf = (char*) heap_caps_malloc(1024, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    bool room = sbuf && rbuf && wk && MSUplink::makeRoom(STACK + 1536);
    if (!room && sbuf && rbuf && wk && MSUplink::roomComing()) return;
    int w = ov_want; ov_want = -1;
    if (!room) { if (ovs[w].state != 3) ovs[w].state = 5; return; }
    work = cur; ov_mode = w; task_running = true;
    MSUplink::jobStart();
    if (xTaskCreatePinnedToCore(fetch_task, "msnet", STACK, nullptr, 0, nullptr, 0) != pdPASS) { MSUplink::jobEnd(); task_running = false; ov_mode = -1; if (ovs[w].state != 3) ovs[w].state = 5; }
    return;
  }
#endif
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
