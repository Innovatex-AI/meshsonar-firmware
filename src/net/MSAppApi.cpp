// MeshSonar local app API. See MSAppApi.h for the outline and docs/APP-INTEGRATION.md for the reference.
//
// Threads: the route handlers run in the web server task (MSWeb.cpp, core 0, 4 KB stack: keep locals small, buffers in PSRAM).
// Anything owned by the UI loop (MSUplink, MSOta, MSCmd, the UI settings, the radio's key) is reached through
// ONE handed-over call that the UI loop runs in serviceUI() (lock-then-check timeout rule, see run_ui below).
// Tokens, challenges and the approval request are guarded by this file's own mutex.
// Over Bluetooth (2.4.6) the same handlers run on the UI loop itself, one request at a time (btFrame, bt_service): the
// Bluetooth link is paired with the radio's PIN, so it needs no token. api_mtx keeps the two tasks out of each other's way.
#include "MSAppApi.h"
#include "MSMdns.h"
#include "MSWifi.h"
#include "MSJOut.h"
#include "MSUplink.h"
#include "MSJournal.h"
#include "MSOta.h"
#include "MSToken.h"
#include "MSMapIndex.h"
#include "MSCmd.h"
#include "MSAppHooks.h"
#include "MSUIPriv.h"
#include "MSJson.h"
#include "MSApiFrames.h"
#ifdef MS_TDECK_UI
#include "MSUIPeople.h"
#endif
#include <WiFi.h>
#include <WebServer.h>
#include <SPIFFS.h>
#include <Preferences.h>
#include <SHA256.h>
#include <esp_partition.h>
#include <esp_random.h>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <time.h>
#include <new>

using MSWeb::JOut;
using MSWeb::hexOf;
using MSWeb::hexTo;

namespace MSAppApi {

// ================================================================== state
static const int MAX_TOK = 4, MAX_CH = 4;
static const uint32_t CH_TTL_MS = 120000, ASK_TTL_MS = 65000;

struct Tok { uint8_t h[16]; char app[24]; uint32_t created; uint8_t via; uint8_t pad[3]; };   // saved (via 0 signed, 1 approved, 2 console)
struct Ch { bool active; uint32_t ip, started; char nonce[33]; char app_nonce[33]; char app[24]; };
struct Ask { bool active; uint8_t state; uint32_t ip, started; char n[17]; char app[24]; char tok[33]; };   // state 0 wait 1 yes 2 no 3 locked

static SemaphoreHandle_t mtx = nullptr;
struct Lock { Lock() { xSemaphoreTakeRecursive(mtx, portMAX_DELAY); } ~Lock() { xSemaphoreGiveRecursive(mtx); } };
static Tok* toks = nullptr; static int ntok = 0;
static uint32_t* tok_seen = nullptr;    // millis() of the last request per token (RAM only)
static Ch* chs = nullptr;
static Ask* ask = nullptr;
static int pair_fails = 0; static uint32_t pair_lock_until = 0;
static int pin_fails = 0; static uint32_t pin_lock_until = 0;
static char key_hex[65] = "", key_lc[65] = "", host_label[24] = "";
static WebServer* srv = nullptr;

static void* ps_alloc(size_t n) { void* p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); if (!p) p = malloc(n); return p; }
static uint32_t rtc_now() { time_t t = time(nullptr); return t > 1700000000 ? (uint32_t)t : 0; }
static void random_hex(char* out, int bytes) {   // bytes <= 16, lower-case
  uint8_t b[16];
  for (int i = 0; i < bytes; i += 4) { uint32_t r = esp_random(); memcpy(b + i, &r, (bytes - i) < 4 ? (bytes - i) : 4); }
  hexOf(b, bytes, out);
  for (char* p = out; *p; p++) *p = tolower(*p);
}
static void tok_hash(const char* tok, uint8_t out[16]) {
  SHA256 h; uint8_t d[32]; h.update("msapp-token:", 12); h.update(tok, 32); h.finalize(d, 32); memcpy(out, d, 16);
}
static bool locked_out(uint32_t until) { return until && (int32_t)(until - millis()) > 0; }

static void save_tokens() {
  Preferences p;
  if (!p.begin("msapp", false)) return;
  if (ntok) p.putBytes("tok", toks, sizeof(Tok) * ntok); else p.remove("tok");
  p.end();
}

struct Ctx {                // one call: filled by a handler, run on the UI loop
  char a[6][96];            // request values
  long n[4];
  int status;
  JOut o;
};
static Ctx* cx = nullptr;
static SemaphoreHandle_t call_mtx = nullptr, call_done = nullptr;
static SemaphoreHandle_t api_mtx = nullptr;                              // held while a handler runs (web task or UI loop)
static const SemaphoreHandle_t once = xSemaphoreCreateMutex();           // the web task and the UI loop can both come first
static volatile bool ready = false;

static void set_up();
static void ensure() {
  if (ready) return;
  xSemaphoreTake(once, portMAX_DELAY);
  if (!ready) { set_up(); ready = true; }
  xSemaphoreGive(once);
}
static void set_up() {
  mtx = xSemaphoreCreateRecursiveMutex();
  cx = (Ctx*)ps_alloc(sizeof(Ctx)); memset(cx, 0, sizeof(Ctx));
  call_mtx = xSemaphoreCreateMutex();
  call_done = xSemaphoreCreateBinary();
  api_mtx = xSemaphoreCreateMutex();
  toks = (Tok*)ps_alloc(sizeof(Tok) * MAX_TOK); memset(toks, 0, sizeof(Tok) * MAX_TOK);
  tok_seen = (uint32_t*)ps_alloc(sizeof(uint32_t) * MAX_TOK); memset(tok_seen, 0, sizeof(uint32_t) * MAX_TOK);
  chs = (Ch*)ps_alloc(sizeof(Ch) * MAX_CH); memset(chs, 0, sizeof(Ch) * MAX_CH);
  ask = (Ask*)ps_alloc(sizeof(Ask)); memset(ask, 0, sizeof(Ask));
  Preferences p;
  if (p.begin("msapp", true)) {
    if (p.isKey("tok")) {
      size_t n = p.getBytesLength("tok");
      if (n && n % sizeof(Tok) == 0 && n <= sizeof(Tok) * MAX_TOK) { p.getBytes("tok", toks, n); ntok = n / sizeof(Tok); }
    }
    p.end();
  }
  for (int i = 0; i < ntok; i++) toks[i].app[23] = 0;
  MSToken::hexUpper(the_mesh.self_id.pub_key, 32, key_hex);
  for (int i = 0; i < 65; i++) key_lc[i] = tolower(key_hex[i]);
  snprintf(host_label, sizeof(host_label), "meshsonar-%.8s", key_lc);
}

// new token for app (copied into tok_out[33]); the oldest is dropped when 4 are kept
static void new_token(const char* app, uint8_t via, char* tok_out) {
  Lock l;
  if (ntok == MAX_TOK) { memmove(&toks[0], &toks[1], sizeof(Tok) * (MAX_TOK - 1)); memmove(&tok_seen[0], &tok_seen[1], sizeof(uint32_t) * (MAX_TOK - 1)); ntok--; }
  Tok& t = toks[ntok]; memset(&t, 0, sizeof(t));
  random_hex(tok_out, 16);
  tok_hash(tok_out, t.h);
  strlcpy(t.app, app && *app ? app : "MeshSonar app", sizeof(t.app));
  t.created = rtc_now(); t.via = via;
  tok_seen[ntok] = millis();
  ntok++;
  save_tokens();
  Serial.printf("APPAPI token issued to \"%s\" (%s)\n", t.app, via == 0 ? "signed by the radio" : via == 1 ? "approved on the radio" : "console");
}

static bool revoke(int i) {
  Lock l;
  if (i < 0 || i >= ntok) return false;
  memmove(&toks[i], &toks[i + 1], sizeof(Tok) * (ntok - i - 1));
  memmove(&tok_seen[i], &tok_seen[i + 1], sizeof(uint32_t) * (ntok - i - 1));
  ntok--; save_tokens();
  return true;
}
static void revoke_all() { Lock l; ntok = 0; save_tokens(); }

static int tok_idx_of(WebServer& s) {
  if (!mtx) return -1;
  String a = s.header("Authorization");
  if (a.length() != 7 + 32 || !a.startsWith("Bearer ")) return -1;
  uint8_t h[16]; tok_hash(a.c_str() + 7, h);
  Lock l;
  for (int k = 0; k < ntok; k++) {
    uint8_t d = 0; for (int i = 0; i < 16; i++) d |= h[i] ^ toks[k].h[i];
    if (d == 0) { tok_seen[k] = millis(); return k; }
  }
  return -1;
}

bool authorized(WebServer& s) { return tok_idx_of(s) >= 0; }
int tokenCount() { ensure(); return ntok; }

// ================================================================== UI loop handoff
static void (*call_fn)(Ctx&) = nullptr;
static volatile bool call_pending = false;

