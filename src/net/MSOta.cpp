// Firmware updates: MeshSonar feed check, HTTPS download into the inactive app slot, local upload (POST /update),
// rollback safety. See MSOta.h for the design. Only the other app slot is written; nvs, spiffs (MeshCore identity,
// contacts, settings, messages) and the maps partition are never touched.
#include "MSUplink.h"
#include "MSNetGate.h"
#include "MSTlsWdt.h"
#include "MSOta.h"
#include "MSWifi.h"
#include "MyMesh.h"            // FIRMWARE_VERSION (MeshCore core version) for the status line
#include <Preferences.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <esp_http_client.h>
#include <esp_heap_caps.h>
#include <esp_system.h>
#include <mbedtls/sha256.h>
#include <time.h>

extern "C" esp_err_t esp_crt_bundle_attach(void* conf);   // ESP-IDF bundle (Arduino's WiFiClientSecure shadows the header)

// Identity of this firmware inside the image. The update check scans every incoming image for it, so a file that is not
// MeshSonar firmware for this board is refused before it can be booted. The scanner takes its search prefix from this
// one string at run time, so the prefix appears exactly once in every image.
// Board id (marker) and feed folder per board: set in platformio.ini per board ([board_v4] / [board_v4_r8]).
#ifndef MS_FW_BOARD
#define MS_FW_BOARD "heltec_v4_touch"
#endif
#ifndef MS_FW_SLUG
#define MS_FW_SLUG "heltec-v4-touch"
#endif
// The V4 and the V4-R8 keep the words they have always sent; newer boards say their own name
#if defined(MS_BOARD_TDECK) || defined(MS_BOARD_M9)
#define MS_NOT_FOR_THIS "This is not MeshSonar firmware for this radio."
#define MS_FW_UA MS_FW_BOARD
#else
#define MS_NOT_FOR_THIS "This is not MeshSonar firmware for the Heltec V4 touch radio."
#define MS_FW_UA "heltec_v4_touch"
#endif
extern "C" {
__attribute__((used)) const char ms_fw_marker[] = "MSFW-ID:" MS_FW_BOARD ":" MS_FW_VERSION ";";
}

// Arduino-ESP32 marks a new image valid at boot unless this returns true; MSOta marks it valid itself after 60 s of UI.
extern "C" bool verifyRollbackLater() { return true; }

// Another module (browser approval on the web page) can let a request through without the code by defining this.
extern "C" bool ms_web_request_approved(WebServer* server) __attribute__((weak));

#ifndef FIRMWARE_VERSION
#define FIRMWARE_VERSION "?"
#endif

