// Offline map packs over Wi-Fi: the region list and the download into the 'maps' partition. See MSMapDl.h.
#include "MSMapDl.h"
#include "MSMapNet.h"
#include "MSNetGate.h"
#include "MSTlsWdt.h"
#include "MSWifi.h"
#include "MSHandoff.h"   // map packs over Bluetooth write the same partition
#include "MSMapIndex.h"
#include <esp_partition.h>
#include <esp_http_client.h>
#include <esp_heap_caps.h>
#include <mbedtls/sha256.h>
#include <math.h>
extern "C" esp_err_t esp_crt_bundle_attach(void* conf);   // ESP-IDF bundle (Arduino's WiFiClientSecure shadows the header)

#ifndef MS_FW_VERSION
#define MS_FW_VERSION "?"
#endif

namespace MSMapDl {

static const char* LIST_URL = "https://meshsonar.com/firmware/maps/index.txt";
static const char* BASE_URL = "https://meshsonar.com/firmware/maps/";
static const int MAX_REGIONS = 320;
static const size_t LIST_MAX = 96 * 1024;
static const size_t CHUNK = 4096;
static const size_t HEAD = 4096;          // first flash sector: holds the header, written last

static volatile State st = IDLE;
static volatile int prog = 0;
static volatile bool changed = false;
static char state_text[96] = "";
static char result[140] = "";
static Region* R = nullptr;               // PSRAM
static volatile int n_regions = 0;
static volatile bool list_ok = false;
static TaskHandle_t task = nullptr;

static void* ps_alloc(size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
static void set_text(const char* t) { snprintf(state_text, sizeof(state_text), "%s", t); }

bool listReady() { return list_ok; }
int count() { return list_ok ? n_regions : 0; }
const Region* at(int i) { return (list_ok && R && i >= 0 && i < n_regions) ? &R[i] : nullptr; }
State state() { return st; }
bool busy() { return st == DOWNLOADING; }
bool working() { return st != IDLE || task != nullptr; }
int progress() { return prog; }
const char* stateText() { return state_text; }
const char* lastResult() { return result; }
bool takeChanged() { if (changed) { changed = false; return true; } return false; }

// ------------------------------------------------------------------ position
float distanceKm(int i, double lat, double lon) {
  const Region* r = at(i);
  if (!r) return -1;
  // nearest point of the region's box, then an equirectangular distance (plenty for "which region")
  double la = lat < r->s ? r->s : lat > r->n ? r->n : lat;
  double lo = lon < r->w ? r->w : lon > r->e ? r->e : lon;
  double x = (lo - lon) * cos((lat + la) * 0.5 * M_PI / 180.0), y = la - lat;
  return (float)(sqrt(x * x + y * y) * 111.2);
}

int suggest(bool has_pos, double lat, double lon, char* why, size_t n) {
  if (why && n) why[0] = 0;
  if (!list_ok) return -1;
  const char* mine = MSMapNet::region();
  if (mine && mine[0]) {
    for (int i = 0; i < n_regions; i++)
      if (strcmp(R[i].slug, mine) == 0) { if (why) snprintf(why, n, "your MeshSonar region"); return i; }
  }
  if (!has_pos) return -1;
  int best = -1; double best_area = 1e9; float best_km = 1e9f;
  for (int i = 0; i < n_regions; i++) {          // inside a region's box: the smallest box wins (regions overlap)
    const Region& r = R[i];
    if (lat >= r.s && lat <= r.n && lon >= r.w && lon <= r.e) {
      double area = (r.e - r.w) * (r.n - r.s);
      if (area < best_area) { best_area = area; best = i; }
    }
  }
  if (best >= 0) { if (why) snprintf(why, n, "you are in this region"); return best; }
  for (int i = 0; i < n_regions; i++) { float d = distanceKm(i, lat, lon); if (d < best_km) { best_km = d; best = i; } }
  if (best >= 0 && why) snprintf(why, n, "nearest region, %.0f km away", best_km);
  return best;
}

// ------------------------------------------------------------------ the pack in the partition
static const esp_partition_t* maps_part() {
  return esp_partition_find_first(ESP_PARTITION_TYPE_DATA, (esp_partition_subtype_t)0x40, "maps");
}

bool current(char* name, size_t n, uint32_t& bytes) {
  bytes = 0;
  if (name && n) name[0] = 0;
  if (busy() || MSWeb::busy() || MSHandoff::mapBusy()) return false;
  const esp_partition_t* p = maps_part();
  if (!p) return false;
  uint8_t h[256];
  MSMapIndex::Header hd;
  if (esp_partition_read(p, 0, h, sizeof(h)) != ESP_OK || !MSMapIndex::parseHeader(h, p->size, hd)) return false;
  if (name && n) snprintf(name, n, "%s", hd.name);
  bytes = hd.total;
  return true;
}

// ------------------------------------------------------------------ HTTPS (same client settings as MSOta)
static esp_http_client_handle_t http_open(const char* url, int& status, int& len) {
  esp_http_client_config_t cfg = {};
  cfg.url = url;
  cfg.crt_bundle_attach = esp_crt_bundle_attach;
  cfg.timeout_ms = 20000;
  cfg.buffer_size = 1536;
  cfg.buffer_size_tx = 768;
  cfg.user_agent = "MeshSonar-FW/" MS_FW_VERSION " (maps)";
  esp_http_client_handle_t c = esp_http_client_init(&cfg);
  if (!c) return nullptr;
  for (int hop = 0; hop < 4; hop++) {
    if (esp_http_client_open(c, 0) != ESP_OK) { esp_http_client_cleanup(c); status = -1; return nullptr; }
    len = esp_http_client_fetch_headers(c);
    status = esp_http_client_get_status_code(c);
    if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308) {
      int dummy = 0;
      esp_http_client_flush_response(c, &dummy);
      esp_http_client_set_redirection(c);
      esp_http_client_close(c);
      continue;
    }
    return c;
  }
  esp_http_client_cleanup(c);
  status = -2;
  return nullptr;
}
// Wi-Fi that has just come back often refuses the first connection (address, clock and the MeshSonar sign-in all start at
// once): try three times before saying that the server cannot be reached
static esp_http_client_handle_t http_open_retry(const char* url, int& status, int& len) {
  for (int k = 0; k < 3; k++) {
    if (k) vTaskDelay(pdMS_TO_TICKS(k * 3000));
    esp_http_client_handle_t c = http_open(url, status, len);
    if (c) return c;
    if (status != -1) break;
  }
  return nullptr;
}
static void http_end(esp_http_client_handle_t c) { esp_http_client_close(c); esp_http_client_cleanup(c); }

// ------------------------------------------------------------------ list
// copies field k (0-based, '|' separated) of line [a, b) into out
static bool field(const char* a, const char* b, int k, char* out, size_t n) {
  for (int i = 0; i < k; i++) { while (a < b && *a != '|') a++; if (a >= b) return false; a++; }
  const char* e = a; while (e < b && *e != '|') e++;
  size_t len = (size_t)(e - a); if (len >= n) len = n - 1;
  memcpy(out, a, len); out[len] = 0;
  return true;
}

static int parse_list(const char* buf, size_t len) {
  int n = 0;
  const char* p = buf, *end = buf + len;
  while (p < end && n < MAX_REGIONS) {
    const char* eol = (const char*)memchr(p, '\n', end - p);
    if (!eol) eol = end;
    Region r = {};
    char num[24];
    bool ok = field(p, eol, 0, r.slug, sizeof(r.slug)) && field(p, eol, 1, r.name, sizeof(r.name));
    float* f[6] = { &r.lat, &r.lon, &r.w, &r.s, &r.e, &r.n };
    for (int k = 0; ok && k < 6; k++) { ok = field(p, eol, 2 + k, num, sizeof(num)); if (ok) *f[k] = strtof(num, nullptr); }
    if (ok) ok = field(p, eol, 8, num, sizeof(num));
    if (ok) r.size = strtoul(num, nullptr, 10);
    if (ok) ok = field(p, eol, 9, r.sha, sizeof(r.sha)) && strlen(r.sha) == 64 && field(p, eol, 10, r.file, sizeof(r.file));
    if (ok) for (char* c = r.file; *c; c++) if (!(isalnum((unsigned char)*c) || *c == '-' || *c == '_' || *c == '.')) ok = false;
    if (ok && r.slug[0] && r.file[0] && r.size >= HEAD) R[n++] = r;
    p = eol + 1;
  }
  return n;
}

static void do_list() {
  set_text("Loading the list of map regions...");
  char* buf = (char*)ps_alloc(LIST_MAX + 1);
  if (!R) R = (Region*)ps_alloc(sizeof(Region) * MAX_REGIONS);
  if (!buf || !R) { snprintf(result, sizeof(result), "Not enough memory for the region list."); free(buf); return; }
  int status = 0, len = 0;
  esp_http_client_handle_t c = http_open_retry(LIST_URL, status, len);
  if (!c) { snprintf(result, sizeof(result), "Could not reach MeshSonar for the map list."); free(buf); return; }
  size_t n = 0;
  if (status == 200) while (n < LIST_MAX) { int r = esp_http_client_read(c, buf + n, LIST_MAX - n); if (r <= 0) break; n += r; }
  http_end(c);
  if (status != 200) { snprintf(result, sizeof(result), "The map list answered HTTP %d.", status); free(buf); return; }
  buf[n] = 0;
  list_ok = false;
  int k = parse_list(buf, n);
  free(buf);
  n_regions = k;
  list_ok = k > 0;
  if (k > 0) snprintf(result, sizeof(result), "%d map regions available.", k);
  else snprintf(result, sizeof(result), "The map list is empty or damaged.");
  Serial.printf("MAPDL list: %d regions (%u bytes)\n", k, (unsigned)n);
}

// ------------------------------------------------------------------ download into the partition
static void do_download(int i) {
  const Region* rp = at(i);
  if (!rp) { snprintf(result, sizeof(result), "Pick a region first."); return; }
  Region r = *rp;
  const esp_partition_t* part = maps_part();
  if (!part) { snprintf(result, sizeof(result), "This firmware has no map partition."); return; }
  if (r.size > part->size) { snprintf(result, sizeof(result), "The %s pack is larger than the map space.", r.name); return; }
  char* url = (char*)ps_alloc(160);
  uint8_t* buf = (uint8_t*)ps_alloc(CHUNK);
  uint8_t* head = (uint8_t*)ps_alloc(HEAD);
  mbedtls_sha256_context* sha = (mbedtls_sha256_context*)ps_alloc(sizeof(mbedtls_sha256_context));
  if (!url || !buf || !head || !sha) { snprintf(result, sizeof(result), "Not enough memory to download the map."); free(url); free(buf); free(head); free(sha); return; }
  snprintf(url, 160, "%s%s", BASE_URL, r.file);
  set_text("Connecting...");
  int status = 0, len = 0;
  esp_http_client_handle_t c = http_open_retry(url, status, len);
  free(url);
  if (!c) { snprintf(result, sizeof(result), "Could not reach the map download."); free(buf); free(head); free(sha); return; }
  if (status != 200 || (len > 0 && (uint32_t)len != r.size)) {
    snprintf(result, sizeof(result), status != 200 ? "The map download answered HTTP %d." : "The map download has the wrong size.", status);
    http_end(c); free(buf); free(head); free(sha); return;
  }

  if (MSHandoff::mapBusy() || MSWeb::busy()) {          // a Bluetooth or browser transfer started while this one connected
    snprintf(result, sizeof(result), "Another map transfer started first. Try again when it is done.");
    http_end(c); free(buf); free(head); free(sha); return;
  }
  // from here the old pack is gone: the map has closed it (busy) and its header sector is erased first
  st = DOWNLOADING; prog = 0;
  vTaskDelay(pdMS_TO_TICKS(300));          // the UI loop sees MSWeb::busy() and closes the pack before the first erase
  char t[96]; snprintf(t, sizeof(t), "Downloading the %s map...", r.name); set_text(t);
  mbedtls_sha256_init(sha);
  mbedtls_sha256_starts_ret(sha, 0);
  size_t written = 0, erased = 0;
  bool ok = esp_partition_erase_range(part, 0, 65536 <= part->size ? 65536 : part->size) == ESP_OK;
  erased = 65536;
  const char* err = ok ? nullptr : "Could not erase the map space.";
  uint32_t last_log = 0;
  while (ok && written < r.size) {
    int got = esp_http_client_read(c, (char*)buf, CHUNK);
    if (got < 0) { err = "The connection dropped during the download."; ok = false; break; }
    if (got == 0) { err = esp_http_client_is_complete_data_received(c) ? "The download ended early." : "The download stopped."; ok = false; break; }
    if (written + got > r.size) { err = "More data than the list says."; ok = false; break; }
    mbedtls_sha256_update_ret(sha, buf, got);
    size_t off = 0;
    if (written < HEAD) {                  // keep the header sector in RAM until the end
      size_t take = HEAD - written < (size_t)got ? HEAD - written : (size_t)got;
      memcpy(head + written, buf, take);
      off = take;
    }
    size_t end = written + got;
    while (erased < end) {
      size_t l = (part->size - erased) >= 65536 ? 65536 : (part->size - erased);
      if (esp_partition_erase_range(part, erased, l) != ESP_OK) { err = "Could not erase the map space."; ok = false; break; }
      erased += l;
    }
    if (ok && off < (size_t)got && esp_partition_write(part, written + off, buf + off, got - off) != ESP_OK) { err = "Flash write failed."; ok = false; }
    written = end;
    prog = (int)((uint64_t)written * 100 / r.size);
    if (millis() - last_log > 5000) { last_log = millis(); Serial.printf("MAPDL %s %d%%\n", r.slug, prog); }
  }
  http_end(c);
  free(buf);
  uint8_t d[32];
  mbedtls_sha256_finish_ret(sha, d);
  mbedtls_sha256_free(sha);
  free(sha);
  if (ok) {
    char got_hex[65];
    for (int k = 0; k < 32; k++) sprintf(got_hex + k * 2, "%02x", d[k]);
    MSMapIndex::Header hd;
    if (strcasecmp(got_hex, r.sha) != 0) { err = "SHA-256 does not match: the download is damaged."; ok = false; }
    else if (!MSMapIndex::parseHeader(head, part->size, hd) || hd.total != r.size) { err = "The file is not a MeshSonar map pack."; ok = false; }
    else if (esp_partition_write(part, 0, head, HEAD) != ESP_OK) { err = "Flash write failed."; ok = false; }
  }
  free(head);
  if (ok) {
    prog = 100;
    snprintf(result, sizeof(result), "The %s map is on the radio.", r.name);
    const char* mine = MSMapNet::region();
    if (!mine || !mine[0]) MSMapNet::setRegion(r.slug);   // the overlays follow the map's region until the owner picks one
    Serial.printf("MAPDL %s written %u bytes\n", r.slug, (unsigned)r.size);
  } else {
    snprintf(result, sizeof(result), "Map download failed: %s No offline map until a download works.", err ? err : "unknown error.");
    Serial.printf("MAPDL %s failed: %s\n", r.slug, err ? err : "?");
  }
  st = IDLE;
  changed = true;
}

static void dl_task(void* arg) {
  MSTlsWdt::begin();
  bool gated = MSNetGate::take();
  int job = (int)(intptr_t)arg;
  if (job < 0) do_list(); else do_download(job);
  st = IDLE;
  set_text("");
  task = nullptr;
  if (gated) MSNetGate::give();
  MSTlsWdt::end();
  vTaskDelete(nullptr);
}

static bool start(int job) {
  if (task || st != IDLE) { snprintf(result, sizeof(result), "A map download is already running."); return false; }
  if (!MSWifi::connected()) { snprintf(result, sizeof(result), "No Wi-Fi: connect to a network first (Settings > Phone and Wi-Fi)."); return false; }
  if (MSWeb::busy()) { snprintf(result, sizeof(result), "A map pack is being uploaded from a computer."); return false; }
  if (MSHandoff::mapBusy()) { snprintf(result, sizeof(result), "A map pack is being loaded over Bluetooth."); return false; }
  size_t big = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  uint32_t stack = big >= 6144 + 2048 ? 6144 : 5120;
  if (big < stack + 1024) { snprintf(result, sizeof(result), "Not enough free memory right now (%u KB).", (unsigned)(big / 1024)); return false; }
  result[0] = 0;
  st = job < 0 ? LISTING : IDLE;   // DOWNLOADING is set once the download answered (the map keeps its pack until then)
  if (xTaskCreatePinnedToCore(dl_task, "msmapdl", stack, (void*)(intptr_t)job, 0, &task, 0) != pdPASS) {
    task = nullptr; st = IDLE;
    snprintf(result, sizeof(result), "Could not start the map download (memory).");
    return false;
  }
  return true;
}

bool fetchList() { return start(-1); }
bool install(int i) {
  if (!at(i)) { snprintf(result, sizeof(result), "Load the region list first."); return false; }
  return start(i);
}

void consoleStatus() {
  Serial.printf("MAPDL state=%d list=%d regions=%d progress=%d text=\"%s\" result=\"%s\" region=%s\n", (int)st, (int)list_ok,
                (int)n_regions, prog, state_text, result, MSMapNet::region());
}

}  // namespace MSMapDl