// The Bluetooth request. Only the UI loop touches it (the companion link is read there too).
struct Bt {
  MSApiFrames::Request rq;
  MSApiFrames::Answer an;
  char* body;               // the answer being sent (PSRAM)
  const char* form;         // the running request's form fields
  uint32_t since;
  bool waiting;             // a whole request waits for its turn
};
static Bt* bt = nullptr;
static volatile TaskHandle_t bt_task = nullptr;   // set while a Bluetooth request runs
static bool on_bt() { return bt_task && xTaskGetCurrentTaskHandle() == bt_task; }
static void bt_service();

void serviceUI() {
  if (bt && bt->waiting) bt_service();
  if (!ready || !call_pending) return;
  if (xSemaphoreTake(call_mtx, 0) != pdTRUE) return;
  if (call_pending) { call_fn(*cx); call_pending = false; xSemaphoreGive(call_done); }
  xSemaphoreGive(call_mtx);
}

// web task: runs fn on the UI loop; false when the UI loop did not run it in time (then it never runs)
static bool run_ui(void (*fn)(Ctx&), uint32_t timeout_ms) {
  if (on_bt()) { fn(*cx); return true; }   // already there
  xSemaphoreTake(call_done, 0);
  xSemaphoreTake(call_mtx, portMAX_DELAY); call_fn = fn; call_pending = true; xSemaphoreGive(call_mtx);
  bool ok = xSemaphoreTake(call_done, pdMS_TO_TICKS(timeout_ms)) == pdTRUE;
  if (!ok) {
    xSemaphoreTake(call_mtx, portMAX_DELAY);
    if (call_pending) call_pending = false; else ok = true;
    xSemaphoreGive(call_mtx);
  }
  return ok;
}

// UI side helpers
static void fail(Ctx& c, int status, const char* msg) { c.o.init(c.o.p, c.o.cap); c.o.raw(msg); c.status = status; }
static void done(Ctx& c) { c.status = c.o.full ? 500 : 200; }

// ================================================================== HTTP helpers (web task)
static void bt_answer(uint8_t id, int status, const char* body, size_t len) {
  free(bt->body);
  bt->body = (char*)ps_alloc(len + 1);
  if (!bt->body) { bt->an.start(id, 503, "", 0); return; }
  memcpy(bt->body, body, len); bt->body[len] = 0;
  bt->an.start(id, status, bt->body, len);
}
static void send_json(int status, const char* body, size_t len) {
  if (on_bt()) { bt_answer(bt->rq.id, status, body, len); return; }
  srv->sendHeader("Cache-Control", "no-store");
  srv->setContentLength(len);
  srv->send(status, "application/json", "");
  if (len) srv->sendContent(body, len);
}
static void send_err(int status, const char* msg) {
  char b[200]; JOut o; o.init(b, sizeof(b)); o.raw("{"); o.kstr("error", msg); o.knum("status", status); o.raw("}");
  send_json(status, b, strlen(b));
}
static bool need_post() { if (on_bt() || srv->hasHeader("X-MS")) return true; send_err(403, "Missing X-MS header."); return false; }
static int me = -1;
static bool need_auth() {
  if (on_bt()) return true;   // paired with the radio's PIN
  me = tok_idx_of(*srv);
  if (me >= 0) return true;
  send_err(401, "This app is not paired with the radio. Pair it again.");
  return false;
}
static bool need_post_auth() { return need_post() && need_auth(); }

// request value: query / form field, else a key of a JSON object body. Numbers and true/false come back as their text.
static bool arg(const char* k, char* out, size_t cap) {
  out[0] = 0;
  if (on_bt()) return MSApiFrames::form(bt->form, k, out, cap);
  if (srv->hasArg(k)) { strlcpy(out, srv->arg(k).c_str(), cap); return true; }
  if (!srv->hasArg("plain")) return false;
  const String& body = srv->arg("plain");
  if (body.length() < 2 || body.length() > 2048 || body[0] != '{') return false;
  const char* b = body.c_str(); const char* e = b + body.length();
  const char* v = MSJson::get(b, e, k);
  if (!v) return false;
  v = MSJson::ws(v, e);
  if (v < e && *v == '"') return MSJson::str(v, e, out, cap);
  const char* end = MSJson::skip(v, e);
  if (!end) return false;
  size_t n = end - v; if (n >= cap) n = cap - 1;
  memcpy(out, v, n); out[n] = 0;
  while (n && (out[n - 1] == ' ' || out[n - 1] == '\n' || out[n - 1] == '\r')) out[--n] = 0;
  return true;
}
// -1 missing / not a yes-no value, 0 no, 1 yes
static int arg_bool(const char* k) {
  char v[8];
  if (!arg(k, v, sizeof(v))) return -1;
  if (!strcmp(v, "1") || !strcasecmp(v, "true") || !strcasecmp(v, "on") || !strcasecmp(v, "yes")) return 1;
  if (!strcmp(v, "0") || !strcasecmp(v, "false") || !strcasecmp(v, "off") || !strcasecmp(v, "no")) return 0;
  return -1;
}
static bool is_hex(const char* s, int n) {
  if ((int)strlen(s) != n) return false;
  for (int i = 0; i < n; i++) if (!isxdigit((unsigned char)s[i])) return false;
  return true;
}
static void lower(char* s) { for (; *s; s++) *s = tolower(*s); }
static void clean_name(char* s) {   // app names: printable ASCII only, trimmed
  char* w = s; for (char* r = s; *r; r++) if ((unsigned char)*r >= 0x20 && (unsigned char)*r < 0x7F && *r != '"' && *r != '\\') *w++ = *r;
  *w = 0;
}

// runs fn on the UI loop with a PSRAM reply buffer of cap bytes and sends its JSON (or its error text)
static void ui_json(void (*fn)(Ctx&), size_t cap = 2048, uint32_t timeout_ms = 3000) {
  char* buf = (char*)ps_alloc(cap);
  if (!buf) { send_err(503, "Out of memory."); return; }
  cx->o.init(buf, cap); cx->status = 500;
  if (!run_ui(fn, timeout_ms)) send_err(503, "The radio is busy. Try again.");
  else if (cx->status != 200) send_err(cx->status, buf[0] ? buf : "Failed.");
  else send_json(200, buf, strlen(buf));
  free(buf);
}
static void clear_ctx() { memset(cx->a, 0, sizeof(cx->a)); memset(cx->n, 0, sizeof(cx->n)); }

// ================================================================== info (open)
static void h_info() {
  ensure();
  char* b = (char*)ps_alloc(1024);
  if (!b) { send_err(503, "Out of memory."); return; }
  JOut o; o.init(b, 1024);
  char name[40]; strlcpy(name, the_mesh.getNodePrefs()->node_name, sizeof(name));
  String ip = WiFi.localIP().toString();
  o.raw("{");
  o.knum("api", MS_APP_API_VERSION); o.kstr("product", "MeshSonar Firmware");
  o.kstr("fw", MS_FW_VERSION); o.kstr("core", MS_CORE_VERSION); o.kstr("fw_string", FIRMWARE_VERSION);
  o.kstr("board", MS_FW_BOARD); o.kstr("model", MS_MODEL_NAME);
  o.kstr("key", key_hex); o.kstr("name", name);
  char host[40]; snprintf(host, sizeof(host), "%s.local", host_label);
  o.kstr("host", host); o.kstr("ip", ip.c_str());
  o.key("pair"); o.raw("[\"sign\",\"approve\"]");
  o.kbool("paired", on_bt() || tok_idx_of(*srv) >= 0);
  o.raw("}");
  send_json(200, b, strlen(b));
  free(b);
}

// ================================================================== pairing
static const char* PAIR_PREFIX = "meshsonar-app-pair:v1:";
static const char* HELLO_PREFIX = "meshsonar-app-hello:v1:";

// UI: a[0] = text to sign; reply {sig}
static void u_sign(Ctx& c) {
  uint8_t sig[64];
  the_mesh.self_id.sign(sig, (const uint8_t*)c.a[0], strlen(c.a[0]));
  char h[129]; hexOf(sig, 64, h); lower(h);
  strlcpy(c.a[1], h, sizeof(c.a[1]));
  c.o.raw("{}"); done(c);
}
// UI: a[0] = signed text, a[1] = 128 hex signature; status 200 good, 403 bad
static void u_verify(Ctx& c) {
  uint8_t sig[64];
  if (!hexTo(c.a[1], sig, 64)) { fail(c, 400, "Bad signature."); return; }
  bool ok = the_mesh.self_id.verify(sig, (const uint8_t*)c.a[0], strlen(c.a[0]));
  if (!ok) { fail(c, 403, "The signature does not match this radio's key. Sign over Bluetooth with the radio you paired."); return; }
  c.o.raw("{}"); done(c);
}

