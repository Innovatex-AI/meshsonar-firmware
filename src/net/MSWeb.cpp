// MeshSonar web console, served by the radio on the local Wi-Fi (port 80, WebServer in its own task on core 0).
//
// Access: a new browser asks the radio; the radio shows "Allow <ip>?" and on Allow the browser gets a random session
// cookie (128 bit). Up to 8 approved browsers are remembered in NVS ("msweb") and can be revoked on the radio or the
// page. An optional fixed access code (set on the radio) also logs a browser in; 5 wrong codes lock code entry for
// 5 minutes. The map pack upload accepts an approved browser, the 6-digit code shown on the Wi-Fi screen, or the
// access code. POSTs must carry the X-MS header (a cross-site page cannot send it without a CORS preflight, which
// this server never grants), and the cookie is SameSite=Strict.
//
// Threads: this file runs in the web task. Anything owned by the UI loop (messages, contacts, MSCmd, Wi-Fi list,
// LVGL, the screen) is reached only through one Job that the UI loop runs in serviceUI() (see MSWebCon.h).
#include "MSWifi.h"
#include "MSWebCon.h"
#include "MSWebPage.h"
#include "MSOta.h"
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
#include "lua/MSApps.h"
#include "MSAppApi.h"   // local app API (/api/app/v1), MSAppApi.cpp

using namespace MSWebCon;

// ================================================================== shared state (guarded by mtx)
namespace {
SemaphoreHandle_t mtx = nullptr;
struct Lock { Lock() { xSemaphoreTakeRecursive(mtx, portMAX_DELAY); } ~Lock() { xSemaphoreGiveRecursive(mtx); } };

Session* sess = nullptr; int nsess = 0;
bool on = true;
bool code_is_set = false; uint8_t code_hash[16]; uint8_t code_salt[8];
int fails = 0; uint32_t lock_until = 0;
const int NREQ = 12;
Req* reqs = nullptr; int req_head = 0, req_n = 0; uint32_t req_total = 0;
struct Pending { bool active; uint8_t state; char nonce[17]; uint32_t ip; uint32_t started; char tok[33]; char ua[28]; };
Pending* pend = nullptr;   // state 0 wait, 1 yes, 2 no / timed out, 3 radio locked

void* ps_alloc(size_t n) { void* p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); if (!p) p = malloc(n); return p; }

void save_sessions() {
  Preferences p;
  if (!p.begin("msweb", false)) return;
  p.putBytes("sess", sess, sizeof(Session) * nsess);
  p.end();
}

void save_flags() {
  Preferences p;
  if (!p.begin("msweb", false)) return;
  p.putBool("on", on); p.putBool("cset", code_is_set); p.putBytes("chash", code_hash, 16); p.putBytes("csalt", code_salt, 8);
  p.end();
}

void ensure() {
  if (mtx) return;
  mtx = xSemaphoreCreateRecursiveMutex();
  sess = (Session*)ps_alloc(sizeof(Session) * MAX_SESSIONS);
  reqs = (Req*)ps_alloc(sizeof(Req) * NREQ);
  pend = (Pending*)ps_alloc(sizeof(Pending));
  memset(sess, 0, sizeof(Session) * MAX_SESSIONS); memset(reqs, 0, sizeof(Req) * NREQ); memset(pend, 0, sizeof(Pending));
  Preferences p;
  if (p.begin("msweb", true)) {
    on = p.getBool("on", true);
    code_is_set = p.getBool("cset", false);
    if (p.getBytesLength("chash") == 16) p.getBytes("chash", code_hash, 16); else code_is_set = false;
    if (p.getBytesLength("csalt") == 8) p.getBytes("csalt", code_salt, 8); else code_is_set = false;
    size_t n = p.getBytesLength("sess");
    if (n && n % sizeof(Session) == 0 && n <= sizeof(Session) * MAX_SESSIONS) { p.getBytes("sess", sess, n); nsess = n / sizeof(Session); }
    p.end();
  }
  for (int i = 0; i < nsess; i++) { sess[i].seen_ms = 0; sess[i].tok[32] = 0; sess[i].ua[27] = 0; }
}

void random_hex(char* out, int bytes) {
  uint8_t b[16];
  for (int i = 0; i < bytes; i += 4) { uint32_t r = esp_random(); memcpy(b + i, &r, (bytes - i) < 4 ? (bytes - i) : 4); }
  hexOf(b, bytes, out);
}

uint32_t rtc_now() { time_t t = time(nullptr); return t > 1700000000 ? (uint32_t)t : 0; }

