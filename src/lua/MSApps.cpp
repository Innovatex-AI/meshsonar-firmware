// App platform: installed apps, built-in apps, the MeshSonar catalog, the web upload page, web requests and the console.
// See MSApps.h. The Lua state itself is in MSLuaHost.cpp, the screens in src/ui/MSUIApps.cpp.
#include "../net/MSNetGate.h"
#include "MSApps.h"
#include "MSLuaHost.h"
#include "MSJson.h"
#include "MSWifi.h"
#include "MSUI.h"
#include <WebServer.h>
#include <Preferences.h>
#include <esp_heap_caps.h>
#include <esp_http_client.h>
#include <mbedtls/sha256.h>
#include <lvgl.h>
#include <stdio.h>
#include <dirent.h>
#include <sys/stat.h>
extern "C" esp_err_t esp_crt_bundle_attach(void* conf);   // ESP-IDF certificate bundle (same as MSUplink)

namespace MSApps {

struct BuiltinApp { const char* id; const char* manifest; const char* main; };
#include "MSBuiltinApps.inc"

static const char* DEFAULT_CATALOG = "https://meshsonar.com/firmware/apps/catalog.json";
static const int MAX_APPS = 24, MAX_CAT = 16;
static const size_t MAIN_MAX = 32 * 1024, MANIFEST_MAX = 1024, CATALOG_MAX = 16 * 1024;

static Info* apps = nullptr; static int napps = 0;
static CatEntry* cat = nullptr; static int ncat = 0;
static CatState cat_state = CAT_IDLE;
static char* notes = nullptr;          // PSRAM: [0] catalog note, [128] install note, [256] last error, [512] catalog url
static inline char* cat_note() { return notes; }
static inline char* inst_note() { return notes + 128; }
static inline char* last_err() { return notes + 256; }
static inline char* cat_url() { return notes + 512; }
static char cur_id[11] = "";
static int installing_idx = -1;
static uint32_t seq = 1;
static bool started = false;
static lv_timer_t* timer = nullptr;

// set by the web task, handled in tick()
static volatile bool web_changed = false;
static char web_id[11] = "";

uint32_t changeSeq() { return seq; }
static void bump() { seq++; }

static bool good_id(const char* s) {
  size_t n = strlen(s);
  if (n < 1 || n > 10) return false;
  for (size_t i = 0; i < n; i++) { char c = s[i]; if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) return false; }
  return true;
}

// ------------------------------------------------------------------ files
static char* read_file(const char* path, size_t max, size_t& n) {
  n = 0;
  FILE* f = fopen(path, "rb");
  if (!f) return nullptr;
  fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
  if (sz < 0 || (size_t)sz > max) { fclose(f); return nullptr; }
  char* b = (char*) heap_caps_malloc(sz + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!b) { fclose(f); return nullptr; }
  n = fread(b, 1, sz, f);
  fclose(f);
  b[n] = 0;
  return b;
}

static bool write_file(const char* path, const char* data, size_t n) {
  FILE* f = fopen(path, "wb");
  if (!f) return false;
  size_t w = fwrite(data, 1, n, f);
  bool ok = fclose(f) == 0 && w == n;
  if (!ok) ::remove(path);
  return ok;
}

// writes main.lua through a temporary name so a failed write keeps the old version
static bool write_main(const char* id, const char* data, size_t n) {
  char tmp[48], dst[48];
  snprintf(tmp, sizeof(tmp), "/spiffs/apps/%s/main.tmp", id);
  snprintf(dst, sizeof(dst), "/spiffs/apps/%s/main.lua", id);
  if (!write_file(tmp, data, n)) return false;
  ::remove(dst);
  return rename(tmp, dst) == 0;
}

static void json_esc(char* out, size_t cap, const char* s) {
  size_t o = 0;
  for (; *s && o + 7 < cap; s++) {
    unsigned char c = (unsigned char)*s;
    if (c == '"' || c == '\\') { out[o++] = '\\'; out[o++] = c; }
    else if (c < 0x20) { o += snprintf(out + o, cap - o, "\\u%04x", c); }
    else out[o++] = c;
  }
  out[o] = 0;
}

static bool write_manifest(const char* id, const char* name, const char* version, const char* icon, const char* desc, bool http, int mem_kb, const char* src) {
  char en[64], ev[32], ei[16], ed[160], js[512];
  json_esc(en, sizeof(en), name); json_esc(ev, sizeof(ev), version); json_esc(ei, sizeof(ei), icon); json_esc(ed, sizeof(ed), desc);
  int n = snprintf(js, sizeof(js), "{\"name\":\"%s\",\"version\":\"%s\",\"icon\":\"%s\",\"description\":\"%s\",\"permissions\":{\"http\":%s},\"memory_kb\":%d,\"src\":\"%s\"}\n",
                   en, ev, ei, ed, http ? "true" : "false", mem_kb, src);
  char path[48]; snprintf(path, sizeof(path), "/spiffs/apps/%s/app.json", id);
  return write_file(path, js, n);
}