static void h_pair_start() {
  if (!need_post()) return;
  ensure();
  if (locked_out(pair_lock_until)) { send_err(429, "Too many failed pairings. Try again in a minute."); return; }
  char an[40], app[32];
  arg("app_nonce", an, sizeof(an)); arg("app", app, sizeof(app)); clean_name(app);
  if (!is_hex(an, 32)) { send_err(400, "app_nonce must be 32 hex digits (16 random bytes)."); return; }
  lower(an);
  uint32_t ip = (uint32_t)srv->client().remoteIP(), now = millis();
  char nonce[33]; random_hex(nonce, 16);
  {
    Lock l;
    int slot = -1; uint32_t oldest = 0;
    for (int i = 0; i < MAX_CH; i++) {
      if (!chs[i].active || now - chs[i].started > CH_TTL_MS) { slot = i; break; }
      if (slot < 0 || now - chs[i].started > oldest) { oldest = now - chs[i].started; slot = i; }
    }
    Ch& ch = chs[slot]; memset(&ch, 0, sizeof(ch));
    ch.active = true; ch.ip = ip; ch.started = now;
    strlcpy(ch.nonce, nonce, sizeof(ch.nonce)); strlcpy(ch.app_nonce, an, sizeof(ch.app_nonce)); strlcpy(ch.app, app, sizeof(ch.app));
  }
  // the radio proves it holds this key: it signs the app's nonce
  clear_ctx();
  snprintf(cx->a[0], sizeof(cx->a[0]), "%s%s:%s:%s", HELLO_PREFIX, key_lc, an, nonce);
  char* buf = (char*)ps_alloc(64); if (!buf) { send_err(503, "Out of memory."); return; }
  cx->o.init(buf, 64); cx->status = 500;
  bool ok = run_ui(u_sign, 3000);
  free(buf);
  if (!ok || cx->status != 200) { send_err(503, "The radio is busy. Try again."); return; }
  char* b = (char*)ps_alloc(768);
  if (!b) { send_err(503, "Out of memory."); return; }
  JOut o; o.init(b, 768);
  char st[160]; snprintf(st, sizeof(st), "%s%s:%s:%s", PAIR_PREFIX, key_lc, nonce, an);
  o.raw("{"); o.kstr("key", key_hex); o.kstr("nonce", nonce); o.knum("expires_in", CH_TTL_MS / 1000);
  o.kstr("sign_text", st); o.kstr("radio_sig", cx->a[1]); o.raw("}");
  Serial.printf("APPAPI pairing started by %s (%s)\n", srv->client().remoteIP().toString().c_str(), app[0] ? app : "app");
  send_json(200, b, strlen(b));
  free(b);
}

static void h_pair_finish() {
  if (!need_post()) return;
  ensure();
  if (locked_out(pair_lock_until)) { send_err(429, "Too many failed pairings. Try again in a minute."); return; }
  char nonce[40], sig[136], app[32];
  arg("nonce", nonce, sizeof(nonce)); arg("sig", sig, sizeof(sig)); arg("app", app, sizeof(app)); clean_name(app);
  lower(nonce);
  if (!is_hex(nonce, 32) || !is_hex(sig, 128)) { send_err(400, "Send nonce (32 hex) and sig (128 hex)."); return; }
  uint32_t ip = (uint32_t)srv->client().remoteIP(), now = millis();
  Ch ch; bool found = false;
  {
    Lock l;
    for (int i = 0; i < MAX_CH; i++) if (chs[i].active && strcmp(chs[i].nonce, nonce) == 0) {
      ch = chs[i]; chs[i].active = false; found = true;   // one try per nonce
      break;
    }
  }
  if (!found || now - ch.started > CH_TTL_MS) { send_err(410, "That pairing request has expired. Start again."); return; }
  if (ch.ip != ip) { send_err(403, "Finish the pairing from the same device that started it."); return; }
  clear_ctx();
  snprintf(cx->a[0], sizeof(cx->a[0]), "%s%s:%s:%s", PAIR_PREFIX, key_lc, ch.nonce, ch.app_nonce);
  strlcpy(cx->a[1], sig, sizeof(cx->a[1]));
  char* buf = (char*)ps_alloc(160); if (!buf) { send_err(503, "Out of memory."); return; }
  cx->o.init(buf, 160); cx->status = 500;
  bool ok = run_ui(u_verify, 3000);
  int st = cx->status; char msg[160]; strlcpy(msg, buf, sizeof(msg));
  free(buf);
  if (!ok) { send_err(503, "The radio is busy. Try again."); return; }
  if (st != 200) {
    Lock l;
    if (++pair_fails >= 5) { pair_fails = 0; pair_lock_until = millis() + 60000; if (!pair_lock_until) pair_lock_until = 1; }
    Serial.println("APPAPI pairing refused: bad signature");
    send_err(st, msg); return;
  }
  { Lock l; pair_fails = 0; }
  char tok[33]; new_token(app[0] ? app : ch.app, 0, tok);
  char b[160]; JOut o; o.init(b, sizeof(b));
  o.raw("{"); o.kstr("token", tok); o.kstr("via", "sign"); o.kstr("key", key_hex); o.raw("}");
  send_json(200, b, strlen(b));
}

// approval on the radio's screen (UI loop callback)
static void ask_cb(bool yes, void*) {
  char tok[33] = "";
  { Lock l; if (!ask->active || ask->state != 0) return; }
  if (yes) new_token(ask->app, 1, tok);
  Lock l;
  if (yes) { memcpy(ask->tok, tok, 33); ask->state = 1; } else ask->state = 2;
  Serial.printf("APPAPI approval %s\n", yes ? "allowed" : "refused");
}
static void u_ask(Ctx& c) {
  if (MSUI::lock_active()) { fail(c, 423, "The radio is locked."); return; }
  MSUI::askYesNo("MeshSonar app", c.a[0], "Allow", "No", ask_cb, nullptr, 60000);
  c.o.raw("{}"); done(c);
}

static void h_ask_post() {
  if (!need_post()) return;
  ensure();
  char app[32]; arg("app", app, sizeof(app)); clean_name(app);
  uint32_t ip = (uint32_t)srv->client().remoteIP(), now = millis();
  char n[17];
  {
    Lock l;
    if (ask->active && ask->state == 0 && now - ask->started < ASK_TTL_MS && ask->ip != ip) { send_err(409, "Another device is waiting for an answer on the radio. Try again in a minute."); return; }
    memset(ask, 0, sizeof(Ask));
    ask->active = true; ask->ip = ip; ask->started = now;
    random_hex(ask->n, 8); strlcpy(ask->app, app[0] ? app : "MeshSonar app", sizeof(ask->app));
    memcpy(n, ask->n, 17);
  }
  clear_ctx();
  snprintf(cx->a[0], sizeof(cx->a[0]), "Allow %s on %s to control this radio over Wi-Fi?", ask->app, srv->client().remoteIP().toString().c_str());
  char* buf = (char*)ps_alloc(64); if (!buf) { send_err(503, "Out of memory."); return; }
  cx->o.init(buf, 64); cx->status = 500;
  bool ok = run_ui(u_ask, 3000);
  int st = cx->status;
  free(buf);
  if (!ok) { Lock l; ask->active = false; send_err(503, "The radio is busy. Try again."); return; }
  if (st == 423) { Lock l; ask->state = 3; }
  char b[64]; JOut o; o.init(b, sizeof(b)); o.raw("{"); o.kstr("n", n); o.knum("expires_in", 60); o.raw("}");
  send_json(200, b, strlen(b));
}

static void h_ask_get() {
  ensure();
  char n[24]; arg("n", n, sizeof(n));
  const char* st = "no"; char tok[33] = "";
  {
    Lock l;
    if (ask->active && strlen(n) == 16 && strcmp(n, ask->n) == 0) {
      if (ask->state == 0 && millis() - ask->started > ASK_TTL_MS) ask->state = 2;
      if (ask->state == 0) st = "wait";
      else if (ask->state == 1) { st = "yes"; memcpy(tok, ask->tok, 33); ask->active = false; }
      else if (ask->state == 3) { st = "locked"; ask->active = false; }
      else { st = "no"; ask->active = false; }
    }
  }
  char b[96]; JOut o; o.init(b, sizeof(b)); o.raw("{"); o.kstr("state", st); if (tok[0]) { o.kstr("token", tok); o.kstr("via", "approve"); } o.raw("}");
  send_json(200, b, strlen(b));
}

static void h_unpair() {
  if (!need_post_auth()) return;
  revoke(me);
  send_json(200, "{\"ok\":true}", 11);
}

static void h_tokens() {
  if (!need_auth()) return;
  const size_t cap = 1024; char* b = (char*)ps_alloc(cap);
  if (!b) { send_err(503, "Out of memory."); return; }
  JOut o; o.init(b, cap);
  o.raw("{"); o.key("tokens"); o.raw("[");
  {
    Lock l; uint32_t now = millis();
    for (int i = 0; i < ntok; i++) {
      o.comma(); o.raw("{"); o.knum("i", i); o.kstr("app", toks[i].app);
      o.kstr("via", toks[i].via == 0 ? "sign" : toks[i].via == 1 ? "approve" : "console");
      o.kuint("created", toks[i].created); o.kuint("seen_s", tok_seen[i] ? (now - tok_seen[i]) / 1000 : 0); o.kbool("me", i == me);
      o.raw("}");
    }
  }
  o.raw("]}");
  send_json(200, b, strlen(b));
  free(b);
}

static void h_tokens_revoke() {
  if (!need_post_auth()) return;
  char v[8]; arg("i", v, sizeof(v));
  if (!strcmp(v, "all")) { revoke_all(); send_json(200, "{\"ok\":true}", 11); return; }
  if (!v[0] || !revoke(atoi(v))) { send_err(404, "No such app."); return; }
  send_json(200, "{\"ok\":true}", 11);
}