// adds a session and returns its token (copied into tok_out[33]); the oldest is dropped when 8 are stored
void new_session(uint32_t ip, uint8_t via, const char* ua, char* tok_out) {
  Lock l;
  if (nsess == MAX_SESSIONS) { memmove(&sess[0], &sess[1], sizeof(Session) * (MAX_SESSIONS - 1)); nsess--; }
  Session& s = sess[nsess++];
  memset(&s, 0, sizeof(s));
  random_hex(s.tok, 16);
  s.ip = ip; s.created = rtc_now(); s.seen_ms = millis(); s.via = via;
  strncpy(s.ua, ua ? ua : "", sizeof(s.ua) - 1);
  memcpy(tok_out, s.tok, 33);
  save_sessions();
}

bool tok_eq(const char* a, const char* b) { uint8_t d = 0; for (int i = 0; i < 32; i++) d |= (uint8_t)(a[i] ^ b[i]); return d == 0; }

void hash_code(const char* code, uint8_t out[16]) {
  SHA256 h; uint8_t full[32];
  h.update(code_salt, 8); h.update(code, strlen(code)); h.finalize(full, 32);
  memcpy(out, full, 16);
}

void log_req(uint32_t ip, int status, const char* path) {
  Lock l;
  Req& r = reqs[req_head];
  r.ms = millis(); r.ip = ip; r.status = (uint16_t)status;
  strncpy(r.path, path, sizeof(r.path) - 1); r.path[sizeof(r.path) - 1] = 0;
  req_head = (req_head + 1) % NREQ; if (req_n < NREQ) req_n++;
  req_total++;
}

void ip_str(uint32_t ip, char* out, size_t n) { snprintf(out, n, "%u.%u.%u.%u", (unsigned)(ip & 255), (unsigned)((ip >> 8) & 255), (unsigned)((ip >> 16) & 255), (unsigned)(ip >> 24)); }

// files MeshCore's DataStore / IdentityStore write (keys, prefs, contacts, channel secrets, blobs): never listed or served
bool file_allowed(const char* p) {
  if (!p || p[0] != '/' || strstr(p, "..")) return false;
  static const char* DENY[] = { "/identity", "/_main", "/prefs", "/new_prefs", "/contacts", "/channels", "/adv_blobs" };
  for (const char* d : DENY) if (strncmp(p, d, strlen(d)) == 0) return false;
  if (strcmp(p, "/bl") == 0 || strncmp(p, "/bl/", 4) == 0) return false;
  size_t n = strlen(p);
  if (n >= 3 && strcmp(p + n - 3, ".id") == 0) return false;
  return true;
}
}  // namespace

// ================================================================== MSWebCon (shared API)
namespace MSWebCon {

int sessions(Session* out, int max) { ensure(); Lock l; int n = nsess < max ? nsess : max; memcpy(out, sess, sizeof(Session) * n); return n; }
bool revoke(int i) {
  ensure(); Lock l;
  if (i < 0 || i >= nsess) return false;
  memmove(&sess[i], &sess[i + 1], sizeof(Session) * (nsess - i - 1)); nsess--;
  save_sessions();
  return true;
}
void revokeAll() { ensure(); Lock l; nsess = 0; save_sessions(); }
bool enabled() { ensure(); return on; }
void setEnabled(bool v) { ensure(); Lock l; on = v; save_flags(); }
bool codeSet() { ensure(); return code_is_set; }
void setCode(const char* digits) {
  ensure(); Lock l;
  if (!digits || !*digits) { code_is_set = false; memset(code_hash, 0, 16); }
  else {
    for (int i = 0; i < 8; i += 4) { uint32_t r = esp_random(); memcpy(code_salt + i, &r, 4); }
    hash_code(digits, code_hash); code_is_set = true;
  }
  fails = 0; lock_until = 0;
  save_flags();
}
uint32_t lockoutLeft() { ensure(); Lock l; uint32_t now = millis(); return (lock_until && (int32_t)(lock_until - now) > 0) ? (lock_until - now + 999) / 1000 : 0; }
int recent(Req* out, int max) {
  ensure(); Lock l;
  int n = 0;
  for (int k = 0; k < req_n && n < max; k++) out[n++] = reqs[(req_head - 1 - k + NREQ * 2) % NREQ];
  return n;
}
uint32_t requestCount() { ensure(); return req_total; }
bool pending(uint32_t& ip, char* ua, size_t ua_len) {
  ensure(); Lock l;
  if (!pend->active || pend->state != 0) return false;
  ip = pend->ip; if (ua && ua_len) { strncpy(ua, pend->ua, ua_len - 1); ua[ua_len - 1] = 0; }
  return true;
}
void answer(bool yes) {
  ensure(); Lock l;
  if (!pend->active || pend->state != 0) return;
  if (yes) { new_session(pend->ip, 0, pend->ua, pend->tok); pend->state = 1; }
  else pend->state = 2;
  Serial.printf("WEB approval %s\n", yes ? "allowed" : "refused");
}

}  // namespace MSWebCon