static void parse_manifest(const char* js, size_t n, Info& o) {
  const char* e = js + n;
  MSJson::getStr(js, e, "name", o.name, sizeof(o.name));
  if (!o.name[0]) strlcpy(o.name, o.id, sizeof(o.name));
  MSJson::getStr(js, e, "version", o.version, sizeof(o.version));
  if (!MSJson::getStr(js, e, "icon", o.icon, sizeof(o.icon))) { o.icon[0] = toupper(o.id[0]); o.icon[1] = 0; }
  MSJson::getStr(js, e, "description", o.desc, sizeof(o.desc));
  if (!MSJson::getStr(js, e, "src", o.src, sizeof(o.src))) strlcpy(o.src, "upload", sizeof(o.src));
  int mem = (int) MSJson::getNum(js, e, "memory_kb", 64);
  o.mem_kb = mem < 16 ? 16 : mem > 96 ? 96 : mem;
  const char* perm = MSJson::get(js, e, "permissions");
  o.http = perm ? MSJson::getBool(perm, e, "http", false) : false;
}

// ------------------------------------------------------------------ list
void rescan() {
  if (!apps) return;
  napps = 0;
  DIR* d = opendir("/spiffs");
  if (!d) return;
  struct dirent* ent;
  char ids[MAX_APPS][11]; int nid = 0;
  while ((ent = readdir(d)) && nid < MAX_APPS) {
    const char* nm = ent->d_name; if (*nm == '/') nm++;
    if (strncmp(nm, "apps/", 5)) continue;
    const char* id = nm + 5;
    const char* sl = strchr(id, '/');
    if (!sl || strcmp(sl, "/app.json") || sl - id > 10) continue;
    memcpy(ids[nid], id, sl - id); ids[nid][sl - id] = 0;
    if (good_id(ids[nid])) nid++;
  }
  closedir(d);
  for (int i = 0; i < nid; i++) {
    char path[48]; snprintf(path, sizeof(path), "/spiffs/apps/%s/app.json", ids[i]);
    size_t n; char* js = read_file(path, MANIFEST_MAX, n);
    if (!js) continue;
    Info& o = apps[napps];
    memset(&o, 0, sizeof(o));
    strlcpy(o.id, ids[i], sizeof(o.id));
    parse_manifest(js, n, o);
    heap_caps_free(js);
    snprintf(path, sizeof(path), "/spiffs/apps/%s/main.lua", ids[i]);
    struct stat st;
    if (stat(path, &st) != 0) continue;   // no code: not listed
    o.size = st.st_size;
    napps++;
  }
  // built-ins first, then by name
  for (int i = 1; i < napps; i++)
    for (int j = i; j > 0; j--) {
      Info& a = apps[j - 1]; Info& b = apps[j];
      bool ab = !strcmp(a.src, "builtin"), bb = !strcmp(b.src, "builtin");
      if ((ab == bb && strcasecmp(a.name, b.name) > 0) || (!ab && bb)) { Info t = a; a = b; b = t; } else break;
    }
  bump();
}

int count() { return napps; }
const Info* info(int i) { return i >= 0 && i < napps ? &apps[i] : nullptr; }
const Info* find(const char* id) { for (int i = 0; i < napps; i++) if (!strcmp(apps[i].id, id)) return &apps[i]; return nullptr; }

static void install_builtins() {
  int n = sizeof(BUILTIN_APPS) / sizeof(BUILTIN_APPS[0]);
  for (int i = 0; i < n; i++) {
    const BuiltinApp& b = BUILTIN_APPS[i];
    char path[48]; snprintf(path, sizeof(path), "/spiffs/apps/%s/app.json", b.id);
    size_t len; char* js = read_file(path, MANIFEST_MAX, len);
    const char* be = b.manifest + strlen(b.manifest);
    char want_ver[12]; MSJson::getStr(b.manifest, be, "version", want_ver, sizeof(want_ver));
    bool need = true;
    if (js) {
      char src[9], ver[12];
      MSJson::getStr(js, js + len, "src", src, sizeof(src));
      MSJson::getStr(js, js + len, "version", ver, sizeof(ver));
      snprintf(path, sizeof(path), "/spiffs/apps/%s/main.lua", b.id);
      struct stat st;
      bool has_main = stat(path, &st) == 0;
      // keep a catalog or uploaded copy the user installed over it; refresh our own copy when the firmware has a new one
      need = !has_main || (!strcmp(src, "builtin") && strcmp(ver, want_ver) != 0);
      heap_caps_free(js);
    }
    if (!need) continue;
    bool ok = write_main(b.id, b.main, strlen(b.main));
    snprintf(path, sizeof(path), "/spiffs/apps/%s/app.json", b.id);
    ok = ok && write_file(path, b.manifest, strlen(b.manifest));
    Serial.printf("APPS built-in %s %s %s\n", b.id, want_ver, ok ? "installed" : "FAILED (flash full?)");
  }
}

static void tick_cb(lv_timer_t* t) { (void)t; tick(); }