// ================================================================== status
static void put_uplink(JOut& o) {
  MSUplink::Stats st; MSUplink::getStats(st);
  o.key("uplink"); o.raw("{");
  o.kstr("state", MSUplink::stateText()); o.kbool("capture", MSUplink::captureOn()); o.kbool("share", MSUplink::shareOn());
  o.kstr("share_mode", MSUplink::shareModeName(MSUplink::shareMode())); o.knum("to_upload", MSUplink::pendingCount());
  o.kbool("wardrive", MSUplink::wardriveOn()); o.kstr("iata", MSUplink::iata()); o.kbool("mqtt", st.mqtt_connected);
  o.kbool("linked", MSUplink::linked());
  o.raw("}");
  o.key("log"); o.raw("{");
  o.kuint("heard", st.heard_total); o.kuint("heard_hour", st.heard_hour); o.kuint("sent", st.sent_total); o.kuint("sent_hour", st.sent_hour);
  o.kuint("pending", st.pending_old); o.kuint("backlog_sent", MSUplink::backlogSent()); o.kuint("backlog_max_s", MSUplink::backlogMax());
  o.kuint("dropped", st.dropped); o.kuint("logged", st.logged); o.kuint("log_bytes", st.log_bytes); o.kuint("gps_points", st.gps_points); o.kuint("lost", st.lost); o.kuint("expired", st.expired); o.kuint("no_position", st.resent);
  o.knum("best_snr", st.best_snr4 == -128 ? 0 : st.best_snr4 / 4);
  o.raw("}");
}

static void u_status(Ctx& c) {
  JOut& o = c.o;
  NodePrefs* pr = the_mesh.getNodePrefs();
  int mv = MSUI::T ? MSUI::T->battMv() : 0;
  o.raw("{");
  o.key("device"); o.raw("{");
  o.kstr("name", pr->node_name); o.kstr("key", key_hex); o.kstr("fw", MS_FW_VERSION); o.kstr("core", MS_CORE_VERSION);
  o.kstr("board", MS_FW_BOARD); o.kstr("model", MS_MODEL_NAME);
  o.kuint("uptime_s", millis() / 1000); o.knum("batt_mv", mv); o.knum("batt_pct", MSUI::batt_percent(mv));
  o.kbool("clock_set", MSUI::clock_set()); o.kuint("time", rtc_clock.getCurrentTime()); o.kstr("clock_source", MSUI::clock_source());
  o.kuint("heap_internal", heap_caps_get_free_size(MALLOC_CAP_INTERNAL)); o.kuint("psram_free", heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
  o.raw("}");
  o.key("radio"); o.raw("{");
  o.kflt("freq", pr->freq, 3); o.kflt("bw", pr->bw, 1); o.knum("sf", pr->sf); o.knum("cr", pr->cr); o.knum("tx_dbm", pr->tx_power_dbm);
  o.knum("contacts", the_mesh.getNumContacts());
  o.raw("}");
  String ip = MSWifi::ip();
  o.key("wifi"); o.raw("{");
  o.kstr("state", MSWifi::stateText()); o.kstr("ssid", MSWifi::ssid()); o.kstr("ip", ip.c_str()); o.knum("rssi", MSWifi::rssi());
  o.kstr("host", MSMdns::hostName()); o.kbool("mdns", MSMdns::running()); o.kbool("time_synced", MSWifi::timeSynced());
  o.raw("}");
  put_uplink(o);
  o.key("ota"); o.raw("{"); o.kstr("state", MSOta::stateText()); o.kbool("busy", MSOta::busy()); o.knum("progress", MSOta::progress());
  const MSOta::Offer& of = MSOta::offer(); o.kbool("update_available", of.valid && of.newer && of.allowed); o.raw("}");
  o.key("maps"); o.raw("{"); o.kbool("busy", MSWeb::busy()); o.knum("progress", MSWeb::progress()); o.raw("}");
  o.key("lock"); o.raw("{"); o.kbool("set", MSUI::lock_is_set()); o.kbool("locked", MSUI::lock_active()); o.raw("}");
  o.raw("}");
  done(c);
}
static void h_status() { if (!need_auth()) return; ui_json(u_status, 3072); }

// ================================================================== uplink / sharing / wardrive
static void u_uplink_get(Ctx& c) {
  JOut& o = c.o;
  o.raw("{"); put_uplink(o);
  o.kstr("owner_key", MSUplink::ownerKey()); o.kstr("owner_name", MSUplink::ownerName());
  o.raw("}"); done(c);
}
// n[0..2] = capture, share, wardrive (-1 keep); a[0] = iata ("" keep)
static void u_uplink_set(Ctx& c) {
  if (c.a[0][0]) {
    char* s = c.a[0]; int n = strlen(s); bool ok = n == 3;
    for (int i = 0; i < n; i++) { s[i] = toupper(s[i]); if (!isalnum((unsigned char)s[i])) ok = false; }
    if (!ok) { fail(c, 400, "iata is 3 letters or digits (an airport code, e.g. CMH)."); return; }
  }
  if (c.n[0] >= 0) MSUplink::setCapture(c.n[0] == 1);
  if (c.n[1] >= 0) MSUplink::setShare(c.n[1] == 1);
  if (c.n[2] >= 0) MSUplink::setWardrive(c.n[2] == 1);
  if (c.a[0][0]) MSUplink::setIata(c.a[0]);
  MSUI::list_dirty = true;
  u_uplink_get(c);
}
static void h_uplink_get() { if (!need_auth()) return; ui_json(u_uplink_get, 1536); }
static void h_uplink_set() {
  if (!need_post_auth()) return;
  clear_ctx();
  cx->n[0] = arg_bool("capture"); cx->n[1] = arg_bool("share"); cx->n[2] = arg_bool("wardrive");
  arg("iata", cx->a[0], 8);
  ui_json(u_uplink_set, 1536);
}

// ================================================================== log (wardrive / packets)
// "current" is the journal (MSJournal, partition "mslog"), served in the same mslog-v1 bytes; "old" is the last SPIFFS
// log of firmware 0.4 (read-only since the journal, absent on new radios).
static const char* LOG_CUR = "journal";
static const char* LOG_OLD = "/mslog.bin";
static uint32_t file_size(const char* p) { if (p == LOG_CUR) return MSJournal::exportBegin(); File f = SPIFFS.open(p, FILE_READ); uint32_t n = f ? f.size() : 0; if (f) f.close(); return n; }

static void u_log(Ctx& c) {
  JOut& o = c.o;
  o.raw("{"); put_uplink(o);
  uint16_t h[24]; MSUplink::hourly(h);
  o.key("hourly"); o.raw("[");
  for (int i = 0; i < 24; i++) { o.comma(); char t[8]; snprintf(t, sizeof(t), "%u", h[i]); o.raw(t); }
  o.raw("]");
  o.key("files"); o.raw("[");
  o.raw("{"); o.kstr("which", "old"); o.kstr("path", LOG_OLD); o.kuint("size", file_size(LOG_OLD)); o.raw("}");
  o.comma(); o.raw("{"); o.kstr("which", "current"); o.kstr("path", LOG_CUR); o.kuint("size", file_size(LOG_CUR)); o.raw("}");
  o.raw("]");
  o.kstr("format", "mslog-v1"); o.kuint("spiffs_used", SPIFFS.usedBytes()); o.kuint("spiffs_total", SPIFFS.totalBytes());
  o.raw("}"); done(c);
}
static void h_log() { if (!need_auth()) return; ui_json(u_log, 2048); }

static const char* which_path(bool* ok) {
  char w[12]; arg("which", w, sizeof(w)); *ok = true;
  if (!w[0] || !strcmp(w, "current")) return LOG_CUR;
  if (!strcmp(w, "old")) return LOG_OLD;
  *ok = false; return nullptr;
}

static void h_log_file() {
  if (!need_auth()) return;
  bool ok; const char* p = which_path(&ok);
  if (!ok) { send_err(400, "which is current or old."); return; }
  if (p == LOG_CUR) {   // the journal, streamed in 4 KB pieces
    uint32_t total = MSJournal::exportBegin();
    if (!total) { send_err(404, "That log file is empty."); return; }
    uint8_t* b = (uint8_t*)ps_alloc(4096);
    if (!b) { send_err(503, "Out of memory."); return; }
    srv->sendHeader("Content-Disposition", "attachment; filename=\"mslog.bin\"");
    srv->sendHeader("Cache-Control", "no-store");
    srv->setContentLength(total);
    srv->send(200, "application/octet-stream", "");
    for (uint32_t off = 0; off < total;) {
      int n = MSJournal::exportRead(off, b, total - off > 4096 ? 4096 : total - off);
      if (n < 0) { delay(5); continue; }
      if (n == 0) break;
      srv->sendContent((const char*)b, n); off += n;
    }
    free(b);
    return;
  }
  File f = SPIFFS.open(p, FILE_READ);
  if (!f || f.isDirectory()) { if (f) f.close(); send_err(404, "That log file is empty."); return; }
  char cd[64]; snprintf(cd, sizeof(cd), "attachment; filename=\"%s\"", p + 1);
  srv->sendHeader("Content-Disposition", cd);
  srv->sendHeader("Cache-Control", "no-store");
  srv->streamFile(f, "application/octet-stream");
  f.close();
}

struct LogRec { uint8_t kind, len; int8_t snr4; int8_t rssi; uint32_t seq, ts; uint16_t ms; int32_t lat, lon; };
static bool read_rec(File& f, LogRec& r, uint8_t* raw) {
  uint8_t h[24];
  if (f.read(h, 24) != 24 || h[0] != 0xA5) return false;
  r.kind = h[1]; r.len = h[2]; r.snr4 = (int8_t)h[3];
  memcpy(&r.seq, h + 4, 4); memcpy(&r.ts, h + 8, 4); memcpy(&r.ms, h + 12, 2);
  r.rssi = (int8_t)h[14]; memcpy(&r.lat, h + 16, 4); memcpy(&r.lon, h + 20, 4);
  if (r.len && f.read(raw, r.len) != r.len) return false;
  return true;
}

static void put_rec(JOut& o, const LogRec& r, const uint8_t* raw) {
  static const char* KIND[2] = { "packet", "gps" };   // "other": kind 2 (signal probe) written by older firmware
  o.comma(); o.raw("{");
  o.kuint("seq", r.seq); o.kstr("kind", r.kind < 2 ? KIND[r.kind] : "other"); o.kuint("ts", r.ts); o.knum("ms", r.ms);
  if (r.lat || r.lon) { o.kflt("lat", r.lat / 1e6, 6); o.kflt("lon", r.lon / 1e6, 6); }
  if (r.kind == 0) {
    o.kflt("snr", r.snr4 / 4.0, 2); o.knum("rssi", r.rssi);
    o.key("raw"); o.put('"');
    static const char H[] = "0123456789ABCDEF";
    for (int i = 0; i < r.len; i++) { o.put(H[raw[i] >> 4]); o.put(H[raw[i] & 15]); }
    o.put('"');
  }
  o.raw("}");
}

// GET log/records?which=current|old&off=N&limit=50[&kind=packet|gps]
static void h_log_records() {
  if (!need_auth()) return;
  bool ok; const char* p = which_path(&ok);
  if (!ok) { send_err(400, "which is current or old."); return; }
  char v[16];
  arg("off", v, sizeof(v)); uint32_t off = strtoul(v, nullptr, 10);
  arg("limit", v, sizeof(v)); int limit = v[0] ? atoi(v) : 50; if (limit < 1) limit = 1; if (limit > 100) limit = 100;
  arg("kind", v, sizeof(v)); int want = !v[0] ? -1 : !strcmp(v, "packet") ? 0 : !strcmp(v, "gps") ? 1 : -2;
  if (want == -2) { send_err(400, "kind is packet or gps."); return; }
  const size_t cap = on_bt() ? 8192 : 40960;   // Bluetooth: fewer records a time, "next" goes on from there
  char* b = (char*)ps_alloc(cap); uint8_t* raw = (uint8_t*)ps_alloc(256);
  if (!b || !raw) { free(b); free(raw); send_err(503, "Out of memory."); return; }
  JOut o; o.init(b, cap);
  bool jr = p == LOG_CUR;
  File f; if (!jr) f = SPIFFS.open(p, FILE_READ);
  uint32_t size = jr ? MSJournal::exportBegin() : f ? (uint32_t)f.size() : 0;
  o.raw("{"); o.kstr("which", p == LOG_OLD ? "old" : "current"); o.kuint("size", size); o.kuint("off", off);
  o.key("records"); o.raw("[");
  uint32_t next = off; int n = 0; bool bad = false;
  if ((jr || f) && off < size) {
    if (!jr) f.seek(off);
    LogRec r;
    while (n < limit && o.n < cap - 1200) {
      bool got;
      if (jr) {   // journal: the same bytes, read through the export
        uint8_t h[24];
        got = MSJournal::exportRead(next, h, 24) == 24 && h[0] == 0xA5;
        if (got) {
          r.kind = h[1]; r.len = h[2]; r.snr4 = (int8_t)h[3];
          memcpy(&r.seq, h + 4, 4); memcpy(&r.ts, h + 8, 4); memcpy(&r.ms, h + 12, 2);
          r.rssi = (int8_t)h[14]; memcpy(&r.lat, h + 16, 4); memcpy(&r.lon, h + 20, 4);
          got = !r.len || MSJournal::exportRead(next + 24, raw, r.len) == r.len;
        }
      } else got = read_rec(f, r, raw);
      if (!got) { if (next < size && size - next >= 24) bad = true; break; }
      next += 24 + r.len;
      if (want >= 0 && r.kind != want) continue;
      put_rec(o, r, raw); n++;
    }
  }
  if (f) f.close();
  o.raw("]"); o.kuint("next", next); o.kbool("end", next >= size); if (bad) o.kbool("bad_record", true); o.raw("}");
  free(raw);
  if (o.full) { free(b); send_err(500, "Reply too large; ask for fewer records."); return; }
  send_json(200, b, strlen(b));
  free(b);
}

// ================================================================== map pack
static void h_maps() {
  if (!need_auth()) return;
  const size_t cap = 1024; char* b = (char*)ps_alloc(cap);
  if (!b) { send_err(503, "Out of memory."); return; }
  JOut o; o.init(b, cap);
  const esp_partition_t* part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, (esp_partition_subtype_t)0x40, "maps");
  o.raw("{");
  o.kbool("partition", part != nullptr); o.kuint("space_kb", part ? part->size / 1024 : 0);
  o.kbool("busy", MSWeb::busy()); o.knum("progress", MSWeb::progress()); o.kstr("last_result", MSWeb::lastResult());
  o.key("pack");
  uint8_t* h = (uint8_t*)ps_alloc(256);
  MSMapIndex::Header hd;
  if (part && h && !MSWeb::busy() && esp_partition_read(part, 0, h, 256) == ESP_OK && MSMapIndex::parseHeader(h, part->size, hd)) {
    o.raw("{"); o.kstr("name", hd.name); o.knum("zmin", hd.zmin); o.knum("zmax", hd.zmax); o.knum("zdef", hd.zdef);
    o.knum("tiles", hd.count); o.kuint("bytes", hd.total); o.kflt("lat", hd.lat, 5); o.kflt("lon", hd.lon, 5); o.raw("}");
  } else o.raw("null");
  free(h);
  o.key("upload"); o.raw("{"); o.kstr("method", "POST"); o.kstr("path", "/maps"); o.kstr("field", "file"); o.kstr("size_arg", "size"); o.raw("}");
  o.raw("}");
  send_json(200, b, strlen(b));
  free(b);
}