// ================================================================== web task
namespace MSWeb {

static WebServer* server = nullptr;
static TaskHandle_t task = nullptr;
static bool running = false;
static char session_code[7] = "";
static volatile bool is_busy = false;
static volatile int prog = 0;
static volatile bool pack_changed = false;
static char result[80] = "";

// upload state
static const esp_partition_t* part = nullptr;
static size_t written = 0, erased = 0, expected = 0;
static bool reject = false;

// UI loop job handoff
static Job* job = nullptr;
static SemaphoreHandle_t job_mtx = nullptr, job_done = nullptr;
static volatile bool job_pending = false;
static volatile bool shot_streaming = false;

const char* code() { return session_code; }
bool busy() { return is_busy; }
int progress() { return prog; }
bool takePackChanged() { if (pack_changed) { pack_changed = false; return true; } return false; }
const char* lastResult() { return result; }

// web task: hands the filled-in job to the UI loop and waits for it
static bool run_ui(uint32_t timeout_ms) {
  xSemaphoreTake(job_done, 0);   // drop a stale signal from a job that finished after its timeout
  job->status = 500; job->len = 0;
  if (job->out && job->cap) job->out[0] = 0;
  xSemaphoreTake(job_mtx, portMAX_DELAY); job_pending = true; xSemaphoreGive(job_mtx);
  bool ok = xSemaphoreTake(job_done, pdMS_TO_TICKS(timeout_ms)) == pdTRUE;
  if (!ok) {   // the UI loop holds job_mtx while it runs a job, so after this lock it is either done or never started
    xSemaphoreTake(job_mtx, portMAX_DELAY);
    if (job_pending) job_pending = false; else ok = true;
    xSemaphoreGive(job_mtx);
  }
  return ok;
}

void serviceUI() {
  MSAppApi::serviceUI();   // app API calls (own handoff, MSAppApi.cpp)
  if (!job) return;
  shotHousekeeping(shot_streaming);
  if (!job_pending) return;
  if (xSemaphoreTake(job_mtx, 0) != pdTRUE) return;
  if (job_pending) { runJob(*job); job_pending = false; xSemaphoreGive(job_done); }
  xSemaphoreGive(job_mtx);
}

static uint32_t rip() { return (uint32_t)server->client().remoteIP(); }

static void short_ua(char* out, size_t n) {
  String u = server->header("User-Agent");
  const char* b = u.indexOf("Edg/") >= 0 ? "Edge" : u.indexOf("Firefox") >= 0 ? "Firefox" : u.indexOf("Chrome") >= 0 ? "Chrome" :
                  u.indexOf("Safari") >= 0 ? "Safari" : u.indexOf("curl") >= 0 ? "curl" : "Browser";
  const char* o = u.indexOf("iPhone") >= 0 ? "iPhone" : u.indexOf("iPad") >= 0 ? "iPad" : u.indexOf("Android") >= 0 ? "Android" :
                  u.indexOf("Windows") >= 0 ? "Windows" : u.indexOf("Mac OS") >= 0 ? "Mac" : u.indexOf("Linux") >= 0 ? "Linux" : "";
  if (*o) snprintf(out, n, "%s on %s", b, o); else snprintf(out, n, "%s", b);
}

// index of the session in the request's cookie, or -1
static int auth_idx() {
  String c = server->header("Cookie");
  int i = c.indexOf("mst=");
  if (i < 0 || (int)c.length() < i + 4 + 32) return -1;
  const char* t = c.c_str() + i + 4;
  Lock l;
  for (int k = 0; k < nsess; k++) if (tok_eq(sess[k].tok, t)) { sess[k].seen_ms = millis(); return k; }
  return -1;
}

static void send_buf(int status, const char* type, const char* body, size_t len) {
  String path = server->uri();
  log_req(rip(), status, path.c_str());
  server->sendHeader("Cache-Control", "no-store");
  server->setContentLength(len);
  server->send(status, type, "");
  if (len) server->sendContent(body, len);
}
static void send_json(int status, const char* body) { send_buf(status, "application/json", body, strlen(body)); }
static void send_err(int status, const char* msg) {
  char b[160]; JOut o; o.init(b, sizeof(b)); o.raw("{"); o.kstr("error", msg); o.raw("}");
  send_json(status, b);
}

static bool need_auth() {
  if (auth_idx() >= 0) return true;
  send_err(401, "This browser is not approved. Ask the radio or enter the access code.");
  return false;
}
static bool need_post() {
  if (server->hasHeader("X-MS")) return true;
  send_err(403, "Missing X-MS header.");
  return false;
}

// runs the job on the UI loop and sends its JSON reply
static void job_json(size_t cap, uint32_t timeout_ms = 3000) {
  char* buf = (char*)ps_alloc(cap);
  if (!buf) { send_err(503, "Out of memory."); return; }
  job->out = buf; job->cap = cap;
  if (!run_ui(timeout_ms)) send_err(503, "The radio is busy. Try again.");
  else if (job->status != 200) send_err(job->status, buf[0] ? buf : "Failed.");
  else send_buf(200, "application/json", buf, strlen(buf));
  job->out = nullptr; job->cap = 0;
  free(buf);
}

// access code check with lock-out (5 wrong tries -> 5 minutes)
static int check_code(const char* c) {   // 1 ok, 0 wrong, -1 locked out, -2 no code set
  Lock l;
  uint32_t now = millis();
  if (lock_until && (int32_t)(lock_until - now) > 0) return -1;
  lock_until = 0;
  if (!code_is_set) return -2;
  uint8_t h[16]; hash_code(c, h);
  uint8_t d = 0; for (int i = 0; i < 16; i++) d |= h[i] ^ code_hash[i];
  if (d == 0 && strlen(c) >= 4) { fails = 0; return 1; }
  if (++fails >= 5) { fails = 0; lock_until = now + 300000; if (!lock_until) lock_until = 1; Serial.println("WEB access code locked for 5 min"); }
  return 0;
}

static void set_cookie(const char* tok) {
  char c[96]; snprintf(c, sizeof(c), "mst=%s; Path=/; Max-Age=31536000; HttpOnly; SameSite=Strict", tok);
  server->sendHeader("Set-Cookie", c);
}

// ------------------------------------------------------------------ pages and auth
static void handle_root() {
  log_req(rip(), 200, "/");
  server->sendHeader("Cache-Control", "no-store");
  server->send_P(200, "text/html; charset=utf-8", WEBCON_PAGE, sizeof(WEBCON_PAGE) - 1);
}

static void handle_auth() {
  bool a = auth_idx() >= 0;
  char b[160]; JOut o; o.init(b, sizeof(b));
  char ip[16]; ip_str(rip(), ip, sizeof(ip));
  o.raw("{"); o.kbool("auth", a); o.kbool("code_set", codeSet()); o.kuint("lockout", lockoutLeft()); o.kstr("ip", ip); o.raw("}");
  send_json(200, b);
}

static void handle_ask_post() {
  if (!need_post()) return;
  uint32_t ip = rip(), now = millis();
  char ua[28]; short_ua(ua, sizeof(ua));
  char nonce[17];
  {
    Lock l;
    if (pend->active && pend->state == 0 && now - pend->started < 65000 && pend->ip != ip) { send_err(409, "Another browser is waiting for an answer on the radio. Try again in a minute."); return; }
    memset(pend, 0, sizeof(Pending));
    pend->active = true; pend->state = 0; pend->ip = ip; pend->started = now;
    random_hex(pend->nonce, 8); strncpy(pend->ua, ua, sizeof(pend->ua) - 1);
    memcpy(nonce, pend->nonce, 17);
  }
  char ips[16]; ip_str(ip, ips, sizeof(ips));
  job->type = J_ASK;
  snprintf(job->s, sizeof(job->s), "Allow %s (%s) to use this radio's web console? It can read and send your messages.", ips, ua);
  char b[64];
  job->out = b; job->cap = sizeof(b);
  bool ok = run_ui(3000);
  job->out = nullptr; job->cap = 0;
  if (!ok) { Lock l; pend->active = false; send_err(503, "The radio is busy. Try again."); return; }
  if (job->status == 423) { Lock l; pend->state = 3; }
  JOut o; o.init(b, sizeof(b)); o.raw("{"); o.kstr("n", nonce); o.raw("}");
  Serial.printf("WEB approval asked by %s\n", ips);
  send_json(200, b);
}

static void handle_ask_get() {
  String n = server->arg("n");
  const char* st = "no";
  char tok[33] = "";
  {
    Lock l;
    if (!pend->active || n.length() != 16 || strcmp(n.c_str(), pend->nonce) != 0) st = "no";
    else {
      if (pend->state == 0 && millis() - pend->started > 65000) pend->state = 2;
      if (pend->state == 0) st = "wait";
      else if (pend->state == 1) { st = "yes"; memcpy(tok, pend->tok, 33); pend->active = false; }
      else if (pend->state == 3) { st = "locked"; pend->active = false; }
      else { st = "no"; pend->active = false; }
    }
  }
  if (tok[0]) set_cookie(tok);
  char b[48]; snprintf(b, sizeof(b), "{\"state\":\"%s\"}", st);
  send_json(200, b);
}

static void handle_login() {
  if (!need_post()) return;
  String c = server->arg("code");
  int r = check_code(c.c_str());
  if (r == -2) { send_err(400, "No access code is set on this radio."); return; }
  if (r == -1) { char m[80]; snprintf(m, sizeof(m), "Too many wrong codes. Try again in %u s.", (unsigned)lockoutLeft()); send_err(429, m); return; }
  if (r == 0) {
    char m[80]; int left; { Lock l; left = lock_until ? 0 : 5 - fails; }
    if (left) snprintf(m, sizeof(m), "Wrong code (%d tries left).", left); else snprintf(m, sizeof(m), "Wrong code. Code entry is locked for 5 minutes.");
    send_err(403, m); return;
  }
  char ua[28]; short_ua(ua, sizeof(ua));
  char tok[33]; new_session(rip(), 1, ua, tok);
  set_cookie(tok);
  send_json(200, "{\"ok\":true}");
}

static void handle_logout() {
  if (!need_post()) return;
  int i = auth_idx();
  if (i >= 0) revoke(i);
  server->sendHeader("Set-Cookie", "mst=; Path=/; Max-Age=0; HttpOnly; SameSite=Strict");
  send_json(200, "{\"ok\":true}");
}

static void handle_revoke() {
  if (!need_post() || !need_auth()) return;
  if (server->arg("i") == "all") { revokeAll(); send_json(200, "{\"ok\":true}"); return; }
  bool ok = revoke(server->arg("i").toInt());
  if (ok) send_json(200, "{\"ok\":true}"); else send_err(404, "No such browser.");
}

// ------------------------------------------------------------------ UI data
static void handle_status() { if (!need_auth()) return; job->type = J_STATUS; job_json(2048); }
static void handle_convs() { if (!need_auth()) return; job->type = J_CONVS; job_json(12288); }
static void handle_contacts() { if (!need_auth()) return; job->type = J_CONTACTS; job_json(24576); }

static bool arg_key(uint8_t key[6]) {
  String k = server->arg("key");
  return k.length() == 12 && hexTo(k.c_str(), key, 6);
}

static void handle_thread() {
  if (!need_auth()) return;
  job->type = J_THREAD; job->a = server->arg("k").toInt(); job->b = 1;
  if (!arg_key(job->key) || (job->a != 0 && job->a != 1)) { send_err(400, "Bad conversation."); return; }
  job_json(24576);
}

static void handle_send() {
  if (!need_post() || !need_auth()) return;
  job->type = J_SEND; job->a = server->arg("k").toInt();
  if (!arg_key(job->key) || (job->a != 0 && job->a != 1)) { send_err(400, "Bad conversation."); return; }
  String t = server->arg("text"); t.trim();
  if (t.length() == 0 || t.length() > 160) { send_err(400, "Write 1 to 160 characters."); return; }
  strncpy(job->s, t.c_str(), sizeof(job->s) - 1); job->s[sizeof(job->s) - 1] = 0;
  job_json(256);
}

static void handle_tap() {
  if (!need_post() || !need_auth()) return;
  job->type = J_TAP; job->a = server->arg("x").toInt(); job->b = server->arg("y").toInt();
  job_json(128);
}

static void handle_settings() {
  if (!need_auth()) return;
  int me = auth_idx();
  const size_t cap = 4096;
  char* buf = (char*)ps_alloc(cap);
  if (!buf) { send_err(503, "Out of memory."); return; }
  job->type = J_SETTINGS; job->out = buf; job->cap = cap;
  bool ok = run_ui(3000);
  job->out = nullptr; job->cap = 0;
  if (!ok || job->status != 200) { free(buf); send_err(503, "The radio is busy. Try again."); return; }
  JOut o; o.init(buf, cap); o.n = strlen(buf);   // the UI side left the object open
  o.key("browsers"); o.raw("[");
  {
    Lock l;
    uint32_t now = millis();
    for (int i = 0; i < nsess; i++) {
      char ip[16]; ip_str(sess[i].ip, ip, sizeof(ip));
      o.comma(); o.raw("{"); o.knum("i", i); o.kstr("ip", ip); o.kstr("ua", sess[i].ua); o.knum("via", sess[i].via);
      o.kuint("created", sess[i].created); o.kuint("seen_s", sess[i].seen_ms ? (now - sess[i].seen_ms) / 1000 : 0);
      o.kbool("me", i == me); o.raw("}");
    }
  }
  o.raw("]}");
  send_buf(200, "application/json", buf, strlen(buf));
  free(buf);
}

static void handle_set() {
  if (!need_post() || !need_auth()) return;
  String w = server->arg("what"), v = server->arg("v");
  job->type = J_SET;
  job->a = w == "name" ? 1 : w == "bright" ? 2 : w == "timeout" ? 3 : 0;
  if (!job->a) { send_err(400, "Unknown setting."); return; }
  strncpy(job->s, v.c_str(), sizeof(job->s) - 1); job->s[sizeof(job->s) - 1] = 0;
  job_json(256);
}

static void handle_forget() {
  if (!need_post() || !need_auth()) return;
  job->type = J_WIFI_FORGET;
  String s = server->arg("ssid");
  strncpy(job->s, s.c_str(), sizeof(job->s) - 1); job->s[sizeof(job->s) - 1] = 0;
  job_json(256);
}

// ------------------------------------------------------------------ screen (BMP, RGB565 bit fields, top-down)
static void put16(uint8_t* p, uint16_t v) { p[0] = v & 255; p[1] = v >> 8; }
static void put32(uint8_t* p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (v >> (8 * i)) & 255; }

static void handle_screen() {
  if (!need_auth()) return;
  job->type = J_SHOT_BEGIN; job->out = nullptr; job->cap = 0;
  if (!run_ui(3000) || job->status != 200) { send_err(503, "The radio could not draw its screen."); return; }
  int w = job->w, h = job->h, stride = job->stride;
  uint32_t row = (uint32_t)w * 2, pad = (4 - (row & 3)) & 3;
  uint32_t img = (row + pad) * h;
  uint8_t hd[66]; memset(hd, 0, sizeof(hd));
  hd[0] = 'B'; hd[1] = 'M'; put32(hd + 2, 66 + img); put32(hd + 10, 66);
  put32(hd + 14, 40); put32(hd + 18, w); put32(hd + 22, (uint32_t)(-h)); put16(hd + 26, 1); put16(hd + 28, 16);
  put32(hd + 30, 3); put32(hd + 34, img); put32(hd + 38, 2835); put32(hd + 42, 2835);
  put32(hd + 54, 0xF800); put32(hd + 58, 0x07E0); put32(hd + 62, 0x001F);
  log_req(rip(), 200, "/api/screen.bmp");
  server->sendHeader("Cache-Control", "no-store");
  server->setContentLength(66 + img);
  server->send(200, "image/bmp", "");
  server->sendContent((const char*)hd, sizeof(hd));
  shot_streaming = true;
  static const uint8_t zero[4] = { 0, 0, 0, 0 };
  for (int y = 0; y < h && server->client().connected(); ) {
    job->type = J_SHOT_STRIP; job->a = y;
    if (!run_ui(3000) || job->status != 200 || job->rows <= 0) break;
    if ((uint32_t)stride == row && !pad) server->sendContent((const char*)job->data, row * job->rows);
    else for (int r = 0; r < job->rows; r++) {
      server->sendContent((const char*)job->data + (size_t)r * stride, row);
      if (pad) server->sendContent((const char*)zero, pad);
    }
    y += job->rows;
  }
  shot_streaming = false;
  job->type = J_SHOT_END; run_ui(1000);
}

// ------------------------------------------------------------------ files (MeshCore's own files are never listed or served)
static void handle_files() {
  if (!need_auth()) return;
  const size_t cap = 6144;
  char* buf = (char*)ps_alloc(cap);
  if (!buf) { send_err(503, "Out of memory."); return; }
  JOut o; o.init(buf, cap);
  o.raw("{"); o.key("files"); o.raw("[");
  File root = SPIFFS.open("/");
  if (root) {
    File f = root.openNextFile();
    while (f && o.n < cap - 200) {
      const char* p = f.path();
      if (!f.isDirectory() && file_allowed(p)) { o.comma(); o.raw("{"); o.kstr("name", p); o.kuint("size", f.size()); o.raw("}"); }
      f.close();
      f = root.openNextFile();
    }
    root.close();
  }
  o.raw("]"); o.kuint("used", SPIFFS.usedBytes()); o.kuint("total", SPIFFS.totalBytes()); o.raw("}");
  send_buf(200, "application/json", buf, strlen(buf));
  free(buf);
}

static void handle_file() {
  if (!need_auth()) return;
  String n = server->arg("name");
  if (!file_allowed(n.c_str())) { send_err(403, "That file is not available."); return; }
  File f = SPIFFS.open(n, FILE_READ);
  if (!f || f.isDirectory()) { send_err(404, "No such file."); return; }
  log_req(rip(), 200, n.c_str());
  const char* base = strrchr(n.c_str(), '/'); base = base ? base + 1 : n.c_str();
  char cd[80]; snprintf(cd, sizeof(cd), "attachment; filename=\"%s\"", base);
  server->sendHeader("Content-Disposition", cd);
  server->sendHeader("Cache-Control", "no-store");
  server->streamFile(f, "application/octet-stream");
  f.close();
}

// ------------------------------------------------------------------ map pack upload
static void handle_maps_done() {
  log_req(rip(), reject ? 403 : 200, "/maps");
  if (reject && result[0] == 0) { server->send(403, "text/plain", "Not allowed. Approve this browser on the radio, or enter the code shown on the radio's Wi-Fi screen or the access code."); return; }
  if (reject) { server->send(400, "text/plain", result); return; }
  server->send(written > 0 && result[0] == 'D' ? 200 : 400, "text/plain", result);
}

static void handle_maps_upload() {
  HTTPUpload& up = server->upload();
  if (up.status == UPLOAD_FILE_START) {
    String c = server->arg("code");
    bool ok = auth_idx() >= 0 || MSAppApi::authorized(*server);   // approved browser or paired app
    result[0] = 0;
    if (!ok && c.length() == 6 && c == String(session_code)) ok = true;
    if (!ok && c.length()) {
      int r = check_code(c.c_str());
      if (r == 1) ok = true;
      else if (r == -1) snprintf(result, sizeof(result), "Too many wrong codes. Try again in %u s.", (unsigned)lockoutLeft());
    }
    written = erased = 0;
    expected = server->arg("size").toInt();
    if (!ok) { reject = true; return; }
    reject = false;
    part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, (esp_partition_subtype_t)0x40, "maps");
    if (!part) { snprintf(result, sizeof(result), "This firmware has no map partition."); reject = true; return; }
    if (expected > part->size) { snprintf(result, sizeof(result), "File is larger than the map space (%u KB).", (unsigned)(part->size / 1024)); reject = true; return; }
    is_busy = true; prog = 0;
  } else if (up.status == UPLOAD_FILE_WRITE) {
    if (reject || !part) return;
    if (written == 0 && (up.currentSize < 4 || memcmp(up.buf, "MSMP", 4) != 0)) {
      snprintf(result, sizeof(result), "Not a MeshSonar map pack."); reject = true; is_busy = false; return;
    }
    size_t end = written + up.currentSize;
    if (end > part->size) { snprintf(result, sizeof(result), "File is too large."); reject = true; is_busy = false; return; }
    while (erased < end) {   // erase 64 KB ahead of the write position
      size_t len = (part->size - erased) >= 65536 ? 65536 : (part->size - erased);
      esp_partition_erase_range(part, erased, len);
      erased += len;
    }
    esp_partition_write(part, written, up.buf, up.currentSize);
    written = end;
    if (expected) prog = (int)(written * 100 / expected);
  } else if (up.status == UPLOAD_FILE_END) {
    if (reject) return;
    is_busy = false; prog = 100;
    snprintf(result, sizeof(result), "Done: %u KB written. The radio is using the new map.", (unsigned)(written / 1024));
    pack_changed = true;
    Serial.printf("WEB map pack written %u bytes\n", (unsigned)written);
  } else if (up.status == UPLOAD_FILE_ABORTED) {
    is_busy = false;
    snprintf(result, sizeof(result), "Upload stopped. Upload the pack again.");
    pack_changed = true;   // the old pack is partly overwritten: the map closes it until a full pack is written
  }
}