namespace MSOta {

static const char* FEED_BASE = "https://meshsonar.com/firmware/" MS_FW_SLUG "/";
static const uint32_t VALID_AFTER_MS = 60000;
static const size_t CHUNK = 4096;
static const uint32_t CHECK_EVERY_S = 86400;

// ------------------------------------------------------------------ state
static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
static volatile State st = IDLE;
static volatile int prog = 0;
static char state_text[96] = "";
static char result[160] = "";
static Offer* O = nullptr;          // PSRAM
static const Offer empty_offer = {};
static bool is_beta = false, auto_on = true;
static char feed_override[160] = "";
static char feed_buf[200] = "";
static TaskHandle_t task = nullptr;
static volatile bool banner_flag = false, ready_flag = false, recv_flag = false;
static uint32_t reboot_at = 0;
static uint32_t boot_ms = 0;
static bool inited = false;
static bool pending = false;        // running image is waiting to be marked good
static char running_label[8] = "";
static uint32_t last_chk_epoch = 0, last_auto_ms = 0;
static bool auto_tried = false;
static uint32_t bad_codes = 0, bad_until = 0;
static char ready_ver[24] = "";

static void* ps_alloc(size_t n) {
  void* p = heap_caps_calloc(1, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  return p ? p : heap_caps_calloc(1, n, MALLOC_CAP_8BIT);
}

static void set_text(const char* fmt, ...) {
  va_list ap; va_start(ap, fmt);
  char tmp[sizeof(state_text)];
  vsnprintf(tmp, sizeof(tmp), fmt, ap);
  va_end(ap);
  portENTER_CRITICAL(&mux); memcpy(state_text, tmp, sizeof(tmp)); portEXIT_CRITICAL(&mux);
}

// The outcome shown on the Updates page. "keep" also stores it, for after a restart; a passing problem is not stored.
static void put_result(bool keep, const char* fmt, va_list ap) {
  char tmp[sizeof(result)];
  vsnprintf(tmp, sizeof(tmp), fmt, ap);
  portENTER_CRITICAL(&mux); memcpy(result, tmp, sizeof(tmp)); portEXIT_CRITICAL(&mux);
  Preferences p;
  if (p.begin("msota", false)) { p.putString("result", keep ? tmp : ""); p.putString("result_fw", MS_FW_VERSION); p.end(); }
  Serial.printf("OTA %s\n", tmp);
}
static void save_result(const char* fmt, ...) { va_list ap; va_start(ap, fmt); put_result(true, fmt, ap); va_end(ap); }
static void show_result(const char* fmt, ...) { va_list ap; va_start(ap, fmt); put_result(false, fmt, ap); va_end(ap); }

State state() { return st; }
bool busy() { return st == CHECKING || st == DOWNLOADING || st == RECEIVING; }
int progress() { return prog; }
const char* stateText() { return state_text; }
const char* lastResult() { return result; }
const Offer& offer() { return O ? *O : empty_offer; }
bool beta() { return is_beta; }
bool autoCheck() { return auto_on; }
bool takeBanner() { if (banner_flag) { banner_flag = false; return true; } return false; }
bool takeReady() { if (ready_flag) { ready_flag = false; return true; } return false; }
bool takeReceiveStart() { if (recv_flag) { recv_flag = false; return true; } return false; }
const char* runningSlot() { return running_label; }
bool pendingVerify() { return pending; }
uint32_t validInSeconds() {
  if (!pending) return 0;
  uint32_t up = millis() - boot_ms;
  return up >= VALID_AFTER_MS ? 0 : (VALID_AFTER_MS - up + 999) / 1000;
}

const char* feedUrl() {
  if (feed_override[0]) return feed_override;
  snprintf(feed_buf, sizeof(feed_buf), "%s%s.json", FEED_BASE, is_beta ? "beta" : "stable");
  return feed_buf;
}

static void save_prefs() {
  Preferences p;
  if (!p.begin("msota", false)) return;
  p.putBool("beta", is_beta); p.putBool("auto", auto_on); p.putString("feed", feed_override);
  p.end();
}
void setBeta(bool on) { is_beta = on; save_prefs(); if (O) O->valid = false; }
void setAutoCheck(bool on) { auto_on = on; save_prefs(); }
void setFeedOverride(const char* url) {
  strncpy(feed_override, url ? url : "", sizeof(feed_override) - 1); feed_override[sizeof(feed_override) - 1] = 0;
  save_prefs(); if (O) O->valid = false;
}

// ------------------------------------------------------------------ versions: "1.2.3" or "1.2.3-beta.4"
static int vcmp(const char* a, const char* b) {
  for (int i = 0; i < 3; i++) {
    char* ea; char* eb;
    long x = strtol(a, &ea, 10), y = strtol(b, &eb, 10);
    a = ea; b = eb;
    if (x != y) return x < y ? -1 : 1;
    if (*a == '.') a++;
    if (*b == '.') b++;
  }
  bool pa = *a == '-', pb = *b == '-';
  if (!pa && !pb) return 0;
  if (!pa) return 1;     // a release is newer than any pre-release of the same number
  if (!pb) return -1;
  a++; b++;
  while (*a && *b && !isdigit((unsigned char)*a) && !isdigit((unsigned char)*b)) {
    if (*a != *b) return *a < *b ? -1 : 1;
    a++; b++;
  }
  long x = isdigit((unsigned char)*a) ? strtol(a, nullptr, 10) : -1, y = isdigit((unsigned char)*b) ? strtol(b, nullptr, 10) : -1;
  return x == y ? 0 : (x < y ? -1 : 1);
}

// ------------------------------------------------------------------ tiny flat-JSON reader (the feed is one flat object)
static const char* json_val(const char* js, const char* key) {
  char pat[24]; snprintf(pat, sizeof(pat), "\"%s\"", key);
  const char* p = js;
  while ((p = strstr(p, pat)) != nullptr) {
    const char* q = p + strlen(pat);
    while (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n') q++;
    if (*q == ':') { q++; while (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n') q++; return q; }
    p = q;
  }
  return nullptr;
}
static bool json_str(const char* js, const char* key, char* out, size_t n) {
  out[0] = 0;
  const char* q = json_val(js, key);
  if (!q || *q != '"') return false;
  q++;
  size_t o = 0;
  while (*q && *q != '"') {
    char c = *q++;
    if (c == '\\' && *q) {
      char e = *q++;
      if (e == 'n') c = '\n'; else if (e == 't') c = ' '; else if (e == 'r') continue;
      else if (e == 'u') {   // \uXXXX: keep ASCII, replace the rest with '?'
        unsigned v = 0; int k = 0;
        for (; k < 4 && isxdigit((unsigned char)*q); k++, q++) v = v * 16 + (isdigit((unsigned char)*q) ? *q - '0' : (tolower(*q) - 'a' + 10));
        c = v < 0x80 ? (char)v : '?';
      } else c = e;
    }
    if (o + 1 < n) out[o++] = c;
  }
  out[o] = 0;
  return *q == '"';
}
static bool json_num(const char* js, const char* key, uint32_t& v) {
  const char* q = json_val(js, key);
  if (!q) return false;
  if (*q == '"') q++;
  if (!isdigit((unsigned char)*q)) return false;
  v = (uint32_t)strtoul(q, nullptr, 10);
  return true;
}

// ------------------------------------------------------------------ the write path (shared by download and upload)
struct Writer {
  const esp_partition_t* part;
  esp_ota_handle_t h;
  bool open;
  size_t written, expected;
  mbedtls_sha256_context sha;
  uint8_t head[48]; size_t head_n; bool head_ok;
  char prefix[40]; int plen, match, vlen; bool in_ver, found;
  char ver[24], cand[24];
  char err[120];
};
static Writer* W = nullptr;

static bool w_fail(const char* msg) { if (W) snprintf(W->err, sizeof(W->err), "%s", msg); return false; }

static bool w_begin(size_t expected) {
  if (!W) W = (Writer*)ps_alloc(sizeof(Writer));
  if (!W) return false;
  memset(W, 0, sizeof(Writer));
  const esp_partition_t* running = esp_ota_get_running_partition();
  W->part = esp_ota_get_next_update_partition(nullptr);
  if (!W->part || W->part == running) return w_fail("This radio has no second app slot (partition table).");
  if (expected && expected > W->part->size) {
    snprintf(W->err, sizeof(W->err), "The file is larger than the app slot (%u KB).", (unsigned)(W->part->size / 1024));
    return false;
  }
  // while the other slot is being rewritten, never leave the boot pointer on it (an earlier "restart later" install)
  const esp_partition_t* boot = esp_ota_get_boot_partition();
  if (boot == W->part && running) esp_ota_set_boot_partition(running);
  esp_err_t e = esp_ota_begin(W->part, OTA_WITH_SEQUENTIAL_WRITES, &W->h);
  if (e != ESP_OK) { snprintf(W->err, sizeof(W->err), "Could not open the app slot (%s).", esp_err_to_name(e)); return false; }
  W->open = true;
  W->expected = expected;
  mbedtls_sha256_init(&W->sha);
  mbedtls_sha256_starts_ret(&W->sha, 0);
  const char* m = ms_fw_marker;            // "MSFW-ID:<board>:" = up to and including the second ':'
  int colons = 0, i = 0;
  for (; m[i] && i < (int)sizeof(W->prefix) - 1; i++) { W->prefix[i] = m[i]; if (m[i] == ':' && ++colons == 2) { i++; break; } }
  W->prefix[i] = 0; W->plen = i;
  return true;
}

static void w_scan(const uint8_t* b, size_t n) {
  for (size_t i = 0; i < n && !W->found; i++) {
    char c = (char)b[i];
    if (W->in_ver) {
      if (c == ';' && W->vlen > 0) { W->cand[W->vlen] = 0; strcpy(W->ver, W->cand); W->found = true; }
      else if (c >= 0x21 && c <= 0x7E && c != ';' && W->vlen < (int)sizeof(W->cand) - 1) { W->cand[W->vlen++] = c; continue; }
      W->in_ver = false; W->match = 0;
      if (W->found) return;
    }
    if (c == W->prefix[W->match]) {
      if (++W->match == W->plen) { W->in_ver = true; W->vlen = 0; W->match = 0; }
    } else {
      W->match = (c == W->prefix[0]) ? 1 : 0;   // the first prefix character appears nowhere else in it
    }
  }
}

static bool w_write(const uint8_t* b, size_t n) {
  if (!W || !W->open) return false;
  if (W->expected && W->written + n > W->expected) return w_fail("More data than the stated size.");
  if (W->written + n > W->part->size) return w_fail("The file is larger than the app slot.");
  if (!W->head_ok) {
    size_t take = n < sizeof(W->head) - W->head_n ? n : sizeof(W->head) - W->head_n;
    memcpy(W->head + W->head_n, b, take); W->head_n += take;
    if (W->head_n == sizeof(W->head)) {
      // esp_image_header_t: magic 0xE9 at 0, chip_id (uint16) at 12; esp_app_desc_t magic at 32 (after the first segment header)
      uint16_t chip = W->head[12] | (W->head[13] << 8);
      uint32_t desc = W->head[32] | (W->head[33] << 8) | (W->head[34] << 16) | ((uint32_t)W->head[35] << 24);
      if (W->head[0] != 0xE9) return w_fail("Not an ESP32 firmware image (.bin). Use the app file, not a merged or .elf file.");
      if (chip != 0x0009) return w_fail("This firmware is for a different chip (not ESP32-S3).");
      if (desc != 0xABCD5432) return w_fail("Not an ESP-IDF application image.");
      W->head_ok = true;
    }
  }
  mbedtls_sha256_update_ret(&W->sha, b, n);
  w_scan(b, n);
  esp_err_t e = esp_ota_write(W->h, b, n);
  if (e != ESP_OK) { snprintf(W->err, sizeof(W->err), "Flash write failed (%s).", esp_err_to_name(e)); return false; }
  W->written += n;
  if (W->expected) prog = (int)(W->written * 100 / W->expected);
  return true;
}

static void w_abort() {
  if (W && W->open) { esp_ota_abort(W->h); W->open = false; mbedtls_sha256_free(&W->sha); }
}

static bool hex64(const char* s) {
  if (!s || strlen(s) != 64) return false;
  for (int i = 0; i < 64; i++) if (!isxdigit((unsigned char)s[i])) return false;
  return true;
}

// size, header, marker, SHA-256, then the IDF image check (esp_ota_end); on success the next boot starts the new image
static bool w_finish(const char* want_sha, bool force) {
  if (!W || !W->open) return false;
  uint8_t d[32];
  mbedtls_sha256_finish_ret(&W->sha, d);
  mbedtls_sha256_free(&W->sha);
  char got[65];
  for (int i = 0; i < 32; i++) sprintf(got + i * 2, "%02x", d[i]);
  bool ok = true;
  if (W->expected && W->written != W->expected) { snprintf(W->err, sizeof(W->err), "Incomplete: %u of %u bytes arrived.", (unsigned)W->written, (unsigned)W->expected); ok = false; }
  else if (!W->head_ok) { w_fail("The file is too small to be firmware."); ok = false; }
  else if (want_sha && *want_sha && strcasecmp(want_sha, got) != 0) { w_fail("SHA-256 does not match: the file is damaged or not the one in the feed."); ok = false; }
  else if (!W->found && !force) { w_fail(MS_NOT_FOR_THIS); ok = false; }
  if (!ok) { esp_ota_abort(W->h); W->open = false; return false; }
  esp_err_t e = esp_ota_end(W->h);
  W->open = false;
  if (e != ESP_OK) {
    snprintf(W->err, sizeof(W->err), e == ESP_ERR_OTA_VALIDATE_FAILED ? "The firmware image failed its check (damaged file)." : "Could not finish the write (%s).", esp_err_to_name(e));
    return false;
  }
  e = esp_ota_set_boot_partition(W->part);
  if (e != ESP_OK) { snprintf(W->err, sizeof(W->err), "Could not select the new firmware (%s).", esp_err_to_name(e)); return false; }
  Preferences p;
  if (p.begin("msota", false)) {
    p.putString("pend_ver", W->found ? W->ver : "(not MeshSonar)");
    p.putString("pend_part", W->part->label);
    p.putString("from_ver", MS_FW_VERSION);
    p.end();
  }
  Serial.printf("OTA image ok: %u bytes into %s, version %s, sha256 %s\n", (unsigned)W->written, W->part->label, W->found ? W->ver : "?", got);
  return true;
}

// ------------------------------------------------------------------ HTTPS
static esp_http_client_handle_t http_open(const char* url, int& status, int& len) {
  esp_http_client_config_t cfg = {};
  cfg.url = url;
  cfg.crt_bundle_attach = esp_crt_bundle_attach;
  cfg.timeout_ms = 20000;
  cfg.buffer_size = 1536;
  cfg.buffer_size_tx = 768;
  cfg.user_agent = "MeshSonar-FW/" MS_FW_VERSION " (" MS_FW_UA ")";
  esp_http_client_handle_t c = esp_http_client_init(&cfg);
  if (!c) return nullptr;
  for (int hop = 0; hop < 4; hop++) {
    esp_err_t e = esp_http_client_open(c, 0);
    if (e != ESP_OK) { Serial.printf("OTA http open failed: %s\n", esp_err_to_name(e)); esp_http_client_cleanup(c); status = -1; return nullptr; }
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

static void do_check(bool quiet) {
  set_text("Checking %s...", is_beta ? "beta" : "stable");
  Offer* t = (Offer*)ps_alloc(sizeof(Offer));
  char* buf = (char*)ps_alloc(4097);
  if (!O) O = (Offer*)ps_alloc(sizeof(Offer));
  if (!t || !buf || !O) { save_result("Check failed: not enough memory."); free(t); free(buf); return; }
  int status = 0, len = 0;
  esp_http_client_handle_t c = http_open(feedUrl(), status, len);
  if (!c) { save_result(status == -2 ? "Check failed: too many redirects." : "Check failed: could not reach MeshSonar."); free(t); free(buf); return; }
  int n = 0;
  if (status == 200) {
    while (n < 4096) { int r = esp_http_client_read(c, buf + n, 4096 - n); if (r <= 0) break; n += r; }
  }
  buf[n] = 0;
  esp_http_client_close(c); esp_http_client_cleanup(c);
  if (status != 200) { save_result("Check failed: the update feed answered HTTP %d.", status); free(t); free(buf); return; }

  bool http_ok = strncmp(feedUrl(), "http://", 7) == 0;   // a test feed on the local network may use plain http
  json_str(buf, "channel", t->channel, sizeof(t->channel));
  json_str(buf, "version", t->version, sizeof(t->version));
  json_str(buf, "url", t->url, sizeof(t->url));
  json_str(buf, "sha256", t->sha256, sizeof(t->sha256));
  json_str(buf, "notes", t->notes, sizeof(t->notes));
  json_str(buf, "min_version", t->min_version, sizeof(t->min_version));
  json_num(buf, "build", t->build);
  json_num(buf, "size", t->size);
  free(buf);
  for (char* s = t->sha256; *s; s++) *s = tolower(*s);
  const esp_partition_t* next = esp_ota_get_next_update_partition(nullptr);
  const char* bad = nullptr;
  if (!t->version[0]) bad = "no version";
  else if (!(strncmp(t->url, "https://", 8) == 0 || (http_ok && strncmp(t->url, "http://", 7) == 0))) bad = "bad download link";
  else if (!hex64(t->sha256)) bad = "no SHA-256";
  else if (!t->size || (next && t->size > next->size)) bad = "bad size";
  if (bad) { save_result("Check failed: the update feed is not valid (%s).", bad); free(t); return; }
  t->newer = vcmp(t->version, MS_FW_VERSION) > 0;
  t->allowed = !t->min_version[0] || vcmp(MS_FW_VERSION, t->min_version) >= 0;
  t->checked_at = millis();
  t->valid = true;
  if (!t->channel[0]) strcpy(t->channel, is_beta ? "beta" : "stable");
  portENTER_CRITICAL(&mux); memcpy(O, t, sizeof(Offer)); portEXIT_CRITICAL(&mux);
  free(t);

  time_t now = time(nullptr);
  last_chk_epoch = now > 1700000000 ? (uint32_t)now : 0;
  Preferences p;
  if (p.begin("msota", false)) { p.putUInt("last_chk", last_chk_epoch); p.end(); }
  if (O->newer && !O->allowed) save_result("MeshSonar %s (%s) needs %s first: install it with the USB web flasher.", O->version, O->channel, O->min_version);
  else if (O->newer) save_result("MeshSonar %s (%s) is available.", O->version, O->channel);
  else save_result("This radio is up to date (%s is the newest %s).", O->version, O->channel);
  if (quiet && O->newer && O->allowed) banner_flag = true;
}

static void do_install(bool force) {
  if (!O || !O->valid) { save_result("Install: check for updates first."); return; }
  char* url = (char*)ps_alloc(sizeof(O->url));
  uint8_t* buf = (uint8_t*)ps_alloc(CHUNK);
  if (!url || !buf) { save_result("Install failed: not enough memory."); free(url); free(buf); return; }
  strcpy(url, O->url);
  char want[65]; strcpy(want, O->sha256);
  char ver[24]; strcpy(ver, O->version);
  uint32_t size = O->size;
  set_text("Connecting...");
  int status = 0, len = 0;
  esp_http_client_handle_t c = http_open(url, status, len);
  free(url);
  if (!c) { save_result("Install failed: could not reach the download."); free(buf); return; }
  if (status != 200) { save_result("Install failed: the download answered HTTP %d.", status); esp_http_client_close(c); esp_http_client_cleanup(c); free(buf); return; }
  if (len > 0 && (uint32_t)len != size) { save_result("Install failed: the download is %d bytes, the feed says %u.", len, (unsigned)size); esp_http_client_close(c); esp_http_client_cleanup(c); free(buf); return; }
  if (!w_begin(size)) { save_result("Install failed: %s", W ? W->err : "no memory"); esp_http_client_close(c); esp_http_client_cleanup(c); free(buf); return; }
  set_text("Downloading MeshSonar %s...", ver);
  bool ok = true;
  uint32_t last_log = 0;
  while (W->written < size) {
    int r = esp_http_client_read(c, (char*)buf, CHUNK);
    if (r < 0) { w_fail("The connection dropped during the download."); ok = false; break; }
    if (r == 0) {
      if (esp_http_client_is_complete_data_received(c)) break;
      w_fail("The download stopped early."); ok = false; break;
    }
    if (!w_write(buf, (size_t)r)) { ok = false; break; }
    if (millis() - last_log > 5000) { last_log = millis(); Serial.printf("OTA download %d%%\n", prog); }
  }
  esp_http_client_close(c); esp_http_client_cleanup(c);
  free(buf);
  if (ok) { set_text("Checking the new firmware..."); ok = w_finish(want, force); }
  else w_abort();
  if (!ok) { save_result("Install failed: %s", W->err); return; }
  prog = 100;
  save_result("MeshSonar %s is installed. Restart to use it.", W->found ? W->ver : ver);
  snprintf(ready_ver, sizeof(ready_ver), "%s", W->found ? W->ver : ver);
  st = READY;
  ready_flag = true;
}

enum Job { J_CHECK = 1, J_CHECK_QUIET, J_INSTALL, J_INSTALL_FORCE };
static void ota_task(void* arg) {
  MSTlsWdt::begin();   // see MSTlsWdt.h
  bool gated = MSNetGate::take();   // one background HTTPS job at a time (internal RAM)
  Job j = (Job)(intptr_t)arg;
  if (j == J_CHECK || j == J_CHECK_QUIET) do_check(j == J_CHECK_QUIET);
  else do_install(j == J_INSTALL_FORCE);
  if (st == CHECKING || st == DOWNLOADING) st = IDLE;
  set_text("");
  task = nullptr;
  if (gated) MSNetGate::give();
  MSTlsWdt::end();
  MSUplink::jobEnd();
  vTaskDelete(nullptr);
}

// a job waiting for the MeshSonar uplink to hand back its RAM (MSUplink::makeRoom closes it off the main loop)
static int room_job = -1; static uint32_t room_since = 0;
static bool start_job(Job j) {
  if (busy() || task) return false;
  if (st == REBOOTING) return false;
  if (!MSWifi::connected()) { show_result("No Wi-Fi: connect to a network first (Settings > Phone and Wi-Fi)."); return false; }
  // TLS buffers go to PSRAM (MSUplink sets the mbedTLS allocator); the task stack must be internal RAM (it writes flash)
  if (!MSUplink::makeRoom(6144 + 2048)) {   // started from loop() once the RAM is back, or tried anyway after the wait
    if (room_job < 0) room_since = millis();
    room_job = (int)j;
    if (millis() - room_since < (MSUplink::roomComing() ? 30000 : 10000)) { set_text("Waiting for free memory..."); return true; }
  }
  room_job = -1;
  set_text("");
  size_t big = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  uint32_t stack = big >= 6144 + 2048 ? 6144 : 5120;
  if (big < stack + 1024) { show_result("Not enough free memory right now (%u KB). Turn off sharing or Bluetooth and try again.", (unsigned)(big / 1024)); return false; }
  prog = 0;
  st = (j == J_CHECK || j == J_CHECK_QUIET) ? CHECKING : DOWNLOADING;
  MSUplink::jobStart();
  if (xTaskCreatePinnedToCore(ota_task, "msota", stack, (void*)(intptr_t)j, 0,   /* idle priority: long TLS handshakes must not starve the CPU 0 idle task (task watchdog) */ &task, 0) != pdPASS) {
    MSUplink::jobEnd(); task = nullptr; st = IDLE;
    show_result("Could not start the update task (memory).");
    return false;
  }
  return true;
}

bool checkNow(bool quiet) { return start_job(quiet ? J_CHECK_QUIET : J_CHECK); }
bool install(bool force) {
  if (!O || !O->valid) { save_result("Check for updates first."); return false; }
  if (!force && !O->newer) { save_result("This radio already has %s or newer.", O->version); return false; }
  if (!force && !O->allowed) { save_result("MeshSonar %s needs %s first: use the USB web flasher.", O->version, O->min_version); return false; }
  return start_job(force ? J_INSTALL_FORCE : J_INSTALL);
}

void restartNow() {
  if (busy()) return;
  st = REBOOTING;
  set_text("Restarting...");
  reboot_at = millis() + 800;
  if (!reboot_at) reboot_at = 1;
}

// ------------------------------------------------------------------ local upload: POST /update (multipart .bin)
static WebServer* srv = nullptr;
static bool up_reject = false, up_force = false;
static int up_code = 400;
static char up_msg[160] = "No file received.";
static char up_sha[65] = "";

static bool authorized(WebServer& s) {
  if (ms_web_request_approved && ms_web_request_approved(&s)) return true;
  const char* want = MSWeb::code();
  if (!want || strlen(want) != 6) return false;
  if (bad_until && (int32_t)(millis() - bad_until) < 0) return false;
  if (s.arg("code") == String(want)) { bad_codes = 0; return true; }
  if (++bad_codes >= 5) { bad_codes = 0; bad_until = millis() + 60000; }
  return false;
}

static void handle_update_upload() {
  HTTPUpload& up = srv->upload();
  if (up.status == UPLOAD_FILE_START) {
    up_reject = false; up_force = false; up_code = 400; up_sha[0] = 0;
    snprintf(up_msg, sizeof(up_msg), "No file received.");
    if (bad_until && (int32_t)(millis() - bad_until) < 0) {
      up_reject = true; up_code = 429; snprintf(up_msg, sizeof(up_msg), "Too many wrong codes. Wait a minute and try again."); return;
    }
    if (!authorized(*srv)) { up_reject = true; up_code = 403; snprintf(up_msg, sizeof(up_msg), "Wrong code. Use the code shown on the radio's screen."); return; }
    if (busy() || st == REBOOTING) { up_reject = true; up_code = 409; snprintf(up_msg, sizeof(up_msg), "The radio is busy with another update."); return; }
    String sha = srv->arg("sha256");
    if (sha.length()) {
      if (!hex64(sha.c_str())) { up_reject = true; snprintf(up_msg, sizeof(up_msg), "sha256 must be 64 hex characters."); return; }
      strcpy(up_sha, sha.c_str());
    }
    up_force = srv->arg("force") == "1";
    size_t expected = (size_t)srv->arg("size").toInt();
    if (!w_begin(expected)) { up_reject = true; snprintf(up_msg, sizeof(up_msg), "%s", W ? W->err : "Not enough memory."); return; }
    prog = 0; st = RECEIVING; recv_flag = true;
    set_text("Receiving firmware from %s...", srv->client().remoteIP().toString().c_str());
    Serial.printf("OTA upload started (%u bytes stated)\n", (unsigned)expected);
  } else if (up.status == UPLOAD_FILE_WRITE) {
    if (up_reject) return;
    if (!w_write(up.buf, up.currentSize)) {
      up_reject = true;
      snprintf(up_msg, sizeof(up_msg), "%s", W->err);
      w_abort(); st = IDLE; set_text("");
      save_result("Upload refused: %s", up_msg);
    }
  } else if (up.status == UPLOAD_FILE_END) {
    if (up_reject) return;
    set_text("Checking the new firmware...");
    if (w_finish(up_sha, up_force)) {
      prog = 100; up_code = 200;
      snprintf(up_msg, sizeof(up_msg), "Done: %u KB checked and installed (MeshSonar %s). The radio restarts now.", (unsigned)(W->written / 1024), W->found ? W->ver : "?");
      save_result("Installed MeshSonar %s from a computer. Restarting...", W->found ? W->ver : "?");
      st = REBOOTING; set_text("Restarting into the new firmware...");
      reboot_at = millis() + 3000;
    } else {
      snprintf(up_msg, sizeof(up_msg), "%s", W->err);
      st = IDLE; set_text("");
      save_result("Upload refused: %s", up_msg);
    }
  } else if (up.status == UPLOAD_FILE_ABORTED) {
    if (up_reject) return;
    w_abort(); st = IDLE; set_text("");
    snprintf(up_msg, sizeof(up_msg), "Upload stopped. Nothing was changed; send the file again.");
    save_result("%s", up_msg);
  }
}

static void handle_update_done() {
  srv->send(up_code, "text/plain; charset=utf-8", up_msg);
  up_code = 400; snprintf(up_msg, sizeof(up_msg), "No file received.");
}

static void handle_update_status() {
  char out[600];
  const Offer& o = offer();
  snprintf(out, sizeof(out),
    "{\"firmware\":\"%s\",\"meshcore\":\"%s\",\"slot\":\"%s\",\"pending_verify\":%s,\"state\":%d,\"progress\":%d,"
    "\"channel\":\"%s\",\"offer\":\"%s\",\"result\":\"",
    MS_FW_VERSION, FIRMWARE_VERSION, running_label, pending ? "true" : "false", (int)st, prog,
    is_beta ? "beta" : "stable", o.valid ? o.version : "");
  size_t n = strlen(out);
  for (const char* r = result; *r && n < sizeof(out) - 4; r++) { if (*r == '"' || *r == '\\') out[n++] = '\\'; out[n++] = *r; }
  out[n] = 0;
  strlcat(out, "\"}", sizeof(out));
  srv->send(200, "application/json", out);
}

static const char PAGE[] PROGMEM = R"HTML(<!doctype html><html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1"><title>MeshSonar firmware update</title>
<style>
body{margin:0;background:#0A0E13;color:#E3E8EE;font:15px/1.45 system-ui,-apple-system,Segoe UI,sans-serif}
main{max-width:560px;margin:0 auto;padding:24px 18px}h1{font-size:22px;margin:0 0 4px}a{color:#FF7A00}
.muted{color:#8D98A6}.card{background:#11161D;border:1px solid #222B36;border-radius:10px;padding:16px;margin:16px 0}
label{display:block;margin:10px 0 4px;color:#8D98A6}input{font:inherit;color:#E3E8EE;background:#18202A;border:1px solid #5E6B7A;border-radius:8px;padding:9px;width:100%;box-sizing:border-box}
button{font:inherit;font-weight:600;margin-top:14px;background:#FF7A00;color:#1A0B00;border:0;border-radius:8px;padding:10px 18px;cursor:pointer}
progress{width:100%;height:14px;margin-top:12px}#msg{margin-top:10px}
</style></head><body><main>
<h1>Firmware update</h1><div class="muted">This radio runs MeshSonar %VER%. Settings, contacts, messages and maps are kept.</div>
<div class="card"><b>Install a firmware file</b>
<p class="muted">Choose the app file <code>meshsonar-)HTML" MS_FW_SLUG R"HTML(-&lt;version&gt;.bin</code> from <a href="https://meshsonar.com/firmware/)HTML" MS_FW_SLUG R"HTML(/">meshsonar.com/firmware</a>. The radio checks it, restarts into it, and goes back to the old firmware by itself if the new one does not start.</p>
<label for="code">Code shown on the radio's screen</label><input id="code" inputmode="numeric" maxlength="6" autocomplete="off">
<label for="file">Firmware file (.bin)</label><input id="file" type="file" accept=".bin">
<label for="sha">SHA-256 (optional, from the release page)</label><input id="sha" maxlength="64" autocomplete="off">
<button id="go">Install</button><progress id="bar" max="100" value="0" hidden></progress><div id="msg"></div></div>
<p class="muted"><a href="/">Back to the radio's page</a></p>
</main><script>
document.getElementById('go').onclick=function(){
 var f=document.getElementById('file').files[0],c=document.getElementById('code').value.trim(),s=document.getElementById('sha').value.trim(),m=document.getElementById('msg'),b=document.getElementById('bar');
 if(!f){m.textContent='Choose a file first.';return}
 var fd=new FormData();fd.append('firmware',f,f.name);
 var x=new XMLHttpRequest();x.open('POST','/update?code='+encodeURIComponent(c)+'&size='+f.size+(s?'&sha256='+encodeURIComponent(s):''));
 b.hidden=false;b.value=0;m.textContent='Sending...';
 x.upload.onprogress=function(e){if(e.lengthComputable)b.value=Math.round(e.loaded*100/e.total)};
 x.onload=function(){m.textContent=x.responseText};x.onerror=function(){m.textContent='Upload failed: connection lost. Nothing was changed.'};
 x.send(fd)};
</script></body></html>)HTML";

static void handle_update_page() {
  String p = FPSTR(PAGE);
  p.replace("%VER%", MS_FW_VERSION);
  srv->send(200, "text/html; charset=utf-8", p);
}

void registerRoutes(WebServer& server) {
  srv = &server;
  server.on("/update", HTTP_GET, handle_update_page);
  server.on("/update", HTTP_POST, handle_update_done, handle_update_upload);
  server.on("/update/status", HTTP_GET, handle_update_status);
}

// ------------------------------------------------------------------ boot, rollback, daily check
static void init() {
  boot_ms = millis();
  Preferences p;
  String pend_ver, pend_part, from_ver;
  if (p.begin("msota", true)) {
    is_beta = p.getBool("beta", false);
    auto_on = false;   // no daily check or banner: Settings > Device > Updates > Check now only (Andy, 2026-11-29: tools, not fluff)
    String f = p.getString("feed", "");
    strncpy(feed_override, f.c_str(), sizeof(feed_override) - 1);
    String r = p.getString("result", "");
    // stored by another version (installed over USB since): "up to date (2.4.6 is the newest)" on 2.4.11 misleads
    if (p.getString("result_fw", "") != MS_FW_VERSION) r = "";
    strncpy(result, r.c_str(), sizeof(result) - 1);
    pend_ver = p.getString("pend_ver", "");
    pend_part = p.getString("pend_part", "");
    from_ver = p.getString("from_ver", "");
    last_chk_epoch = p.getUInt("last_chk", 0);
    p.end();
  }
  const esp_partition_t* running = esp_ota_get_running_partition();
  if (running) strncpy(running_label, running->label, sizeof(running_label) - 1);
  esp_ota_img_states_t s;
  if (running && esp_ota_get_state_partition(running, &s) == ESP_OK && s == ESP_OTA_IMG_PENDING_VERIFY) pending = true;
  if (pend_part.length()) {
    if (pend_part == running_label) {
      if (pending) save_result("Started MeshSonar %s. It is marked good after 1 minute; until then a restart goes back to %s.", MS_FW_VERSION, from_ver.c_str());
      else save_result("Updated to MeshSonar %s.", MS_FW_VERSION);
    } else {
      save_result("The update to %s did not start, so the radio went back to %s.", pend_ver.c_str(), MS_FW_VERSION);
    }
    if (!pending && p.begin("msota", false)) { p.remove("pend_ver"); p.remove("pend_part"); p.remove("from_ver"); p.end(); }
  }
  Serial.printf("OTA running %s (MeshSonar %s, MeshCore %s)%s, feed %s\n", running_label, MS_FW_VERSION, FIRMWARE_VERSION,
                pending ? ", pending verify" : "", feedUrl());
}

static bool check_due() {
  time_t now = time(nullptr);
  if (now > 1700000000 && last_chk_epoch) return (uint32_t)now - last_chk_epoch >= CHECK_EVERY_S;
  if (!auto_tried) return true;
  return millis() - last_auto_ms >= CHECK_EVERY_S * 1000UL;
}

void loop() {
  if (!inited) { inited = true; init(); }
  uint32_t now = millis();
  if (pending && now - boot_ms >= VALID_AFTER_MS) {
    esp_err_t e = esp_ota_mark_app_valid_cancel_rollback();
    pending = false;
    Preferences p;
    if (p.begin("msota", false)) { p.remove("pend_ver"); p.remove("pend_part"); p.remove("from_ver"); p.end(); }
    if (e == ESP_OK) save_result("Updated to MeshSonar %s. It ran well for 1 minute and is kept.", MS_FW_VERSION);
    else Serial.printf("OTA mark valid failed: %s\n", esp_err_to_name(e));
  }
  if (room_job >= 0 && st == IDLE && !task) start_job((Job)room_job);
  if (st == REBOOTING && reboot_at && (int32_t)(now - reboot_at) >= 0) {
    Serial.println("OTA restarting");
    Serial.flush();
    esp_restart();
  }
  // once a day on Wi-Fi (not in the first 3 minutes after boot, and at most one try an hour if the check fails)
  if (auto_on && st == IDLE && MSWifi::connected() && now - boot_ms > 180000 && check_due()) {
    static uint32_t last_try = 0;
    if (!last_try || now - last_try > 3600000UL) {
      last_try = now;
      auto_tried = true; last_auto_ms = now;
      checkNow(true);
    }
  }
}

// ------------------------------------------------------------------ Bluetooth upload (MSHandoff file transfer)
const char* readyVersion() { return ready_ver[0] ? ready_ver : offer().version; }

bool bleBegin(uint32_t size, const uint8_t sha256[32], char* err, size_t n) {
  if (busy() || task || st == REBOOTING) { snprintf(err, n, "The radio is busy with another update."); return false; }
  if (!w_begin(size)) { snprintf(err, n, "%s", W ? W->err : "Not enough memory."); return false; }
  for (int i = 0; i < 32; i++) sprintf(up_sha + i * 2, "%02x", sha256[i]);
  prog = 0; st = RECEIVING;
  set_text("Receiving firmware over Bluetooth...");
  Serial.printf("OTA Bluetooth upload started (%u bytes)\n", (unsigned)size);
  return true;
}

bool bleWrite(const uint8_t* b, size_t len, char* err, size_t n) {
  if (st != RECEIVING || !W || !W->open) { snprintf(err, n, "No firmware upload is open."); return false; }
  if (w_write(b, len)) return true;
  snprintf(err, n, "%s", W->err);
  w_abort(); st = IDLE; set_text("");
  save_result("Bluetooth upload refused: %s", err);
  return false;
}

bool bleFinish(bool restart, char* err, size_t n) {
  if (st != RECEIVING || !W || !W->open) { snprintf(err, n, "No firmware upload is open."); return false; }
  set_text("Checking the new firmware...");
  if (!w_finish(up_sha, false)) {
    snprintf(err, n, "%s", W->err);
    st = IDLE; set_text("");
    save_result("Bluetooth upload refused: %s", err);
    return false;
  }
  prog = 100;
  snprintf(ready_ver, sizeof(ready_ver), "%s", W->found ? W->ver : "?");
  if (restart) {
    save_result("Installed MeshSonar %s over Bluetooth. Restarting...", ready_ver);
    st = REBOOTING; set_text("Restarting into the new firmware...");
    reboot_at = millis() + 3000;
  } else {
    save_result("MeshSonar %s is installed (over Bluetooth). Restart to use it.", ready_ver);
    set_text("");
    st = READY; ready_flag = true;
  }
  return true;
}

void bleAbort() {
  if (st != RECEIVING) return;
  w_abort(); st = IDLE; set_text("");
  save_result("Bluetooth upload stopped. Nothing was changed; send the file again.");
}

// ------------------------------------------------------------------ console
void console(const char* arg) {
  char a[180] = "";
  if (arg) { strncpy(a, arg, sizeof(a) - 1); }
  char* rest = strchr(a, ' ');
  if (rest) { *rest++ = 0; while (*rest == ' ') rest++; }
  if (!a[0] || strcmp(a, "status") == 0) {
    const Offer& o = offer();
    const esp_partition_t* boot = esp_ota_get_boot_partition();
    const esp_partition_t* bad = esp_ota_get_last_invalid_partition();
    static const char* names[] = { "idle", "checking", "downloading", "receiving", "ready", "rebooting" };
    Serial.printf("OTA fw=%s meshcore=%s running=%s boot=%s pending_verify=%d valid_in=%us last_invalid=%s\n",
      MS_FW_VERSION, FIRMWARE_VERSION, running_label, boot ? boot->label : "?", pending, (unsigned)validInSeconds(), bad ? bad->label : "none");
    Serial.printf("OTA state=%s progress=%d channel=%s auto=%d feed=%s\n", names[(int)st], prog, is_beta ? "beta" : "stable", auto_on, feedUrl());
    if (o.valid) Serial.printf("OTA offer %s build=%u size=%u newer=%d allowed=%d min=%s sha256=%s url=%s\n", o.version, (unsigned)o.build,
                               (unsigned)o.size, o.newer, o.allowed, o.min_version[0] ? o.min_version : "-", o.sha256, o.url);
    Serial.printf("OTA text=\"%s\" result=\"%s\"\n", state_text, result);
  } else if (strcmp(a, "check") == 0) {
    Serial.println(checkNow(false) ? "OK ota check started" : "ERR ota check (busy or no Wi-Fi; see ota status)");
  } else if (strcmp(a, "install") == 0) {
    bool force = rest && strcmp(rest, "force") == 0;
    Serial.println(install(force) ? "OK ota install started" : "ERR ota install (see ota status)");
  } else if (strcmp(a, "channel") == 0 && rest) {
    setBeta(strcmp(rest, "beta") == 0);
    Serial.printf("OK ota channel %s feed=%s\n", is_beta ? "beta" : "stable", feedUrl());
  } else if (strcmp(a, "auto") == 0 && rest) {
    setAutoCheck(strcmp(rest, "on") == 0);
    Serial.printf("OK ota auto %d\n", auto_on);
  } else if (strcmp(a, "feed") == 0) {
    setFeedOverride(rest && strcmp(rest, "default") != 0 ? rest : "");
    Serial.printf("OK ota feed %s\n", feedUrl());
  } else if (strcmp(a, "restart") == 0) {
    restartNow();
    Serial.println("OK ota restart");
  } else if (strcmp(a, "valid") == 0) {
    if (pending) { boot_ms = millis() - VALID_AFTER_MS; Serial.println("OK ota marking valid now"); }
    else Serial.println("OK ota nothing pending");
  } else {
    Serial.println("ERR ota: status | check | install [force] | channel stable|beta | auto on|off | feed URL|default | restart | valid");
  }
}

}  // namespace MSOta