// ================================================================== firmware updates
static void u_ota(Ctx& c) {
  JOut& o = c.o;
  o.raw("{");
  static const char* ST[6] = { "idle", "checking", "downloading", "receiving", "ready", "rebooting" };
  MSOta::State s = MSOta::state();
  o.kstr("state", (int)s < 6 ? ST[(int)s] : "?"); o.kstr("state_text", MSOta::stateText()); o.kbool("busy", MSOta::busy()); o.knum("progress", MSOta::progress());
  o.kstr("last_result", MSOta::lastResult()); o.kbool("beta", MSOta::beta()); o.kbool("auto_check", MSOta::autoCheck()); o.kstr("feed", MSOta::feedUrl());
  o.kstr("fw", MS_FW_VERSION); o.kstr("board", MS_FW_BOARD); o.kstr("slot", MSOta::runningSlot());
  o.kbool("pending_verify", MSOta::pendingVerify()); o.kuint("valid_in_s", MSOta::validInSeconds());
  const MSOta::Offer& of = MSOta::offer();
  o.key("offer");
  if (!of.valid) o.raw("null");
  else {
    o.raw("{"); o.kbool("newer", of.newer); o.kbool("allowed", of.allowed); o.kstr("channel", of.channel); o.kstr("version", of.version);
    o.kuint("build", of.build); o.kuint("size", of.size); o.kstr("sha256", of.sha256); o.kstr("min_version", of.min_version);
    o.kstr("notes", of.notes); o.kuint("checked_s_ago", (millis() - of.checked_at) / 1000); o.raw("}");
  }
  o.key("upload"); o.raw("{"); o.kstr("method", "POST"); o.kstr("path", "/update"); o.kstr("field", "file"); o.raw("}");
  o.raw("}"); done(c);
}
static void h_ota() { if (!need_auth()) return; ui_json(u_ota, 2048); }