bool authorized(WebServer& s) { return &s == server && (auth_idx() >= 0 || MSAppApi::authorized(s)); }   // browser cookie or app token

static void web_task(void*) {
  for (;;) {
    bool want = on && MSWifi::connected();
    if (want && !running) { server->begin(); running = true; Serial.println("WEB console on"); }
    else if (!on && running) { server->stop(); running = false; Serial.println("WEB console off"); }
    if (running && MSWifi::connected()) server->handleClient();
    MSAppApi::webTick(running);   // mDNS responder for the app API
    vTaskDelay(is_busy ? 1 : 5);
  }
}

void begin() {
  if (server) return;
  ensure();
  job = (Job*)ps_alloc(sizeof(Job));
  memset(job, 0, sizeof(Job));
  job_mtx = xSemaphoreCreateMutex();
  job_done = xSemaphoreCreateBinary();
  snprintf(session_code, sizeof(session_code), "%06u", (unsigned)(esp_random() % 1000000));
  server = new WebServer(80);
  static const char* hdrs[] = { "Cookie", "User-Agent", "X-MS", "Authorization" };   // Authorization: app API token
  server->collectHeaders(hdrs, 4);
  server->on("/", HTTP_GET, handle_root);
  server->on("/api/auth", HTTP_GET, handle_auth);
  server->on("/api/ask", HTTP_POST, handle_ask_post);
  server->on("/api/ask", HTTP_GET, handle_ask_get);
  server->on("/api/login", HTTP_POST, handle_login);
  server->on("/api/logout", HTTP_POST, handle_logout);
  server->on("/api/revoke", HTTP_POST, handle_revoke);
  server->on("/api/status", HTTP_GET, handle_status);
  server->on("/api/convs", HTTP_GET, handle_convs);
  server->on("/api/contacts", HTTP_GET, handle_contacts);
  server->on("/api/thread", HTTP_GET, handle_thread);
  server->on("/api/send", HTTP_POST, handle_send);
  server->on("/api/tap", HTTP_POST, handle_tap);
  server->on("/api/screen.bmp", HTTP_GET, handle_screen);
  server->on("/api/files", HTTP_GET, handle_files);
  server->on("/api/file", HTTP_GET, handle_file);
  server->on("/api/settings", HTTP_GET, handle_settings);
  server->on("/api/set", HTTP_POST, handle_set);
  server->on("/api/wifi/forget", HTTP_POST, handle_forget);
  server->on("/maps", HTTP_POST, handle_maps_done, handle_maps_upload);
  MSOta::registerRoutes(*server);
  MSApps::registerRoutes(*server);
  MSAppApi::registerRoutes(*server);
  server->onNotFound([]() { send_err(404, "Not found"); });
  xTaskCreatePinnedToCore(web_task, "msweb", 4096, nullptr, 1, &task, 0);
  Serial.printf("WEB server on port 80, code %s, console %s\n", session_code, on ? "on" : "off");
}