void begin() {
  if (started) return;
  started = true;
  apps = (Info*) heap_caps_calloc(MAX_APPS, sizeof(Info), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  cat = (CatEntry*) heap_caps_calloc(MAX_CAT, sizeof(CatEntry), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  notes = (char*) heap_caps_calloc(1, 768, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!apps || !cat || !notes) { Serial.println("APPS no memory"); started = false; return; }
  Preferences p;
  if (p.begin("msapps", true)) { p.getString("cat", cat_url(), 250); p.end(); }
  install_builtins();
  rescan();
  timer = lv_timer_create(tick_cb, 50, nullptr);
  Serial.printf("APPS %d installed\n", napps);
}

bool remove(const char* id) {
  if (!good_id(id)) return false;
  if (!strcmp(cur_id, id) && Host::loaded()) stop();
  char pre[24]; int pl = snprintf(pre, sizeof(pre), "apps/%s/", id);
  char names[24][32]; int n = 0;
  DIR* d = opendir("/spiffs");
  if (!d) return false;
  struct dirent* e;
  while ((e = readdir(d)) && n < 24) { const char* nm = e->d_name; if (*nm == '/') nm++; if (!strncmp(nm, pre, pl)) strlcpy(names[n++], nm, 32); }
  closedir(d);
  for (int i = 0; i < n; i++) { char path[48]; snprintf(path, sizeof(path), "/spiffs/%s", names[i]); ::remove(path); }
  rescan();
  return n > 0;
}

// ------------------------------------------------------------------ running
bool run(const char* id) {
  if (!started) begin();
  const Info* in = find(id);
  if (!in) { snprintf(last_err(), 128, "No app called \"%s\" is installed.", id); return false; }
  if (Host::busy()) return false;
  Host::unload();
  last_err()[0] = 0;
  strlcpy(cur_id, id, sizeof(cur_id));
  char path[48]; snprintf(path, sizeof(path), "/spiffs/apps/%s/main.lua", id);
  size_t n; char* src = read_file(path, MAIN_MAX, n);
  if (!src) { snprintf(last_err(), 128, "Could not read the app's code (missing or over 32 KB)."); bump(); MSUI::app_ui_state(); return false; }
  char err[200];
  bool ok = Host::start(id, src, n, (size_t)in->mem_kb * 1024, in->http, err, sizeof(err));
  heap_caps_free(src);
  if (!ok) strlcpy(last_err(), err, 256);
  bump();
  MSUI::app_ui_state();
  return ok && Host::loaded() && !Host::failed();
}

void stop() {
  if (Host::busy()) { Host::requestStop(); return; }
  Host::unload();
  cur_id[0] = 0;
  bump();
  MSUI::app_ui_state();
}

bool running() { return Host::loaded() && !Host::failed(); }
const Info* current() { return cur_id[0] ? find(cur_id) : nullptr; }
bool failed() { return cur_id[0] && Host::failed(); }
const char* errorText() { return Host::failed() && Host::error()[0] ? Host::error() : (notes ? last_err() : ""); }
const char* homeLine() { return running() ? Host::homeLine() : ""; }
int logLines() { return Host::logCount(); }
const char* logLine(int i) { return Host::logAt(i); }

void mem(Mem& m) {
  m.cap = Host::cap(); m.used = Host::used(); m.peak = Host::peak();
  m.free_now = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
  m.calls = Host::calls(); m.slow_ms = Host::slowestMs();
  m.stack_free = uxTaskGetStackHighWaterMark(nullptr);
  m.lua_stack_min = Host::stackMin();
}

// ------------------------------------------------------------------ web requests
namespace Net {
struct Req {
  volatile int state;          // 0 idle, 1 running, 2 done
  int tag; volatile bool cancelled;
  char url[200];
  size_t max, len; bool too_big;
  char* body;
  int status;
  char err[80];
};
static Req* R = nullptr;
static const uint32_t TASK_STACK = 4608;          // as MeshSonar's MQTT client task, which also runs TLS
static const size_t MIN_INTERNAL = 9 * 1024;      // keep Wi-Fi and Bluetooth alive
static const size_t MIN_PSRAM_BLOCK = 48 * 1024;  // TLS record buffers and certificate parsing (mbedtls is in PSRAM)

static esp_err_t on_evt(esp_http_client_event_t* e) {
  if (e->event_id != HTTP_EVENT_ON_DATA || R->cancelled) return ESP_OK;
  int st = esp_http_client_get_status_code(e->client);
  if (st >= 300 && st < 400) return ESP_OK;        // a redirect's own body
  if (R->len + e->data_len > R->max) { R->too_big = true; return ESP_OK; }
  memcpy(R->body + R->len, e->data, e->data_len);
  R->len += e->data_len;
  return ESP_OK;
}

static void task(void*) {
  bool gated = MSNetGate::take();   // one background HTTPS job at a time (internal RAM)
  esp_http_client_config_t c = {};
  c.url = R->url;
  c.event_handler = on_evt;
  c.timeout_ms = 10000;
  c.buffer_size = 1024;
  c.buffer_size_tx = 512;
  c.max_redirection_count = 4;
  c.user_agent = "MeshSonar-Firmware/" MS_FW_VERSION;
  if (!strncmp(R->url, "https://", 8)) c.crt_bundle_attach = esp_crt_bundle_attach;
  esp_http_client_handle_t h = esp_http_client_init(&c);
  esp_err_t r = h ? esp_http_client_perform(h) : ESP_FAIL;
  R->status = h ? esp_http_client_get_status_code(h) : 0;
  if (h) esp_http_client_cleanup(h);
  if (r != ESP_OK) snprintf(R->err, sizeof(R->err), "Could not reach the server (%s)", esp_err_to_name(r));
  else if (R->too_big) snprintf(R->err, sizeof(R->err), "The reply is larger than %u KB", (unsigned)(R->max / 1024));
  R->body[R->len] = 0;
  __sync_synchronize();   // everything above is visible before the UI task sees state 2
  R->state = 2;
  if (gated) MSNetGate::give();
  vTaskDelete(nullptr);
}

bool busy() { return R && R->state != 0; }

bool start(const char* url, size_t max_bytes, int tag, char* err, size_t errcap) {
  if (!R) R = (Req*) heap_caps_calloc(1, sizeof(Req), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!R) { snprintf(err, errcap, "Not enough memory"); return false; }
  if (R->state != 0) { snprintf(err, errcap, "Another web request is running"); return false; }
  if (!MSWifi::connected()) { snprintf(err, errcap, "Wi-Fi is not connected"); return false; }
  if (strlen(url) >= sizeof(R->url)) { snprintf(err, errcap, "Address too long"); return false; }
  size_t in_free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL), ps_big = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM);
  if (in_free < MIN_INTERNAL + TASK_STACK || ps_big < MIN_PSRAM_BLOCK + max_bytes) {
    snprintf(err, errcap, "Not enough free memory for a web request now (%u KB RAM, %u KB PSRAM)", (unsigned)(in_free / 1024), (unsigned)(ps_big / 1024));
    return false;
  }
  R->body = (char*) heap_caps_malloc(max_bytes + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!R->body) { snprintf(err, errcap, "Not enough memory"); return false; }
  strlcpy(R->url, url, sizeof(R->url));
  R->max = max_bytes; R->len = 0; R->too_big = false; R->status = 0; R->err[0] = 0;
  R->tag = tag; R->cancelled = false;
  R->state = 1;
  // Priority 0 (the idle task's): the TLS handshake is seconds of crypto at 80 MHz, and at any higher priority it
  // starves core 0's idle task, which the task watchdog watches (5 s, then reset). At 0 they share the core.
  if (xTaskCreatePinnedToCore(task, "msappweb", TASK_STACK, nullptr, tskIDLE_PRIORITY, nullptr, 0) != pdPASS) {
    R->state = 0; heap_caps_free(R->body); R->body = nullptr;
    snprintf(err, errcap, "Not enough memory to start the request");
    return false;
  }
  return true;
}

void cancel(int tag) { if (R && R->state == 1 && R->tag == tag) R->cancelled = true; }

bool take(int& tag, int& status, char*& body, size_t& len, char* err, size_t errcap) {
  if (!R || R->state != 2) return false;
  __sync_synchronize();
  tag = R->cancelled ? NONE : R->tag;
  status = R->status; body = R->body; len = R->len;
  strlcpy(err, R->err, errcap);
  if (R->too_big || R->err[0]) { len = 0; }
  R->body = nullptr;
  R->state = 0;
  return true;
}
}  // namespace Net