// a[0] action; n[0] value
static void u_ota_do(Ctx& c) {
  const char* act = c.a[0];
  if (!strcmp(act, "check")) { if (!MSOta::checkNow(false)) { fail(c, 409, "Cannot check now (no Wi-Fi, or an update is running)."); return; } }
  else if (!strcmp(act, "install")) { if (!MSOta::install(c.n[0] == 1)) { fail(c, 409, "Nothing to install, no Wi-Fi, or an update is running. Check first."); return; } MSUI::showPage(MSUI::P_UPDATE); }
  else if (!strcmp(act, "channel")) MSOta::setBeta(c.n[0] == 1);
  else if (!strcmp(act, "auto")) MSOta::setAutoCheck(c.n[0] == 1);
  else if (!strcmp(act, "restart")) { if (MSOta::busy()) { fail(c, 409, "An update is running. Wait until it finishes."); return; } c.o.raw("{\"ok\":true,\"restarting\":true}"); done(c); MSOta::restartNow(); return; }
  else { fail(c, 400, "Unknown action."); return; }
  MSUI::list_dirty = true;
  c.o.raw("{\"ok\":true}"); done(c);
}
static void ota_do(const char* act, const char* bool_arg) {
  if (!need_post_auth()) return;
  clear_ctx(); strlcpy(cx->a[0], act, sizeof(cx->a[0]));
  if (bool_arg) {
    int v = arg_bool(bool_arg);
    if (v < 0 && strcmp(act, "install") != 0) { char m[48]; snprintf(m, sizeof(m), "Send %s=true or false.", bool_arg); send_err(400, m); return; }
    cx->n[0] = v;
  }
  ui_json(u_ota_do, 256);
}
static void h_ota_check() { ota_do("check", nullptr); }
static void h_ota_install() { ota_do("install", "force"); }
static void h_ota_channel() { ota_do("channel", "beta"); }
static void h_ota_auto() { ota_do("auto", "on"); }
static void h_ota_restart() {
  char v[8]; arg("confirm", v, sizeof(v));
  if (strcmp(v, "yes") != 0) { if (need_post_auth()) send_err(400, "Send confirm=yes to restart the radio."); return; }
  ota_do("restart", nullptr);
}

// ================================================================== settings the touch UI owns
static const uint32_t TIMEOUTS[6] = { 30000, 60000, 120000, 300000, 600000, 0 };
static void put_settings(JOut& o) {
  o.raw("{");
  o.kstr("name", the_mesh.getNodePrefs()->node_name);
  o.knum("brightness", MSUI::brightness_pct());
  o.kuint("screen_timeout_ms", MSUI::screen_timeout_ms);
  o.key("screen_timeouts"); o.raw("[30000,60000,120000,300000,600000,0]");
  MSUI::NotifySettings s; MSUI::notify_get(s);
  o.key("sounds"); o.raw("{");
  o.kbool("buzzer_built", s.buzzer_built); o.kbool("buzzer_fitted", s.buzzer_fitted); o.knum("volume", s.volume); o.kbool("flash", s.flash);
  o.knum("events", s.events);
  o.key("event_bits"); o.raw("[\"dm\",\"channel\",\"mention\",\"delivered\",\"not_delivered\",\"low_battery\"]");
  o.kbool("quiet_on", s.quiet_on); o.knum("quiet_start", s.quiet_start); o.knum("quiet_end", s.quiet_end);
  o.raw("}");
  o.key("lock"); o.raw("{"); o.kbool("set", MSUI::lock_is_set()); o.kbool("locked", MSUI::lock_active()); o.raw("}");
  o.raw("}");
}
static void u_settings_get(Ctx& c) { put_settings(c.o); done(c); }

// a[0] name, a[1] brightness, a[2] screen_timeout_ms, n[0] buzzer_fitted, n[1] flash, n[2] quiet_on; a[3] volume, a[4] events, a[5] "start,end"
static void u_settings_set(Ctx& c) {
  if (c.a[0][0]) { size_t n = strlen(c.a[0]); if (n > 31) { fail(c, 400, "A name is 1 to 31 characters."); return; } }
  int bright = c.a[1][0] ? atoi(c.a[1]) : -1;
  if (c.a[1][0] && (bright < 5 || bright > 100)) { fail(c, 400, "brightness is 5 to 100 (percent)."); return; }
  bool to_ok = !c.a[2][0]; uint32_t to = strtoul(c.a[2], nullptr, 10);
  for (uint32_t v : TIMEOUTS) if (c.a[2][0] && v == to) to_ok = true;
  if (!to_ok) { fail(c, 400, "screen_timeout_ms is one of 30000, 60000, 120000, 300000, 600000 or 0 (never)."); return; }
  MSUI::NotifySettings s; MSUI::notify_get(s); bool snd = false;
  if (c.n[0] >= 0) { s.buzzer_fitted = c.n[0] == 1; snd = true; }
  if (c.n[1] >= 0) { s.flash = c.n[1] == 1; snd = true; }
  if (c.n[2] >= 0) { s.quiet_on = c.n[2] == 1; snd = true; }
  if (c.a[3][0]) { s.volume = atoi(c.a[3]); snd = true; }
  if (c.a[4][0]) { s.events = (uint8_t)atoi(c.a[4]); snd = true; if (atoi(c.a[4]) < 0 || atoi(c.a[4]) > 63) { fail(c, 400, "events is a bit mask 0 to 63."); return; } }
  if (c.a[5][0]) { int qs = -1, qe = -1; sscanf(c.a[5], "%d,%d", &qs, &qe); if (qs < 0 || qe < 0) { fail(c, 400, "quiet hours are minutes after midnight."); return; } s.quiet_start = qs; s.quiet_end = qe; snd = true; }
  if (snd && !MSUI::notify_set(s)) { fail(c, 400, "volume is 1 to 3; quiet_start and quiet_end are 0 to 1439."); return; }
  if (c.a[0][0]) MSCmd::setName(c.a[0]);
  if (bright >= 0) MSUI::set_brightness((uint8_t)((bright * 255 + 50) / 100));
  if (c.a[2][0]) MSUI::set_screen_timeout(to);
  MSUI::list_dirty = true;
  put_settings(c.o); done(c);
}
static void h_settings_get() { if (!need_auth()) return; ui_json(u_settings_get, 1536); }
static void h_settings_set() {
  if (!need_post_auth()) return;
  clear_ctx();
  arg("name", cx->a[0], 40); arg("brightness", cx->a[1], 8); arg("screen_timeout_ms", cx->a[2], 12);
  cx->n[0] = arg_bool("buzzer_fitted"); cx->n[1] = arg_bool("flash"); cx->n[2] = arg_bool("quiet_on");
  arg("volume", cx->a[3], 4); arg("events", cx->a[4], 6);
  char qs[8], qe[8]; bool a = arg("quiet_start", qs, sizeof(qs)), b = arg("quiet_end", qe, sizeof(qe));
  if (a || b) {
    if (!a || !b) { send_err(400, "Send quiet_start and quiet_end together."); return; }
    snprintf(cx->a[5], sizeof(cx->a[5]), "%d,%d", atoi(qs), atoi(qe));
  }
  ui_json(u_settings_set, 1536);
}

// a[0] action, a[1] pin; status 200 ok, 403 wrong pin
static void u_lock(Ctx& c) {
  const char* act = c.a[0];
  if (!strcmp(act, "lock_now")) { if (!MSUI::lock_is_set()) { fail(c, 409, "No lock PIN is set."); return; } MSUI::lock_now(); }
  else if (!strcmp(act, "set")) { if (MSUI::lock_is_set()) { fail(c, 409, "A PIN is already set. Clear it first."); return; } if (!MSUI::lock_set_pin(c.a[1])) { fail(c, 400, "The PIN is 4 to 8 digits."); return; } }
  else if (!strcmp(act, "clear")) {
    int r = MSUI::lock_clear(c.a[1]);
    if (r == -2) { fail(c, 409, "No lock PIN is set."); return; }
    if (r == -1) { fail(c, 403, "Wrong PIN."); return; }
  } else { fail(c, 400, "action is lock_now, set or clear."); return; }
  c.o.raw("{"); c.o.kbool("ok", true); c.o.kbool("set", MSUI::lock_is_set()); c.o.kbool("locked", MSUI::lock_active()); c.o.raw("}"); done(c);
}
static void h_lock() {
  if (!need_post_auth()) return;
  if (locked_out(pin_lock_until)) { send_err(429, "Too many wrong PINs. Try again in 5 minutes."); return; }
  clear_ctx(); arg("action", cx->a[0], 12); arg("pin", cx->a[1], 12);
  char* buf = (char*)ps_alloc(256); if (!buf) { send_err(503, "Out of memory."); return; }
  cx->o.init(buf, 256); cx->status = 500;
  bool ok = run_ui(u_lock, 3000);
  if (!ok) send_err(503, "The radio is busy. Try again.");
  else if (cx->status == 403) {
    { Lock l; if (++pin_fails >= 5) { pin_fails = 0; pin_lock_until = millis() + 300000; if (!pin_lock_until) pin_lock_until = 1; } }
    send_err(403, buf);
  } else if (cx->status != 200) send_err(cx->status, buf);
  else { { Lock l; pin_fails = 0; } send_json(200, buf, strlen(buf)); }
  free(buf);
}

// ================================================================== owner (MeshSonar account link)
static void u_owner_get(Ctx& c) {
  JOut& o = c.o; o.raw("{");
  o.kbool("linked", MSUplink::linked()); o.kstr("owner_key", MSUplink::ownerKey()); o.kstr("owner_name", MSUplink::ownerName());
  o.kstr("self_key", MSUplink::selfKey()); o.kbool("share", MSUplink::shareOn());
  o.raw("}"); done(c);
}
static void u_owner_set(Ctx& c) {
  int rc = MSUplink::setOwner(c.a[0], c.a[1]);
  if (rc == -1) { fail(c, 400, "key must be 64 hex digits (the owner radio's public key)."); return; }
  if (rc == -2) { fail(c, 400, "That is this radio's own key. Name the radio you proved in the MeshSonar app."); return; }
  MSUI::list_dirty = true;
  u_owner_get(c);
}
static void u_owner_clear(Ctx& c) { MSUplink::clearOwner(); MSUI::list_dirty = true; u_owner_get(c); }
static void h_owner_get() { if (!need_auth()) return; ui_json(u_owner_get, 512); }
static void h_owner_set() {
  if (!need_post_auth()) return;
  clear_ctx(); arg("key", cx->a[0], 80); arg("name", cx->a[1], 33); clean_name(cx->a[1]);
  ui_json(u_owner_set, 512);
}
static void h_owner_clear() { if (!need_post_auth()) return; ui_json(u_owner_clear, 512); }

