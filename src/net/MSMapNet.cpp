#include "MSNetGate.h"
#include "MSTlsWdt.h"
#include "MSMapNet.h"
#include "MSWifi.h"
#include "MSMvt.h"
#include "MSUplink.h"
#include <target.h>
#include <SPIFFS.h>
#include <Preferences.h>
#include <esp_heap_caps.h>
#include <esp_http_client.h>
#include "esp32s3/rom/miniz.h"
#include "MSJsonRows.h"
extern "C" esp_err_t esp_crt_bundle_attach(void* conf);   // ESP-IDF bundle (Arduino's WiFiClientSecure shadows the header)

namespace MSMapNet {

static const char* TILE_URL = "https://api.meshsonar.com/basemap/t/na-20261108/%d/%d/%d.bin";
static const char* OV_FILE = "/msmapov.bin";
static const uint32_t OV_MAGIC = 0x564F534D;   // "MSOV"
static const uint16_t OV_VERSION = 2;          // 2: cells carry their newest ping, and the region's driving rules
static const int STACK = 6144;                  // internal RAM, only while the task runs (TLS handshake runs on it)
static const size_t PSRAM_RESERVE = 48 * 1024;  // never take PSRAM below this (TLS, LVGL and the mesh need it)
static const int MAX_CELLS = 2000, MAX_RPTS = 300;
static const float KEEP_KM = 80.0f;

static void* ps_alloc(size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
static size_t ps_free() { return heap_caps_get_free_size(MALLOC_CAP_SPIRAM); }

static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
static TaskHandle_t task = nullptr;
static volatile bool task_on = false;
static volatile int stack_hwm = -1;
static char last_err[64] = "";

// ------------------------------------------------------------------ tile queue and results
struct Req { int8_t z; int16_t x, y; };
static Req q[8]; static int qn = 0;
struct Miss { uint32_t key; uint32_t until; };
static Miss miss[32]; static int miss_i = 0;
static volatile int res_state = 0;   // 0 free, 1 ready for the UI
static int res_z, res_x, res_y, res_r; static uint8_t* res_i4 = nullptr;
static uint32_t n_fetched = 0, n_bytes = 0;

static uint32_t tkey(int z, int x, int y) { return ((uint32_t)z << 28) | ((uint32_t)x << 14) | (uint32_t)y; }

bool tileMissing(int z, int x, int y) {
  uint32_t k = tkey(z, x, y), now = millis();
  for (int i = 0; i < 32; i++) if (miss[i].key == k && miss[i].until && (int32_t)(miss[i].until - now) > 0) return true;
  return false;
}
void markMissing(int z, int x, int y, uint32_t ms);
static void mark_missing(int z, int x, int y, uint32_t ms) { markMissing(z, x, y, ms); }
void markMissing(int z, int x, int y, uint32_t ms) {
  portENTER_CRITICAL(&mux);
  miss[miss_i] = { tkey(z, x, y), millis() + ms };
  miss_i = (miss_i + 1) % 32;
  portEXIT_CRITICAL(&mux);
}

// ------------------------------------------------------------------ overlays
static Cell* cell_a = nullptr; static volatile int n_cells = 0; static int cell_res = 8;
static Rpt* rpt_a = nullptr; static volatile int n_rpts = 0;
static volatile bool ov_busy = false, ov_want = false, ov_ok = false, ov_loaded = false;
static uint32_t ov_ts = 0, ov_try = 0, ov_ver = 1;
static char ov_state[96] = "Not fetched yet";
static char slug[16] = "";
static float focus_lat = 0, focus_lon = 0;

static void load_region() {
  if (slug[0]) return;
  Preferences p;
  if (p.begin("msmap", true)) { String s = p.getString("region", ""); strncpy(slug, s.c_str(), sizeof(slug) - 1); p.end(); }
}
void setRegion(const char* s) {
  char t[16]; int o = 0;
  for (; *s && o < 15; s++) { char c = tolower(*s); if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-') t[o++] = c; }
  t[o] = 0;
  strcpy(slug, t);
  Preferences p;
  if (p.begin("msmap", false)) { p.putString("region", slug); p.end(); }
}
const char* region() { load_region(); return slug; }
bool overlayBusy() { return ov_busy || ov_want; }
bool overlayOk() { return ov_ok; }
const char* overlayState() { return ov_state; }
uint32_t overlayFetchedAt() { return ov_ts; }
uint32_t overlayLastTry() { return ov_try; }
uint32_t overlayVersion() { return ov_ver; }
int cellCount() { return ov_busy ? 0 : n_cells; }
const Cell* cells() { return cell_a; }
int cellRes() { return cell_res; }
int rptCount() { return ov_busy ? 0 : n_rpts; }
const Rpt* rpts() { return rpt_a; }
bool taskRunning() { return task_on; }
int stackHighWater() { return stack_hwm; }
const char* lastError() { return last_err; }
int tilesPending() { return qn + (res_state ? 1 : 0); }
uint32_t tilesFetched() { return n_fetched; }
uint32_t tileBytes() { return n_bytes; }

static MSDriveRules::Rules drive_rules;
const MSDriveRules::Rules& driveRules() { return drive_rules; }

static bool alloc_overlay() {
  if (!cell_a) cell_a = (Cell*) ps_alloc(sizeof(Cell) * MAX_CELLS);
  if (!rpt_a) rpt_a = (Rpt*) ps_alloc(sizeof(Rpt) * MAX_RPTS);
  return cell_a && rpt_a;
}

struct OvHeader { uint32_t magic; uint16_t version, res; char region[16]; uint32_t ts; uint32_t ncells, nrpts; float flat, flon; MSDriveRules::Rules rules; };

bool loadCache() {
  ov_loaded = true;
  File f = SPIFFS.open(OV_FILE, FILE_READ);
  if (!f) return false;
  OvHeader h;
  bool ok = f.read((uint8_t*)&h, sizeof(h)) == sizeof(h) && h.magic == OV_MAGIC && h.version == OV_VERSION &&
            h.ncells <= (uint32_t)MAX_CELLS && h.nrpts <= (uint32_t)MAX_RPTS && alloc_overlay();
  if (ok) ok = f.read((uint8_t*)cell_a, sizeof(Cell) * h.ncells) == sizeof(Cell) * h.ncells &&
               f.read((uint8_t*)rpt_a, sizeof(Rpt) * h.nrpts) == sizeof(Rpt) * h.nrpts;
  f.close();
  if (!ok) { n_cells = n_rpts = 0; return false; }
  n_cells = h.ncells; n_rpts = h.nrpts; cell_res = h.res; ov_ts = h.ts; drive_rules = h.rules;
  load_region();
  if (!slug[0]) strncpy(slug, h.region, sizeof(slug) - 1);
  snprintf(ov_state, sizeof(ov_state), "Saved data for %s: %d cells, %d repeaters", h.region, (int)h.ncells, (int)h.nrpts);
  ov_ok = true; ov_ver++;
  return true;
}

// In 1 KB pieces, as MSFsWriter does: SPIFFS makes room for one write call at a time and gives up after ten tries, so 32 KB
// of squares in one call failed ("not saved") on a radio with few empty blocks.
static bool write_all(File& f, const void* data, size_t n) {
  const uint8_t* d = (const uint8_t*)data;
  for (size_t o = 0; o < n; ) {
    size_t k = n - o > 1024 ? 1024 : n - o;
    if (f.write(d + o, k) != k) return false;
    o += k;
    vTaskDelay(1);
  }
  return true;
}

static bool save_cache() {
  File f = SPIFFS.open(OV_FILE, FILE_WRITE);
  if (!f) return false;
  OvHeader h = {};
  h.magic = OV_MAGIC; h.version = OV_VERSION; h.res = cell_res; strncpy(h.region, slug, sizeof(h.region) - 1);
  h.ts = ov_ts; h.ncells = n_cells; h.nrpts = n_rpts; h.flat = focus_lat; h.flon = focus_lon; h.rules = drive_rules;
  bool ok = write_all(f, &h, sizeof(h)) && write_all(f, cell_a, sizeof(Cell) * n_cells) && write_all(f, rpt_a, sizeof(Rpt) * n_rpts);
  f.flush();
  size_t want = sizeof(h) + sizeof(Cell) * n_cells + sizeof(Rpt) * n_rpts;
  ok = ok && f.size() == want;   // the last bytes go out with the flush
  f.close();
  if (!ok) SPIFFS.remove(OV_FILE);
  return ok;
}

void clearCache() {
  if (ov_busy) return;
  n_cells = n_rpts = 0; ov_ts = 0; ov_ok = false; ov_ver++;
  SPIFFS.remove(OV_FILE);
  if (cell_a) { heap_caps_free(cell_a); cell_a = nullptr; }
  if (rpt_a) { heap_caps_free(rpt_a); rpt_a = nullptr; }
  strcpy(ov_state, "Cleared");
}

// ------------------------------------------------------------------ row handlers
static Cell cur_cell; static bool cell_has_pos; static int cur_heard;
static Rpt cur_rpt; static bool rpt_has_lat, rpt_has_lon;

static float km_from_focus(float lat, float lon) {
  float dy = (lat - focus_lat) * 111.2f, dx = (lon - focus_lon) * 111.2f * cosf(focus_lat * (float)M_PI / 180.0f);
  return sqrtf(dx * dx + dy * dy);
}

static uint32_t iso_to_epoch(const char* s) {
  int Y, M, D, h, m, sec;
  if (sscanf(s, "%d-%d-%dT%d:%d:%d", &Y, &M, &D, &h, &m, &sec) != 6) return 0;
  // days from civil (Howard Hinnant)
  Y -= M <= 2; int era = (Y >= 0 ? Y : Y - 399) / 400; unsigned yoe = (unsigned)(Y - era * 400);
  unsigned doy = (153 * (M + (M > 2 ? -3 : 9)) + 2) / 5 + D - 1; unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  long days = era * 146097L + (long)doe - 719468L;
  return (uint32_t)(days * 86400L + h * 3600L + m * 60L + sec);
}

static void cell_field(const char* k, const char* v, bool str) {
  bool null = !str && strcmp(v, "null") == 0;
  if (!strcmp(k, "lat")) { cur_cell.lat = atof(v); cell_has_pos = !null; }
  else if (!strcmp(k, "lon")) cur_cell.lon = atof(v);
  else if (!strcmp(k, "pings")) { long p = atol(v); cur_cell.pings = p > 65535 ? 65535 : (uint16_t)p; }
  else if (!strcmp(k, "heard")) cur_heard = atoi(v);
  else if (!strcmp(k, "lastAt") && str) cur_cell.last = iso_to_epoch(v);
  else if (!strcmp(k, "medianSnr") && !null) cur_cell.snr = (int8_t)floorf(atof(v) + 0.5f);
  else if (!strcmp(k, "bestSnr") && !null && cur_cell.snr == -128) cur_cell.snr = (int8_t)floorf(atof(v) + 0.5f);   // halves go up, so a band edge (-2.5 dB) stays in its band
}
// More squares than fit (a busy region has over 2,000): the nearest ones are kept, whatever order they come in.
static int far_i = -1; static float far_km = 0;   // the farthest square kept, worked out when the list is full
static void find_farthest() {
  far_i = 0; far_km = -1;
  for (int i = 0; i < n_cells; i++) { float d = km_from_focus(cell_a[i].lat, cell_a[i].lon); if (d > far_km) { far_km = d; far_i = i; } }
}
static void cell_end() {
  float km = cell_has_pos ? km_from_focus(cur_cell.lat, cur_cell.lon) : 1e9f;
  if (km <= KEEP_KM && n_cells >= MAX_CELLS && far_i < 0) find_farthest();
  if (km <= KEEP_KM && (n_cells < MAX_CELLS || km < far_km)) {
    int pct = cur_cell.pings ? (cur_heard * 100) / cur_cell.pings : 0;
    if (pct == 0 && cur_heard > 0) pct = 1;   // heard at least once must not read as never
    cur_cell.heard_pct = pct > 100 ? 100 : (pct < 0 ? 0 : pct);
    if (n_cells < MAX_CELLS) { cell_a[n_cells] = cur_cell; n_cells = n_cells + 1; }
    else { cell_a[far_i] = cur_cell; find_farthest(); }
  }
  memset(&cur_cell, 0, sizeof(cur_cell)); cur_cell.snr = -128; cell_has_pos = false; cur_heard = 0;
}

static MSDriveRules::Reader rules_row;
static void rules_field(const char* k, const char* v, bool str) { rules_row.field(k, v, str); }
static void rules_end() { rules_row.rowEnd(); }
static uint8_t hexv(char c) { return c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10; }

static void rpt_field(const char* k, const char* v, bool str) {
  bool null = !str && strcmp(v, "null") == 0;
  if (!strcmp(k, "key") && str && strlen(v) >= 8) for (int i = 0; i < 4; i++) cur_rpt.key[i] = (hexv(v[2 * i]) << 4) | hexv(v[2 * i + 1]);
  else if (!strcmp(k, "name") && str) { strncpy(cur_rpt.name, v, sizeof(cur_rpt.name) - 1); cur_rpt.name[sizeof(cur_rpt.name) - 1] = 0; }
  else if (!strcmp(k, "lat") && !null) { cur_rpt.lat_e6 = lroundf(atof(v) * 1e6f); rpt_has_lat = true; }
  else if (!strcmp(k, "lon") && !null) { cur_rpt.lon_e6 = lroundf(atof(v) * 1e6f); rpt_has_lon = true; }
  else if (!strcmp(k, "lastHeardAt") && str) cur_rpt.heard = iso_to_epoch(v);
  else if (!strcmp(k, "role") && str) cur_rpt.role = !strcmp(v, "room") || !strcmp(v, "room_server") ? 1 : 0;
  else if (!strcmp(k, "status") && str)
    cur_rpt.status = !strcmp(v, "active") ? ST_ACTIVE : !strcmp(v, "quiet") ? ST_QUIET : !strcmp(v, "new") ? ST_NEW : !strcmp(v, "stale") ? ST_STALE : ST_OTHER;
}
static void rpt_end() {
  if (rpt_has_lat && rpt_has_lon && (cur_rpt.lat_e6 || cur_rpt.lon_e6) && n_rpts < MAX_RPTS) { rpt_a[n_rpts] = cur_rpt; n_rpts = n_rpts + 1; }
  memset(&cur_rpt, 0, sizeof(cur_rpt)); cur_rpt.status = ST_OTHER; rpt_has_lat = rpt_has_lon = false;
}

// ------------------------------------------------------------------ HTTP
static volatile bool hdr_gzip = false;
static esp_err_t http_ev(esp_http_client_event_t* e) {
  if (e->event_id == HTTP_EVENT_ON_HEADER && e->header_key && e->header_value && strcasecmp(e->header_key, "Content-Encoding") == 0)
    hdr_gzip = strstr(e->header_value, "gzip") != nullptr;
  return ESP_OK;
}

static esp_http_client_handle_t http_new(const char* url) {
  esp_http_client_config_t cfg = {};
  cfg.url = url;
  cfg.crt_bundle_attach = esp_crt_bundle_attach;
  cfg.timeout_ms = 15000;
  cfg.buffer_size = 1536;
  cfg.buffer_size_tx = 768;
  cfg.user_agent = "MeshSonar-Firmware/" MS_FW_VERSION;
  cfg.event_handler = http_ev;
  return esp_http_client_init(&cfg);
}

// opens a GET on c (re-using its connection when it is still up); returns content length (0 = chunked) or -1
static int http_get(esp_http_client_handle_t c, const char* url, const char* enc, int& status) {
  for (int attempt = 0; attempt < 2; attempt++) {
    hdr_gzip = false;
    esp_http_client_set_url(c, url);
    esp_http_client_set_header(c, "Accept-Encoding", enc);
    if (esp_http_client_open(c, 0) == ESP_OK) {
      int cl = esp_http_client_fetch_headers(c);
      if (cl >= 0) { status = esp_http_client_get_status_code(c); return cl; }
    }
    esp_http_client_close(c);   // a kept-alive connection the server dropped: one fresh try
  }
  status = 0;
  return -1;
}

// ------------------------------------------------------------------ tile job
static esp_http_client_handle_t tile_c = nullptr;
static void yield_cb() { vTaskDelay(1); }

static void do_tile(const Req& r) {
  int z = r.z, x = r.x, y = r.y;
  while (res_state) vTaskDelay(pdMS_TO_TICKS(20));   // the UI is still using the previous tile
  if (!MSWifi::connected()) { mark_missing(z, x, y, 20000); return; }
  char url[96]; snprintf(url, sizeof(url), TILE_URL, z, x, y);
  uint32_t t0 = millis();
  if (!tile_c) tile_c = http_new(url);
  if (!tile_c) { strcpy(last_err, "tile: http client"); mark_missing(z, x, y, 30000); return; }
  int status = 0;
  int cl = http_get(tile_c, url, "identity", status);
  int result = -1; uint8_t* i4 = nullptr;
  if (cl < 0) { snprintf(last_err, sizeof(last_err), "tile %d/%d/%d: no connection", z, x, y); esp_http_client_close(tile_c); mark_missing(z, x, y, 60000); }
  else if (status == 204 || status == 404) { int fl; esp_http_client_flush_response(tile_c, &fl); result = 0; mark_missing(z, x, y, 3600000); }
  else if (status != 200) { snprintf(last_err, sizeof(last_err), "tile %d/%d/%d: HTTP %d", z, x, y, status); esp_http_client_close(tile_c); mark_missing(z, x, y, 300000); }
  else {
    size_t cap = cl > 0 ? (size_t)cl : 160 * 1024;
    const size_t work = MSMvt::TILE_I4_BYTES + MSMvt::scratchBytes() + PSRAM_RESERVE;
    uint8_t* buf = nullptr; uint8_t* scratch = nullptr;
    if (cl <= 0) {   // the server did not say how long it is: as much room as there is, most tiles are under 60 KB
      size_t room = ps_free() > work ? ps_free() - work : 0;
      if (room < cap) cap = room;
    }
    if (ps_free() >= cap + work) {
      i4 = (uint8_t*) ps_alloc(MSMvt::TILE_I4_BYTES);
      scratch = (uint8_t*) ps_alloc(MSMvt::scratchBytes());
      size_t block = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM);
      if (cl <= 0 && block < cap) cap = block;   // free memory in pieces (the V4 after a while)
      if (cap >= (cl > 0 ? 1 : 32 * 1024) && block >= cap) buf = (uint8_t*) ps_alloc(cap);
    }
    if (!buf || !i4 || !scratch) {
      snprintf(last_err, sizeof(last_err), "tile %d/%d/%d: %u KB too big for free memory", z, x, y, (unsigned)(cap / 1024));
      esp_http_client_close(tile_c); mark_missing(z, x, y, 120000);
    } else {
      size_t got = 0;
      while (got < cap) {
        int n = esp_http_client_read(tile_c, (char*)buf + got, cap - got);
        if (n <= 0) break;
        got += n;
      }
      bool complete = cl > 0 ? got == (size_t)cl : esp_http_client_is_complete_data_received(tile_c);
      if (!complete) { snprintf(last_err, sizeof(last_err), "tile %d/%d/%d: cut off at %u bytes", z, x, y, (unsigned)got); esp_http_client_close(tile_c); mark_missing(z, x, y, 60000); }
      else {
        n_bytes += got;
        // fetched tiles are not asked for again for a minute: with few cache slots the view could otherwise
        // keep evicting and re-downloading the same tiles
        if (MSMvt::render(buf, got, z, i4, scratch)) { result = 1; n_fetched++; mark_missing(z, x, y, 60000); }
        else { snprintf(last_err, sizeof(last_err), "tile %d/%d/%d: not a vector tile", z, x, y); mark_missing(z, x, y, 3600000); }
      }
    }
    if (buf) heap_caps_free(buf);
    if (scratch) heap_caps_free(scratch);
  }
  if (result != 1 && i4) { heap_caps_free(i4); i4 = nullptr; }
  Serial.printf("MAPTILE %d/%d/%d %s %u ms\n", z, x, y, result == 1 ? "ok" : result == 0 ? "empty" : "failed", (unsigned)(millis() - t0));
  portENTER_CRITICAL(&mux);
  res_z = z; res_x = x; res_y = y; res_r = result; res_i4 = i4; res_state = 1;
  portEXIT_CRITICAL(&mux);
}

bool takeTile(int& z, int& x, int& y, int& result, const uint8_t*& i4) {
  if (res_state != 1) return false;
  z = res_z; x = res_x; y = res_y; result = res_r; i4 = res_i4;
  if (result != 1) releaseTile();
  return true;
}
void releaseTile() {
  portENTER_CRITICAL(&mux);
  uint8_t* p = res_i4; res_i4 = nullptr; res_state = 0;
  portEXIT_CRITICAL(&mux);
  if (p) heap_caps_free(p);
}

// ------------------------------------------------------------------ overlay job
struct Inflate {   // gzip stream -> JSON parser (32 KB window), only while fetching
  tinfl_decompressor* d = nullptr; uint8_t* dict = nullptr; size_t dofs = 0;
  // gzip header: 10 fixed bytes, then (by flag) extra field, file name, comment, header CRC
  int hst = 0, hi = 0, xlen = 0; uint8_t flg = 0; bool hdr_done = false, done = false, bad = false;
  JRows* out = nullptr;
  bool begin() {
    d = (tinfl_decompressor*) ps_alloc(sizeof(tinfl_decompressor));
    dict = (uint8_t*) ps_alloc(TINFL_LZ_DICT_SIZE);
    if (!d || !dict) return false;
    tinfl_init(d); return true;
  }
  void end() { if (d) heap_caps_free(d); if (dict) heap_caps_free(dict); d = nullptr; dict = nullptr; }
  size_t header(const uint8_t* p, size_t n) {
    size_t i = 0;
    while (i < n && !hdr_done) {
      uint8_t b = p[i++];
      switch (hst) {
        case 0:   // fixed part
          if ((hi == 0 && b != 0x1F) || (hi == 1 && b != 0x8B) || (hi == 2 && b != 8)) { bad = true; return n; }
          if (hi == 3) flg = b;
          if (++hi == 10) { hst = 1; hi = 0; }
          break;
        case 2: xlen = b; hst = 3; break;                       // extra length, low byte
        case 3: xlen |= b << 8; hst = xlen ? 4 : 5; break;      // high byte
        case 4: if (--xlen == 0) hst = 5; break;                // extra data
        case 6: if (b == 0) hst = 7; break;                     // name
        case 8: if (b == 0) hst = 9; break;                     // comment
        case 10: if (++hi == 2) hdr_done = true; break;         // header CRC
      }
      // advance through the optional parts that are absent (they consume no bytes)
      for (;;) {
        if (hst == 1) { hst = (flg & 4) ? 2 : 5; continue; }
        if (hst == 5) { hst = (flg & 8) ? 6 : 7; continue; }
        if (hst == 7) { hst = (flg & 16) ? 8 : 9; continue; }
        if (hst == 9) { if (flg & 2) { hst = 10; hi = 0; } else hdr_done = true; }
        break;
      }
    }
    return i;
  }
  void feed(const uint8_t* p, size_t n) {
    if (bad || done) return;
    if (!hdr_done) { size_t used = header(p, n); p += used; n -= used; if (bad || n == 0) return; }
    while (n > 0 || !done) {
      size_t in = n, outn = TINFL_LZ_DICT_SIZE - dofs;
      tinfl_status s = tinfl_decompress(d, p, &in, dict, dict + dofs, &outn, TINFL_FLAG_HAS_MORE_INPUT);
      p += in; n -= in;
      if (outn) out->feed((const char*)dict + dofs, outn);
      dofs = (dofs + outn) & (TINFL_LZ_DICT_SIZE - 1);
      if (s == TINFL_STATUS_DONE) { done = true; return; }
      if (s < 0) { bad = true; return; }
      if (s == TINFL_STATUS_NEEDS_MORE_INPUT && n == 0) return;
    }
  }
};

// fetches one JSON endpoint into the rows parser; returns "" on success or an error text
static const char* fetch_json(const char* url, JRows& rows, char* buf, int bufn) {
  esp_http_client_handle_t c = http_new(url);
  if (!c) return "could not start HTTPS";
  int status = 0;
  int cl = http_get(c, url, "gzip", status);
  const char* err = "";
  if (cl < 0) err = "can't reach MeshSonar";
  else if (status == 404) err = "region not found on MeshSonar";
  else if (status == 429) err = "MeshSonar is busy (rate limit), try later";
  else if (status != 200) err = "MeshSonar answered with an error";
  else {
    Inflate inf; inf.out = &rows;
    bool gz = hdr_gzip;
    if (gz && !inf.begin()) err = "not enough memory";
    else {
      for (;;) {
        int n = esp_http_client_read(c, buf, bufn);
        if (n < 0) { err = "connection lost"; break; }
        if (n == 0) break;
        if (gz) { inf.feed((const uint8_t*)buf, n); if (inf.bad) { err = "bad data from MeshSonar"; break; } }
        else rows.feed(buf, n);
      }
      if (!*err && !esp_http_client_is_complete_data_received(c)) err = "connection lost";
    }
    inf.end();
  }
  esp_http_client_close(c);
  esp_http_client_cleanup(c);
  return err;
}

static void do_overlay() {
  uint32_t t0 = millis();
  load_region();
  if (!slug[0]) { strcpy(ov_state, "No MeshSonar region set (Map layers)"); ov_ok = false; return; }
  if (!MSWifi::connected()) { strcpy(ov_state, "No Wi-Fi: showing saved data"); return; }
  if (!alloc_overlay() || ps_free() < PSRAM_RESERVE + 60 * 1024) {
    snprintf(ov_state, sizeof(ov_state), "Not enough free memory (%u KB)", (unsigned)(ps_free() / 1024)); ov_ok = false; return;
  }
  char* buf = (char*) ps_alloc(2048);
  if (!buf) { strcpy(ov_state, "Not enough free memory"); return; }
  ov_busy = true;
  snprintf(ov_state, sizeof(ov_state), "Getting MeshSonar data for %s...", slug);
  n_cells = 0; n_rpts = 0; cell_res = 8; far_i = -1;
  char url[112];
  JRows jc; jc.target = "cells"; jc.field = cell_field; jc.row_end = cell_end;
  memset(&cur_cell, 0, sizeof(cur_cell)); cur_cell.snr = -128; cell_has_pos = false; cur_heard = 0;
  snprintf(url, sizeof(url), "https://%s.meshsonar.com/api/cmh/public-coverage?res=%d", slug, cell_res);
  const char* err = fetch_json(url, jc, buf, 2048);
  if (!*err) {
    JRows jr; jr.target = "rows"; jr.field = rpt_field; jr.row_end = rpt_end;
    memset(&cur_rpt, 0, sizeof(cur_rpt)); cur_rpt.status = ST_OTHER; rpt_has_lat = rpt_has_lon = false;
    snprintf(url, sizeof(url), "https://%s.meshsonar.com/api/cmh/region-repeaters", slug);
    err = fetch_json(url, jr, buf, 2048);
  }
  if (!*err) {   // the region's driving rules; without an answer the ones held stay
    JRows jd; jd.target = "regions"; jd.nested = true; jd.field = rules_field; jd.row_end = rules_end;
    rules_row.begin(slug);
    snprintf(url, sizeof(url), "https://%s.meshsonar.com/api/cmh/wardrive-rules", slug);
    if (!*fetch_json(url, jd, buf, 2048)) drive_rules = rules_row.found;
  }
  heap_caps_free(buf);
  if (*err) {
    snprintf(last_err, sizeof(last_err), "overlay: %s", err);
    ov_busy = false;
    bool had = loadCache();
    snprintf(ov_state, sizeof(ov_state), "%s%s", err, had ? " (showing saved data)" : "");
    ov_ok = false; ov_ver++;
    Serial.printf("MAPOV failed: %s\n", err);
    return;
  }
  ov_ts = rtc_clock.getCurrentTime();
  bool saved = save_cache();
  snprintf(ov_state, sizeof(ov_state), "%d coverage cells, %d repeaters%s", (int)n_cells, (int)n_rpts, saved ? "" : " (not saved)");
  ov_ok = true; ov_ver++;
  ov_busy = false;
  Serial.printf("MAPOV ok region=%s cells=%d rpts=%d saved=%d %u ms\n", slug, (int)n_cells, (int)n_rpts, saved, (unsigned)(millis() - t0));
}

// ------------------------------------------------------------------ worker
// Internal RAM is the tightest resource: a TLS handshake here at the same moment as the uplink's MQTT handshake can
// leave the uplink without memory for its AES buffers. So while sharing is on and the uplink is (re)connecting,
// wait (up to 20 s per job). If the uplink has not connected for 2 minutes, it is in a long back-off: go ahead.
static uint32_t uplink_down_since = 0;
static void wait_uplink_quiet() {
  for (int i = 0; i < 40; i++) {
    if (!MSUplink::connecting() || !MSWifi::connected()) { uplink_down_since = 0; return; }   // (Hand off: usually no client)
    uint32_t now = millis();
    if (!uplink_down_since) uplink_down_since = now;
    if (now - uplink_down_since > 120000) return;
    vTaskDelay(pdMS_TO_TICKS(500));
  }
}

static void task_fn(void*) {
  MSTlsWdt::begin();   // see MSTlsWdt.h
  bool gated = MSNetGate::take();   // one background HTTPS job at a time (internal RAM)
  MSMvt::yield_fn = yield_cb;
  uint32_t idle_since = millis();
  for (;;) {
    if (ov_want) { wait_uplink_quiet(); ov_want = false; do_overlay(); idle_since = millis(); continue; }
    Req r; bool have = false;
    portENTER_CRITICAL(&mux);
    if (qn > 0) { r = q[--qn]; have = true; }   // newest first
    portEXIT_CRITICAL(&mux);
    if (have) { if (!tile_c) wait_uplink_quiet(); do_tile(r); idle_since = millis(); continue; }
    // idle: drop the kept-alive TLS session soon (it holds memory), end the task a little later
    if (tile_c && millis() - idle_since > 4000) { esp_http_client_close(tile_c); esp_http_client_cleanup(tile_c); tile_c = nullptr; }
    if (millis() - idle_since > 8000 && !res_state) break;
    vTaskDelay(pdMS_TO_TICKS(40));
  }
  if (tile_c) { esp_http_client_close(tile_c); esp_http_client_cleanup(tile_c); tile_c = nullptr; }
  stack_hwm = (int)uxTaskGetStackHighWaterMark(nullptr);
  task = nullptr; task_on = false;
  if (gated) MSNetGate::give();
  MSTlsWdt::end();
  MSUplink::jobEnd();
  vTaskDelete(nullptr);
}

static bool ensure_task() {
  if (task_on) return true;
  if (!MSUplink::makeRoom((size_t)STACK + 1536)) {
    snprintf(last_err, sizeof(last_err), "not enough internal RAM for the download task (%u)", (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
    return false;
  }
  task_on = true;
  MSUplink::jobStart();
  if (xTaskCreatePinnedToCore(task_fn, "msmapnet", STACK, nullptr, 0,   /* idle priority: long TLS handshakes must not starve the CPU 0 idle task (task watchdog) */ &task, 0) != pdPASS) { MSUplink::jobEnd(); task_on = false; task = nullptr; return false; }
  return true;
}

bool requestTile(int z, int x, int y) {
  if (!MSWifi::connected() || z < 0 || z > 14 || tileMissing(z, x, y)) return false;
  portENTER_CRITICAL(&mux);
  bool dup = res_state && res_z == z && res_x == x && res_y == y;
  for (int i = 0; i < qn && !dup; i++) if (q[i].z == z && q[i].x == x && q[i].y == y) {
    Req t = q[i]; for (int j = i; j < qn - 1; j++) q[j] = q[j + 1]; q[qn - 1] = t; dup = true;   // move to newest
  }
  if (!dup) {
    if (qn == 8) { for (int j = 0; j < 7; j++) q[j] = q[j + 1]; qn = 7; }   // drop the oldest
    q[qn++] = { (int8_t)z, (int16_t)x, (int16_t)y };
  }
  portEXIT_CRITICAL(&mux);
  if (!ensure_task()) {
    portENTER_CRITICAL(&mux); qn = 0; portEXIT_CRITICAL(&mux);
    mark_missing(z, x, y, 30000);
    return false;
  }
  return true;
}

bool fetchOverlays(double flat, double flon) {
  if (ov_busy || ov_want) return true;
  if (!ov_loaded) loadCache();
  load_region();
  ov_try = millis();
  if (!slug[0]) { strcpy(ov_state, "No MeshSonar region set (Map layers)"); return false; }
  if (!MSWifi::connected()) { strcpy(ov_state, "No Wi-Fi: showing saved data"); return false; }
  focus_lat = (float)flat; focus_lon = (float)flon;
  ov_want = true;
  if (!ensure_task()) { ov_want = false; snprintf(ov_state, sizeof(ov_state), "Can't start: %s", last_err); return false; }
  return true;
}

}  // namespace MSMapNet