// ------------------------------------------------------------------ catalog
const char* catalogUrl() { return notes && cat_url()[0] ? cat_url() : DEFAULT_CATALOG; }
void setCatalogUrl(const char* url) {
  if (!notes) return;
  strlcpy(cat_url(), url ? url : "", 250);
  Preferences p;
  if (p.begin("msapps", false)) { p.putString("cat", cat_url()); p.end(); }
  ncat = 0; cat_state = CAT_IDLE; bump();
}
CatState catalogState() { return cat_state; }
const char* catalogNote() { return notes ? cat_note() : ""; }
int catalogCount() { return ncat; }
const CatEntry* catalogEntry(int i) { return i >= 0 && i < ncat ? &cat[i] : nullptr; }
bool installing() { return installing_idx >= 0; }
const char* installNote() { return notes ? inst_note() : ""; }

void catalogFetch() {
  if (!started) begin();
  if (!notes) return;
  char err[80];
  if (!Net::start(catalogUrl(), CATALOG_MAX, Net::CATALOG, err, sizeof(err))) {
    cat_state = CAT_ERROR; snprintf(cat_note(), 128, "%s", err); bump(); return;
  }
  cat_state = CAT_LOADING; snprintf(cat_note(), 128, "Loading the app catalog..."); bump();
}