#ifdef MS_TDECK_UI
// ================================================================== people and heard (T-Deck)
static const size_t PAGE_BYTES = 1300;   // a page ends after this many: the Bluetooth link carries small answers
static void put_person(JOut& o, const uint8_t* key6, const MSPeople::Rec* r) {
  char k[13]; hexOf(key6, 6, k); lower(k);
  o.raw("{"); o.kstr("key", k); o.kstr("nick", r ? r->nick : ""); o.kstr("note", r ? r->note : ""); o.kbool("blocked", r && r->blocked); o.raw("}");
}
// n[0] = first item
static void u_people_get(Ctx& c) {
  JOut& o = c.o; const MSPeople::Store& s = MSUI::people(); int i = c.n[0] < 0 ? 0 : (int)c.n[0];
  o.raw("{"); o.knum("v", 1); o.knum("total", s.count()); o.key("items"); o.raw("[");
  for (; i < s.count() && o.n < PAGE_BYTES; i++) { o.comma(); put_person(o, s.at(i).key, &s.at(i)); }
  o.raw("]"); o.knum("next", i < s.count() ? i : -1); o.raw("}"); done(c);
}
// a[0] key, a[1] nick, a[2] note; n[0], n[1] = were they sent; n[2] blocked or -1
static void u_people_set(Ctx& c) {
  uint8_t k[6];
  if ((strlen(c.a[0]) != 12 && strlen(c.a[0]) != 64) || !hexTo(c.a[0], k, 6)) { fail(c, 400, "key is 12 or 64 hex digits."); return; }
  if (c.n[0] && strlen(c.a[1]) > MSPeople::NICK) { fail(c, 400, "nick is up to 31 bytes."); return; }
  if (c.n[1] && strlen(c.a[2]) > MSPeople::NOTE) { fail(c, 400, "note is up to 80 bytes."); return; }
  if (!MSUI::person_set(k, c.n[0] ? c.a[1] : nullptr, c.n[1] ? c.a[2] : nullptr, c.n[2])) { fail(c, 507, "The list is full."); return; }
  put_person(c.o, k, MSUI::people().find(k)); done(c);
}
// n[0] = first item; a[0] = name
static void u_heard_get(Ctx& c) {
  JOut& o = c.o; const MSPeople::HeardList& h = MSUI::heard(); int i = c.n[0] < 0 ? 0 : (int)c.n[0], total = h.count(), next = -1;
  auto fits = [&](int k) { return !c.a[0][0] || MSPeople::sameName(h.at(k).name, c.a[0]); };
  if (c.a[0][0]) { total = 0; for (int k = 0; k < h.count(); k++) total += fits(k); }
  o.raw("{"); o.knum("v", 1); o.knum("total", total); o.key("items"); o.raw("[");
  for (; i < h.count(); i++) {
    if (!fits(i)) continue;
    if (o.n >= PAGE_BYTES) { next = i; break; }
    const MSPeople::Heard& x = h.at(i); char k[65]; hexOf(x.key, 32, k); lower(k);
    o.comma(); o.raw("{"); o.kstr("key", k); o.kstr("name", x.name); o.knum("type", x.type); o.kuint("last", x.last); o.knum("hops", x.hops);
    o.kflt("lat", x.lat / 1e6, 6); o.kflt("lon", x.lon / 1e6, 6); o.kbool("contact", MSUI::is_contact(x.key)); o.raw("}");
  }
  o.raw("]"); o.knum("next", next); o.raw("}"); done(c);
}
static long arg_off() { char v[12]; return arg("off", v, sizeof(v)) ? atol(v) : 0; }
static void h_people_get() { if (!need_auth()) return; clear_ctx(); cx->n[0] = arg_off(); ui_json(u_people_get, 2560); }
static void h_people_set() {
  if (!need_post_auth()) return;
  clear_ctx(); arg("key", cx->a[0], sizeof(cx->a[0]));
  cx->n[0] = arg("nick", cx->a[1], sizeof(cx->a[1])); cx->n[1] = arg("note", cx->a[2], sizeof(cx->a[2])); cx->n[2] = arg_bool("blocked");
  ui_json(u_people_set, 1024);
}
static void h_heard_get() { if (!need_auth()) return; clear_ctx(); cx->n[0] = arg_off(); arg("name", cx->a[0], 40); ui_json(u_heard_get, 2560); }
#endif

// ================================================================== routes
static void h_index() {
  static const char* body = "{\"api\":1,\"info\":\"/api/app/v1/info\",\"doc\":\"docs/APP-INTEGRATION.md in the MeshSonar firmware\"}";
  send_json(200, body, strlen(body));
}

// Removed in 0.3 (Andy, 2026-11-28: Lua apps, the spectrum scan and the signal probe). The released phone app still
// asks for these, so they answer in the old shapes with nothing in them (lists) or a plain "removed" result (actions)
// instead of 404s that would show as errors.
static void h_gone_list_probes() { if (!need_auth()) return; static const char b[] = "{\"records\":[],\"total\":0,\"removed\":true}"; send_json(200, b, sizeof(b) - 1); }
static void h_gone_list_apps() { if (!need_auth()) return; static const char b[] = "{\"installed\":[],\"running\":\"\",\"removed\":true}"; send_json(200, b, sizeof(b) - 1); }
static void h_gone_action() {
  if (!need_auth()) return;
  static const char b[] = "{\"ok\":false,\"message\":\"Removed from this radio firmware: use the Drive tab for coverage.\"}";
  send_json(410, b, sizeof(b) - 1);
}

// a web route: one handler at a time, with the Bluetooth link's (h_log_file streams for long and shares nothing)
template <void (*H)()> static void web() { xSemaphoreTake(api_mtx, portMAX_DELAY); H(); xSemaphoreGive(api_mtx); }

// ================================================================== over Bluetooth (MSApiFrames.h)
struct BtRoute { const char* line; void (*h)(); };
static const BtRoute BT_ROUTES[] = {
  { "GET /info", h_info }, { "GET /status", h_status },
  { "GET /settings", h_settings_get }, { "POST /settings", h_settings_set }, { "POST /lock", h_lock },
  { "GET /uplink", h_uplink_get }, { "POST /uplink", h_uplink_set },
  { "GET /owner", h_owner_get }, { "POST /owner", h_owner_set }, { "POST /owner/clear", h_owner_clear },
  { "GET /ota", h_ota }, { "POST /ota/check", h_ota_check }, { "POST /ota/install", h_ota_install },
  { "POST /ota/channel", h_ota_channel }, { "POST /ota/auto", h_ota_auto }, { "POST /ota/restart", h_ota_restart },
  { "GET /maps", h_maps }, { "GET /log", h_log }, { "GET /log/records", h_log_records },
#ifdef MS_TDECK_UI
  { "GET /people", h_people_get }, { "POST /people", h_people_set }, { "GET /heard", h_heard_get },
#endif
};

// UI loop: answers the waiting request, or waits for the web task to finish its own (3 s at most)
static void bt_service() {
  char* line = bt->rq.text;
  if (xSemaphoreTake(api_mtx, 0) != pdTRUE) {
    if (millis() - bt->since > 3000) { bt->waiting = false; static const char m[] = "{\"error\":\"The radio is busy. Try again.\",\"status\":503}"; bt_answer(bt->rq.id, 503, m, sizeof(m) - 1); }
    return;
  }
  bt->waiting = false;
  char* nl = strchr(line, '\n'); if (nl) *nl = 0;
  char* q = strchr(line, '?'); if (q) *q = 0;
  bt->form = nl ? nl + 1 : q ? q + 1 : "";
  void (*h)() = nullptr;
  for (const BtRoute& r : BT_ROUTES) if (!strcmp(r.line, line)) h = r.h;
  bt_task = xTaskGetCurrentTaskHandle();
  if (h) h(); else send_err(404, "Not found");
  bt_task = nullptr;
  xSemaphoreGive(api_mtx);
}

bool btFrame(const uint8_t* f, size_t len) {
  if (!len || f[0] != MSApiFrames::CMD_REQ) return false;
  ensure();
  if (!bt) { void* m = ps_alloc(sizeof(Bt)); if (!m) return true; memset(m, 0, sizeof(Bt)); bt = new (m) Bt(); }
  bt->waiting = false; bt->an.part = -1;   // one request at a time: a new one ends the last
  int r = bt->rq.add(f, len);
  if (r > 0) { bt->waiting = true; bt->since = millis(); }
  else if (r < 0) { static const char m[] = "{\"error\":\"Bad request.\",\"status\":400}"; bt_answer(bt->rq.id, 400, m, sizeof(m) - 1); }
  return true;
}
size_t btNext(uint8_t* out) { return bt ? bt->an.frame(out) : 0; }
void btLost() { if (bt) { bt->rq.clear(); bt->waiting = false; bt->an.part = -1; } }