// ------------------------------------------------------------------ console helpers
void consoleStatus() {
  ensure();
  String ip = MSWifi::ip();
  Serial.printf("WEB url=http://%s on=%d running=%d code_set=%d lockout=%us screen_code=%s requests=%lu stack_free=%u\n",
                ip.length() ? ip.c_str() : "-", on, running, code_is_set, (unsigned)lockoutLeft(), session_code[0] ? session_code : "-",
                (unsigned long)req_total, task ? (unsigned)uxTaskGetStackHighWaterMark(task) : 0);
  Lock l;
  uint32_t now = millis();
  for (int i = 0; i < nsess; i++) {
    char ips[16]; ip_str(sess[i].ip, ips, sizeof(ips));
    Serial.printf("WEB session %d ip=%s via=%s ua=\"%s\" created=%lu seen=%lds ago\n", i, ips, sess[i].via ? "code" : "approved",
                  sess[i].ua, (unsigned long)sess[i].created, sess[i].seen_ms ? (long)((now - sess[i].seen_ms) / 1000) : -1L);
  }
  if (pend->active) { char ips[16]; ip_str(pend->ip, ips, sizeof(ips)); Serial.printf("WEB pending ip=%s state=%u age=%lus\n", ips, pend->state, (unsigned long)((now - pend->started) / 1000)); }
  for (int k = 0; k < req_n; k++) {
    const Req& r = reqs[(req_head - 1 - k + NREQ * 2) % NREQ];
    char ips[16]; ip_str(r.ip, ips, sizeof(ips));
    Serial.printf("WEB req %lus ago %s %u %s\n", (unsigned long)((now - r.ms) / 1000), ips, r.status, r.path);
  }
}

void consoleNewSession(char* tok_out) {
  ensure();
  new_session(0x0100007F, 0, "console", tok_out);   // 127.0.0.1: made on the serial console for testing
}

}  // namespace MSWeb

// OTA (MSOta.cpp) asks through this hook whether the request comes from an approved web console browser
extern "C" bool ms_web_request_approved(WebServer* s) { return s && MSWeb::authorized(*s); }