static void parse_catalog(const char* js, size_t n) {
  const char* e = js + n;
  ncat = 0;
  const char* arr = MSJson::get(js, e, "apps");
  for (const char* it = arr ? MSJson::first(arr, e) : nullptr; it && ncat < MAX_CAT; it = MSJson::next(it, e)) {
    CatEntry& c = cat[ncat];
    memset(&c, 0, sizeof(c));
    MSJson::getStr(it, e, "id", c.id, sizeof(c.id));
    MSJson::getStr(it, e, "url", c.url, sizeof(c.url));
    MSJson::getStr(it, e, "sha256", c.sha256, sizeof(c.sha256));
    if (!good_id(c.id) || !c.url[0] || strlen(c.sha256) != 64) continue;
    for (char* p = c.sha256; *p; p++) *p = tolower(*p);
    MSJson::getStr(it, e, "name", c.name, sizeof(c.name));
    if (!c.name[0]) strlcpy(c.name, c.id, sizeof(c.name));
    MSJson::getStr(it, e, "version", c.version, sizeof(c.version));
    if (!MSJson::getStr(it, e, "icon", c.icon, sizeof(c.icon))) { c.icon[0] = toupper(c.id[0]); c.icon[1] = 0; }
    MSJson::getStr(it, e, "description", c.desc, sizeof(c.desc));
    c.size = (uint32_t) MSJson::getNum(it, e, "size", 0);
    int mem = (int) MSJson::getNum(it, e, "memory_kb", 64);
    c.mem_kb = mem < 16 ? 16 : mem > 96 ? 96 : mem;
    const char* perm = MSJson::get(it, e, "permissions");
    c.http = perm ? MSJson::getBool(perm, e, "http", false) : false;
    if (c.size > MAIN_MAX) continue;
    ncat++;
  }
}

static void resolve(const char* url, char* out, size_t cap) {
  if (!strncmp(url, "http://", 7) || !strncmp(url, "https://", 8)) { strlcpy(out, url, cap); return; }
  const char* base = catalogUrl();
  const char* sl = strrchr(base, '/');
  size_t bl = sl ? (size_t)(sl - base + 1) : strlen(base);
  if (bl >= cap) bl = cap - 1;
  memcpy(out, base, bl); out[bl] = 0;
  strlcat(out, url[0] == '/' ? url + 1 : url, cap);
}

bool installFromCatalog(int i) {
  const CatEntry* c = catalogEntry(i);
  if (!c || installing_idx >= 0) return false;
  char url[200]; resolve(c->url, url, sizeof(url));
  char err[80];
  if (!Net::start(url, MAIN_MAX, Net::INSTALL, err, sizeof(err))) { snprintf(inst_note(), 128, "%s", err); bump(); return false; }
  installing_idx = i;
  snprintf(inst_note(), 128, "Downloading %s...", c->name);
  bump();
  return true;
}

static void hex32(const uint8_t* h, char* out) { for (int i = 0; i < 32; i++) sprintf(out + 2 * i, "%02x", h[i]); out[64] = 0; }

static void finish_install(int status, char* body, size_t len, const char* err) {
  int i = installing_idx; installing_idx = -1;
  const CatEntry* c = catalogEntry(i);
  if (!c) return;
  if (err[0]) { snprintf(inst_note(), 128, "%s: %s", c->name, err); return; }
  if (status != 200) { snprintf(inst_note(), 128, "%s: the server answered %d", c->name, status); return; }
  if (c->size && len != c->size) { snprintf(inst_note(), 128, "%s: wrong size (%u bytes, expected %u)", c->name, (unsigned)len, (unsigned)c->size); return; }
  uint8_t h[32]; char hx[65];
  mbedtls_sha256_ret((const unsigned char*)body, len, h, 0);
  hex32(h, hx);
  if (strcmp(hx, c->sha256)) { snprintf(inst_note(), 128, "%s: checksum does not match the catalog; not installed", c->name); return; }
  bool was_running = !strcmp(cur_id, c->id) && Host::loaded();
  if (was_running) stop();
  bool ok = write_main(c->id, body, len) && write_manifest(c->id, c->name, c->version, c->icon, c->desc, c->http, c->mem_kb, "catalog");
  snprintf(inst_note(), 128, ok ? "%s %s installed" : "%s: could not save (flash full?)", c->name, c->version);
  Serial.printf("APPS catalog install %s %s: %s\n", c->id, c->version, ok ? "ok" : "failed");
  rescan();
  if (ok && was_running) run(c->id);
}