void registerRoutes(WebServer& s) {
  srv = &s;
  ensure();
  const char* txt_src[6]; char t0[16], t1[24], t2[24], t3[24], t4[40], t5[24];
  snprintf(t0, sizeof(t0), "v=%d", MS_APP_API_VERSION); snprintf(t1, sizeof(t1), "api=/api/app/v1"); snprintf(t2, sizeof(t2), "fw=%s", MS_FW_VERSION);
  snprintf(t3, sizeof(t3), "core=%s", MS_CORE_VERSION); snprintf(t4, sizeof(t4), "board=%s", MS_FW_BOARD); snprintf(t5, sizeof(t5), "pk=%.8s", key_lc);
  txt_src[0] = t0; txt_src[1] = t1; txt_src[2] = t2; txt_src[3] = t3; txt_src[4] = t4; txt_src[5] = t5;
  MSMdns::configure(host_label, 80, txt_src, 6);

  s.on("/api/app/v1", HTTP_GET, web<h_index>);
  s.on("/api/app/v1/info", HTTP_GET, web<h_info>);
  s.on("/api/app/v1/pair/start", HTTP_POST, web<h_pair_start>);
  s.on("/api/app/v1/pair/finish", HTTP_POST, web<h_pair_finish>);
  s.on("/api/app/v1/pair/ask", HTTP_POST, web<h_ask_post>);
  s.on("/api/app/v1/pair/ask", HTTP_GET, web<h_ask_get>);
  s.on("/api/app/v1/unpair", HTTP_POST, web<h_unpair>);
  s.on("/api/app/v1/tokens", HTTP_GET, web<h_tokens>);
  s.on("/api/app/v1/tokens/revoke", HTTP_POST, web<h_tokens_revoke>);
  s.on("/api/app/v1/status", HTTP_GET, web<h_status>);
  s.on("/api/app/v1/uplink", HTTP_GET, web<h_uplink_get>);
  s.on("/api/app/v1/uplink", HTTP_POST, web<h_uplink_set>);
  s.on("/api/app/v1/log", HTTP_GET, web<h_log>);
  s.on("/api/app/v1/log/file", HTTP_GET, h_log_file);
  s.on("/api/app/v1/log/records", HTTP_GET, web<h_log_records>);
  s.on("/api/app/v1/maps", HTTP_GET, web<h_maps>);
  s.on("/api/app/v1/probes", HTTP_GET, web<h_gone_list_probes>);
  s.on("/api/app/v1/probe/now", HTTP_POST, web<h_gone_action>);
  s.on("/api/app/v1/apps", HTTP_GET, web<h_gone_list_apps>);
  s.on("/api/app/v1/apps/catalog", HTTP_POST, web<h_gone_action>);
  s.on("/api/app/v1/apps/install", HTTP_POST, web<h_gone_action>);
  s.on("/api/app/v1/spectrum", HTTP_GET, web<h_gone_action>);
  s.on("/api/app/v1/ota", HTTP_GET, web<h_ota>);
  s.on("/api/app/v1/ota/check", HTTP_POST, web<h_ota_check>);
  s.on("/api/app/v1/ota/install", HTTP_POST, web<h_ota_install>);
  s.on("/api/app/v1/ota/channel", HTTP_POST, web<h_ota_channel>);
  s.on("/api/app/v1/ota/auto", HTTP_POST, web<h_ota_auto>);
  s.on("/api/app/v1/ota/restart", HTTP_POST, web<h_ota_restart>);
  s.on("/api/app/v1/settings", HTTP_GET, web<h_settings_get>);
  s.on("/api/app/v1/settings", HTTP_POST, web<h_settings_set>);
  s.on("/api/app/v1/lock", HTTP_POST, web<h_lock>);
  s.on("/api/app/v1/owner", HTTP_GET, web<h_owner_get>);
  s.on("/api/app/v1/owner", HTTP_POST, web<h_owner_set>);
  s.on("/api/app/v1/owner/clear", HTTP_POST, web<h_owner_clear>);
#ifdef MS_TDECK_UI
  s.on("/api/app/v1/people", HTTP_GET, web<h_people_get>);
  s.on("/api/app/v1/people", HTTP_POST, web<h_people_set>);
  s.on("/api/app/v1/heard", HTTP_GET, web<h_heard_get>);
#endif
  Serial.printf("APPAPI /api/app/v1 ready, host %s.local, %d app token(s)\n", host_label, ntok);
}

void webTick(bool server_up) {
  if (!srv) return;
  MSMdns::tick(server_up && MSWifi::connected(), (uint32_t)WiFi.localIP());
}

// ================================================================== console
void console(const char* arg) {
  ensure();
  if (!arg || !*arg || !strcmp(arg, "status")) {
    Serial.printf("APPAPI api=%d host=%s.local mdns=%s answered=%lu tokens=%d routes=%s\n", MS_APP_API_VERSION, host_label,
                  MSMdns::running() ? "on" : (MSMdns::enabled() ? "waiting" : "off"), (unsigned long)MSMdns::answered(), ntok, srv ? "yes" : "no (Wi-Fi not up yet)");
    Serial.printf("APPAPI fw_string=%s board=%s model=\"%s\"\n", FIRMWARE_VERSION, MS_FW_BOARD, MS_MODEL_NAME);
    return;
  }
  if (!strcmp(arg, "tokens")) {
    Lock l; uint32_t now = millis();
    for (int i = 0; i < ntok; i++) Serial.printf("APPAPI token %d app=\"%s\" via=%u created=%lu seen=%lds ago\n", i, toks[i].app, toks[i].via,
                                                 (unsigned long)toks[i].created, tok_seen[i] ? (long)((now - tok_seen[i]) / 1000) : -1L);
    Serial.printf("APPAPI %d token(s)\n", ntok);
    return;
  }
  if (!strcmp(arg, "token")) { char t[33]; new_token("console", 2, t); Serial.printf("OK app token %s (use: Authorization: Bearer %s)\n", t, t); return; }
  if (!strncmp(arg, "revoke ", 7)) {
    if (!strcmp(arg + 7, "all")) { revoke_all(); Serial.println("OK all app tokens revoked"); }
    else Serial.println(revoke(atoi(arg + 7)) ? "OK revoked" : "ERR no such token");
    return;
  }
  if (!strncmp(arg, "bt ", 3)) {   // test: a settings call cut into Bluetooth frames and joined again, "|" for the newline
    char t[MSApiFrames::REQ_MAX + 1]; strlcpy(t, arg + 3, sizeof(t));
    for (char* p = t; *p; p++) if (*p == '|') *p = '\n';
    size_t n = strlen(t); uint8_t f[MSApiFrames::FRAME]; uint8_t parts = (n + MSApiFrames::CHUNK - 1) / MSApiFrames::CHUNK;
    for (uint8_t i = 0; i < parts; i++) {
      size_t from = i * MSApiFrames::CHUNK, k = n - from > MSApiFrames::CHUNK ? MSApiFrames::CHUNK : n - from;
      f[0] = MSApiFrames::CMD_REQ; f[1] = 1; f[2] = i; f[3] = parts; memcpy(f + 4, t + from, k);
      btFrame(f, 4 + k);
    }
    uint32_t t0 = millis(); while (bt && bt->waiting && millis() - t0 < 4000) { serviceUI(); delay(5); }
    int frames = 0; size_t k;
    while ((k = btNext(f)) != 0) {
      if (!frames++) { Serial.printf("APPAPI bt %u %u part(s) ", f[4] | f[5] << 8, f[3]); Serial.write(f + 6, k - 6); }
      else Serial.write(f + 4, k - 4);
    }
    Serial.printf("\nAPPAPI bt end, %d frame(s)\n", frames);
    return;
  }
  if (!strcmp(arg, "mdns on") || !strcmp(arg, "mdns off")) { MSMdns::setEnabled(!strcmp(arg, "mdns on")); Serial.printf("OK %s\n", arg); return; }
  if (!strncmp(arg, "signpair ", 9)) {   // test only: the signature the app would get over Bluetooth for this pairing
    char nonce[40] = "", an[40] = "";
    sscanf(arg + 9, "%39s %39s", nonce, an); lower(nonce); lower(an);
    if (!is_hex(nonce, 32) || !is_hex(an, 32)) { Serial.println("ERR appapi signpair <nonce 32 hex> <app_nonce 32 hex>"); return; }
    char text[160]; snprintf(text, sizeof(text), "%s%s:%s:%s", PAIR_PREFIX, key_lc, nonce, an);
    uint8_t sig[64]; the_mesh.self_id.sign(sig, (const uint8_t*)text, strlen(text));
    char h[129]; hexOf(sig, 64, h); lower(h);
    Serial.printf("SIGNPAIR text=%s\nSIGNPAIR sig=%s\n", text, h);
    return;
  }
  Serial.println("ERR appapi [status|tokens|token|revoke N|revoke all|mdns on|off|signpair NONCE APPNONCE|bt GET /status]");
}

}  // namespace MSAppApi