// ------------------------------------------------------------------ tick
void tick() {
  int tag, status; char* body; size_t len; char err[80];
  if (Net::take(tag, status, body, len, err, sizeof(err))) {
    if (tag == Net::APP) { Host::httpDone(status, body, len, err); body = nullptr; }
    else if (tag == Net::CATALOG) {
      if (err[0]) { cat_state = CAT_ERROR; snprintf(cat_note(), 128, "%s", err); }
      else if (status != 200) { cat_state = CAT_ERROR; snprintf(cat_note(), 128, "The catalog server answered %d", status); }
      else {
        parse_catalog(body, len);
        cat_state = CAT_OK;
        snprintf(cat_note(), 128, ncat ? "%d app%s in the MeshSonar catalog" : "The catalog has no apps for this radio yet", ncat, ncat == 1 ? "" : "s");
      }
      bump();
    } else if (tag == Net::INSTALL) { finish_install(status, body, len, err); bump(); }
    else if (installing_idx >= 0 && tag == Net::NONE) { installing_idx = -1; }
    if (body) heap_caps_free(body);
  }
  if (web_changed) {
    web_changed = false;
    char id[11]; strlcpy(id, web_id, sizeof(id));
    bool was = !strcmp(cur_id, id) && Host::loaded();
    rescan();
    const Info* in = find(id);
    if (in) MSUI::app_toast("App uploaded", in->name);
    if (was) run(id);
  }
  bool had = Host::loaded();
  Host::tick();
  if (had && !Host::loaded()) { if (!Host::failed()) cur_id[0] = 0; bump(); }
  MSUI::app_ui_tick();
}

// ------------------------------------------------------------------ web upload page (MSWeb's server, own task)
static WebServer* web = nullptr;
static FILE* up_f = nullptr;
static size_t up_len = 0;
static bool up_reject = false;
static char up_msg[96];

static const char PAGE[] PROGMEM = R"HTML(<!doctype html><html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1"><title>MeshSonar radio: apps</title>
<style>
body{margin:0;background:#0A1620;color:#E8F1F4;font:15px/1.45 system-ui,-apple-system,Segoe UI,sans-serif}
main{max-width:560px;margin:0 auto;padding:24px 18px}h1{font-size:22px;margin:0 0 4px}a{color:#3EE0CF}
.muted{color:#9FB6C2}.card{background:#0F1E2A;border:1px solid #263E4E;border-radius:10px;padding:16px;margin:16px 0}
label{display:block;margin:10px 0 4px;color:#9FB6C2}input{font:inherit;color:#E8F1F4;background:#152836;border:1px solid #5D7A8A;border-radius:8px;padding:9px;width:100%;box-sizing:border-box}
input[type=checkbox]{width:auto}button{font:inherit;font-weight:600;margin-top:14px;background:#3EE0CF;color:#00201C;border:0;border-radius:8px;padding:10px 18px;cursor:pointer}
li{margin:4px 0}#msg{margin-top:10px}
</style></head><body><main>
<h1>Apps on this radio</h1><div class="muted"><a href="/">Back to the radio page</a> &middot; API: docs/LUA-APPS.md in the firmware repo</div>
<div class="card"><b>Installed</b><ul id="list"><li class="muted">Loading...</li></ul></div>
<div class="card"><b>Upload an app</b>
<p class="muted">Choose the app's <code>main.lua</code> (32 KB at most). If you have its <code>app.json</code>, choose it too and the fields fill in. Uploading an app with the same ID replaces it.</p>
<label for="code">Code shown on the radio's screen</label><input id="code" inputmode="numeric" maxlength="6" autocomplete="off">
<label for="main">main.lua</label><input id="main" type="file" accept=".lua">
<label for="man">app.json (optional)</label><input id="man" type="file" accept=".json">
<label for="id">App ID (a-z, 0-9, _; up to 10)</label><input id="id" maxlength="10">
<label for="name">Name</label><input id="name" maxlength="23">
<label for="icon">Icon text (1-3 characters)</label><input id="icon" maxlength="3">
<label for="ver">Version</label><input id="ver" maxlength="11" value="1.0.0">
<label for="desc">Description</label><input id="desc" maxlength="63">
<label for="mem">Memory (KB, 16-96)</label><input id="mem" inputmode="numeric" value="64">
<label><input id="http" type="checkbox"> Allow web requests (http.get)</label>
<button id="go">Upload</button><div id="msg"></div></div>
</main><script>
function $(i){return document.getElementById(i)}
function load(){fetch('/apps/list').then(r=>r.json()).then(a=>{$('list').innerHTML=a.length?a.map(x=>'<li><b>'+x.name.replace(/</g,'&lt;')+'</b> '+x.version+' <span class="muted">('+x.id+', '+x.src+', '+x.size+' bytes)</span></li>').join(''):'<li class="muted">None</li>'}).catch(()=>{$('list').innerHTML='<li class="muted">Could not load the list</li>'})}
load();
$('man').onchange=function(){var f=this.files[0];if(!f)return;f.text().then(t=>{try{var j=JSON.parse(t);if(j.id)$('id').value=j.id;if(j.name)$('name').value=j.name;if(j.icon)$('icon').value=j.icon;if(j.version)$('ver').value=j.version;if(j.description)$('desc').value=j.description;if(j.memory_kb)$('mem').value=j.memory_kb;$('http').checked=!!(j.permissions&&j.permissions.http)}catch(e){$('msg').textContent='That app.json is not valid JSON.'}})};
$('main').onchange=function(){var f=this.files[0];if(f&&!$('id').value){var p=f.name.replace(/\.lua$/,'');if(p!='main')$('id').value=p.toLowerCase().replace(/[^a-z0-9_]/g,'').slice(0,10)}};
$('go').onclick=function(){
 var f=$('main').files[0],m=$('msg');if(!f){m.textContent='Choose main.lua first.';return}
 if(!/^[a-z0-9_]{1,10}$/.test($('id').value)){m.textContent='The app ID must be 1-10 characters a-z, 0-9 or _.';return}
 var q='code='+encodeURIComponent($('code').value.trim())+'&id='+encodeURIComponent($('id').value)+'&name='+encodeURIComponent($('name').value||$('id').value)+'&icon='+encodeURIComponent($('icon').value)+'&version='+encodeURIComponent($('ver').value)+'&desc='+encodeURIComponent($('desc').value)+'&mem='+encodeURIComponent($('mem').value)+'&http='+($('http').checked?1:0)+'&size='+f.size;
 var fd=new FormData();fd.append('main',f,'main.lua');m.textContent='Uploading...';
 fetch('/apps/upload?'+q,{method:'POST',body:fd}).then(r=>r.text()).then(t=>{m.textContent=t;load()}).catch(()=>{m.textContent='Upload failed: connection lost.'})};
</script></body></html>)HTML";

static void h_page() { web->send_P(200, "text/html; charset=utf-8", PAGE); }

static void h_list() {
  String s = "[";
  for (int i = 0; i < napps; i++) {
    char en[64], ev[32], buf[200];
    json_esc(en, sizeof(en), apps[i].name); json_esc(ev, sizeof(ev), apps[i].version);
    snprintf(buf, sizeof(buf), "%s{\"id\":\"%s\",\"name\":\"%s\",\"version\":\"%s\",\"src\":\"%s\",\"size\":%u,\"http\":%s}", i ? "," : "",
             apps[i].id, en, ev, apps[i].src, (unsigned)apps[i].size, apps[i].http ? "true" : "false");
    s += buf;
  }
  s += "]";
  web->send(200, "application/json", s);
}

static void h_done() {
  if (up_reject) { web->send(strstr(up_msg, "code") ? 403 : 400, "text/plain", up_msg); return; }
  web->send(200, "text/plain", up_msg[0] ? up_msg : "Nothing was uploaded.");
}

static void h_upload() {
  HTTPUpload& up = web->upload();
  if (up.status == UPLOAD_FILE_START) {
    up_len = 0; up_reject = false; up_msg[0] = 0;
    if (up_f) { fclose(up_f); up_f = nullptr; }
    String id = web->arg("id");
    if (web->arg("code") != String(MSWeb::code()) && !MSWeb::authorized(*web) /* approved browser or paired app */) { up_reject = true; snprintf(up_msg, sizeof(up_msg), "Wrong code. Use the code shown on the radio's screen."); return; }
    if (!good_id(id.c_str())) { up_reject = true; snprintf(up_msg, sizeof(up_msg), "The app ID must be 1-10 characters a-z, 0-9 or _."); return; }
    if (web->arg("size").toInt() > (long)MAIN_MAX) { up_reject = true; snprintf(up_msg, sizeof(up_msg), "main.lua is larger than 32 KB."); return; }
    char path[48]; snprintf(path, sizeof(path), "/spiffs/apps/%s/main.tmp", id.c_str());
    up_f = fopen(path, "wb");
    if (!up_f) { up_reject = true; snprintf(up_msg, sizeof(up_msg), "Could not write to the radio's flash."); }
  } else if (up.status == UPLOAD_FILE_WRITE) {
    if (up_reject || !up_f) return;
    if (up_len + up.currentSize > MAIN_MAX) { up_reject = true; snprintf(up_msg, sizeof(up_msg), "main.lua is larger than 32 KB."); fclose(up_f); up_f = nullptr; return; }
    if (fwrite(up.buf, 1, up.currentSize, up_f) != up.currentSize) { up_reject = true; snprintf(up_msg, sizeof(up_msg), "Flash is full."); fclose(up_f); up_f = nullptr; return; }
    up_len += up.currentSize;
  } else if (up.status == UPLOAD_FILE_END) {
    if (up_reject || !up_f) return;
    fclose(up_f); up_f = nullptr;
    String id = web->arg("id");
    char tmp[48], dst[48];
    snprintf(tmp, sizeof(tmp), "/spiffs/apps/%s/main.tmp", id.c_str());
    snprintf(dst, sizeof(dst), "/spiffs/apps/%s/main.lua", id.c_str());
    if (up_len == 0) { ::remove(tmp); up_reject = true; snprintf(up_msg, sizeof(up_msg), "main.lua is empty."); return; }
    ::remove(dst);
    int mem = web->arg("mem").toInt(); if (mem < 16) mem = 64; if (mem > 96) mem = 96;
    String name = web->arg("name"), ver = web->arg("version"), icon = web->arg("icon"), desc = web->arg("desc");
    bool ok = rename(tmp, dst) == 0 &&
              write_manifest(id.c_str(), name.length() ? name.c_str() : id.c_str(), ver.length() ? ver.c_str() : "1.0.0", icon.c_str(), desc.c_str(), web->arg("http") == "1", mem, "upload");
    snprintf(up_msg, sizeof(up_msg), ok ? "Done: %s installed (%u bytes). Find it in Tools > Apps." : "Could not save %s (flash full?).", id.c_str(), (unsigned)up_len);
    Serial.printf("WEB app %s uploaded %u bytes\n", id.c_str(), (unsigned)up_len);
    if (ok) { strlcpy(web_id, id.c_str(), sizeof(web_id)); web_changed = true; }
  } else if (up.status == UPLOAD_FILE_ABORTED) {
    if (up_f) { fclose(up_f); up_f = nullptr; }
    up_reject = true; snprintf(up_msg, sizeof(up_msg), "Upload stopped. Try again.");
  }
}

void registerRoutes(WebServer& server) {
  web = &server;
  server.on("/apps", HTTP_GET, h_page);
  server.on("/apps/list", HTTP_GET, h_list);
  server.on("/apps/upload", HTTP_POST, h_done, h_upload);
}

// ------------------------------------------------------------------ console
void console(const char* arg) {
  if (!started) begin();
  char cmd[16] = ""; const char* rest = "";
  if (arg) {
    size_t i = 0; while (arg[i] && arg[i] != ' ' && i < sizeof(cmd) - 1) { cmd[i] = arg[i]; i++; }
    cmd[i] = 0; rest = arg + i; while (*rest == ' ') rest++;
  }
  if (!cmd[0] || !strcmp(cmd, "list")) {
    Serial.printf("APPS %d installed%s%s\n", napps, running() ? ", running: " : "", running() ? cur_id : "");
    for (int i = 0; i < napps; i++) Serial.printf("  %-10s %-22s %-8s %-8s %5u B  mem %u KB%s\n", apps[i].id, apps[i].name, apps[i].version, apps[i].src,
                                                  (unsigned)apps[i].size, apps[i].mem_kb, apps[i].http ? "  http" : "");
  } else if (!strcmp(cmd, "run")) {
    bool ok = run(rest);
    if (ok) { Mem m; mem(m); Serial.printf("OK app %s running: %u of %u bytes used\n", rest, (unsigned)m.used, (unsigned)m.cap); }
    else Serial.printf("ERR app %s: %s\n", rest, errorText());
    if (find(rest)) MSUI::showPage(MSUI::P_APP);
  } else if (!strcmp(cmd, "stop")) {
    stop(); Serial.println("OK app stopped");
  } else if (!strcmp(cmd, "mem")) {
    Mem m; mem(m);
    if (Host::loaded()) Serial.printf("APPMEM %s used=%u peak=%u cap=%u calls=%lu slowest=%lums stack_free=%u lua_stack_min=%u psram_free=%u\n", cur_id, (unsigned)m.used, (unsigned)m.peak, (unsigned)m.cap,
                                      (unsigned long)m.calls, (unsigned long)m.slow_ms, (unsigned)m.stack_free, (unsigned)m.lua_stack_min, (unsigned)m.free_now);
    else Serial.printf("APPMEM no app running%s%s stack_free=%u psram_free=%u\n", failed() ? ", last error: " : "", failed() ? errorText() : "", (unsigned)m.stack_free, (unsigned)m.free_now);
  } else if (!strcmp(cmd, "log")) {
    for (int i = 0; i < logLines(); i++) Serial.printf("  %s\n", logLine(i));
    Serial.printf("APPLOG %d lines\n", logLines());
  } else if (!strcmp(cmd, "error")) {
    Serial.printf("APPERR %s\n", errorText());
  } else if (!strcmp(cmd, "catalog")) {
    if (*rest) setCatalogUrl(strcmp(rest, "default") ? rest : "");
    if (cat_state == CAT_OK && !*rest) {
      for (int i = 0; i < ncat; i++) Serial.printf("  %-10s %-22s %-8s %5u B %s\n", cat[i].id, cat[i].name, cat[i].version, (unsigned)cat[i].size, cat[i].sha256);
      Serial.printf("CATALOG %d apps from %s\n", ncat, catalogUrl());
    } else {
      catalogFetch();
      Serial.printf("CATALOG %s: %s (run `app catalog` again for the list)\n", catalogUrl(), catalogNote());
    }
  } else if (!strcmp(cmd, "install")) {
    int idx = -1;
    for (int i = 0; i < ncat; i++) if (!strcmp(cat[i].id, rest)) idx = i;
    if (idx < 0) Serial.println("ERR not in the loaded catalog (run `app catalog` first)");
    else Serial.println(installFromCatalog(idx) ? "OK downloading (see `app note`)" : installNote());
  } else if (!strcmp(cmd, "note")) {
    Serial.printf("APPNOTE catalog: %s | install: %s\n", catalogNote(), installNote());
  } else if (!strcmp(cmd, "remove")) {
    Serial.println(remove(rest) ? "OK removed" : "ERR no such app");
  } else {
    Serial.println("ERR app list | run <id> | stop | mem | log | error | catalog [url|default] | install <id> | note | remove <id>");
  }
}

}  // namespace MSApps
