// Settings backup and restore (0.4 Phase 7). See MSBackup.h for the routes and MSBackupFmt.h for the file.
//
// Memory: the web task (4 KB stack) keeps only small locals. The reply piece (6 KB), a restore request's body and the
// parsed restore items are PSRAM buffers made for the request and freed after it. The file is never held whole on the
// radio: a backup streams piece by piece (HTTP chunked), and the page sends a restore in small requests.
// Time: each UI-loop step writes one piece (about 12 contacts, each read back from flash) or pushes a few command frames,
// well under the loop's 200 ms budget.
#include "MSBackup.h"
#include "MSBackupFmt.h"
#include "MSJson.h"
#include "MSWifi.h"
#include "MSAppApi.h"
#include "MSTcp.h"
#include "MSCmd.h"
#include "MSFwId.h"
#include "MSUIPriv.h"
#include <WebServer.h>
#include <Preferences.h>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>

using namespace MSBackupFmt;

namespace MSBackup {

static WebServer* srv = nullptr;
static void* ps_alloc(size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
static Scratch* scratch() {
  static Scratch* s = nullptr;
  if (!s) { s = (Scratch*)ps_alloc(sizeof(Scratch)); if (s) setScratch(s); }
  return s;
}

// ------------------------------------------------------------------ NVS
struct NvsStore : Store {
  bool get(const Key& k, Val& v) override {
    Preferences p;
    if (!p.begin(k.ns, true)) return false;
    bool ok = p.isKey(k.key);
    if (ok) {
      switch (k.type) {
        case T_BOOL: v.num = p.getBool(k.key, false); break;
        case T_U8: v.num = p.getUChar(k.key, 0); break;
        case T_U16: v.num = p.getUShort(k.key, 0); break;
        case T_U32: v.num = p.getUInt(k.key, 0); break;
        case T_I32: v.num = p.getInt(k.key, 0); break;
        case T_STR: { String s = p.getString(k.key, ""); ok = s.length() <= k.max; if (ok) strlcpy(v.str, s.c_str(), sizeof(v.str)); break; }
        case T_BLOB: {
          size_t n = p.getBytesLength(k.key);
          ok = n > 0 && n <= k.max && n <= sizeof(v.blob);
          if (ok) v.blob_len = (uint16_t)p.getBytes(k.key, v.blob, n);
          break;
        }
        default: ok = false;
      }
    }
    p.end();
    return ok;
  }
  bool put(const Key& k, const Val& v) override {
    Preferences p;
    if (!p.begin(k.ns, false)) return false;
    bool ok = true;
    switch (k.type) {
      case T_BOOL: ok = p.putBool(k.key, v.num != 0) > 0; break;
      case T_U8: ok = p.putUChar(k.key, (uint8_t)v.num) > 0; break;
      case T_U16: ok = p.putUShort(k.key, (uint16_t)v.num) > 0; break;
      case T_U32: ok = p.putUInt(k.key, (uint32_t)v.num) > 0; break;
      case T_I32: ok = p.putInt(k.key, (int32_t)v.num) > 0; break;
      case T_STR: p.putString(k.key, v.str); break;   // "" writes 0 bytes and is still right
      case T_BLOB: ok = v.blob_len ? p.putBytes(k.key, v.blob, v.blob_len) == v.blob_len : p.remove(k.key); break;
      default: ok = false;
    }
    p.end();
    return ok;
  }
};

// ------------------------------------------------------------------ UI loop jobs
enum Kind : uint8_t { J_HEAD, J_CHANNELS, J_CONTACTS, J_R_SETTINGS, J_R_CHANNELS, J_R_CONTACTS, J_FINISH };
enum State : uint8_t { S_IDLE, S_PENDING, S_RUNNING, S_DONE };
struct Job {
  volatile uint8_t state; uint8_t kind;
  // backup piece: items from cursor; next = cursor after this piece (-1 = no more)
  int cursor, next;
  Out o;
  // restore: the request body, then the parsed items being sent to MeshCore
  const char* body; size_t blen;
  int n_items, sent, ok, skipped;
  bool restart;
  char msg[120];
};
static Job job;
static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
static void* items = nullptr;                 // PSRAM: Channel[MAX_CH] or Contact[MAX_CT]
static const int MAX_CH = 40, MAX_CT = 10;
static uint32_t restart_at = 0;
static bool settings_written = false;         // a restore wrote settings: the page offers the restart

static bool step_head() {
  Out& o = job.o;
  const char* nm = the_mesh.getNodePrefs()->node_name;
  char k6[13]; MSUI::hex6(the_mesh.self_id.pub_key, k6);
  o.put('{');
  o.kstr("format", FORMAT); o.knum("version", VERSION); o.kstr("fw", MS_FW_VERSION); o.kstr("board", MS_FW_BOARD);
  o.kstr("name", nm); o.kstr("key6", k6); o.knum("created", rtc_clock.getCurrentTime());
  o.key("info"); o.put('{');
  o.knum("paired_apps", MSAppApi::tokenCount());
  o.knum("trusted_wifi_apps", MSTcp::trustedCount());
  o.key("wifi_networks"); o.put('[');
  for (int i = 0; i < MSWifi::savedCount(); i++) { o.sep(); o.str(MSWifi::savedSsid(i)); }   // names only: never the password
  o.put(']');
  o.put('}');
  NvsStore st;
  writeSettings(o, st, (1u << G_COUNT) - 1);
  return !o.full;
}

// one piece of items: write whole items until the buffer is nearly full; next = where the next piece starts
static void step_channels() {
  Out& o = job.o; int i = job.cursor;
  ChannelDetails ch;
  for (; i < MAX_GROUP_CHANNELS; i++) {
    if (!the_mesh.getChannel(i, ch) || !ch.name[0]) continue;
    Channel c; c.idx = i; strlcpy(c.name, ch.name, sizeof(c.name)); memcpy(c.key, ch.channel.secret, 16);
    size_t before = o.n;
    if (job.ok || job.n_items) o.put(',');   // n_items: items earlier pieces sent
    writeChannel(o, c);
    if (o.full) { o.n = before; o.p[o.n] = 0; o.full = false; break; }
    job.ok++;
  }
  job.next = i >= MAX_GROUP_CHANNELS ? -1 : i;
}

static void step_contacts() {
  Out& o = job.o;
  Contact* c = (Contact*)items;   // one Contact of scratch (items is big enough)
  ContactsIterator it = the_mesh.startContactsIterator();
  ContactInfo ci; int i = 0;
  while (i < job.cursor && it.hasNext(&the_mesh, ci)) i++;   // skip what earlier pieces sent
  bool more = false;
  while (it.hasNext(&the_mesh, ci)) {
    memset(c, 0, sizeof(*c));
    memcpy(c->pub, ci.id.pub_key, 32); strlcpy(c->name, ci.name, sizeof(c->name));
    c->type = ci.type; c->flags = ci.flags; c->path_len = ci.out_path_len;
    memcpy(c->path, ci.out_path, sizeof(c->path) < sizeof(ci.out_path) ? sizeof(c->path) : sizeof(ci.out_path));
    c->lat = ci.gps_lat; c->lon = ci.gps_lon; c->advert_ts = ci.last_advert_timestamp; c->lastmod = ci.lastmod;
    uint8_t len = the_mesh.exportContact(ci, c->advert);   // MeshCore's export: the last signed advert (may be none)
    c->advert_len = len <= sizeof(c->advert) ? len : 0;
    size_t before = o.n;
    if (job.ok || job.n_items) o.put(',');
    writeContact(o, *c);
    if (o.full) { o.n = before; o.p[o.n] = 0; o.full = false; more = true; break; }
    job.ok++; i++;
  }
  job.next = more ? i : -1;
}

static void start_restore_settings() {
  const char* b = job.body; const char* e = b + job.blen;
  uint32_t mask = 0;
  const char* arr = MSJson::get(b, e, "groups");
  for (const char* g = arr ? MSJson::first(arr, e) : nullptr; g; g = MSJson::next(g, e)) {
    char n[16]; if (MSJson::str(g, e, n, sizeof(n))) { int gi = groupByName(n, strlen(n)); if (gi >= 0) mask |= 1u << gi; }
  }
  const char* set = MSJson::get(b, e, "settings");
  if (!mask || !set) { snprintf(job.msg, sizeof(job.msg), "No settings groups chosen."); return; }
  NvsStore st; int skipped = 0;
  job.ok = readSettings(set, e, mask, st, &skipped);
  job.skipped = skipped;
  if (job.ok) settings_written = true;
  snprintf(job.msg, sizeof(job.msg), "%d settings restored%s", job.ok, skipped ? " (some values were not valid and were left as they are)" : "");
  Serial.printf("BACKUP restored %d settings, skipped %d (groups 0x%X)\n", job.ok, skipped, (unsigned)mask);
}

// parse the batch into items; the frames then go out over the following loops as the command queue has room
static bool start_restore_list(bool channels) {
  const char* b = job.body; const char* e = b + job.blen;
  const char* arr = MSJson::get(b, e, channels ? "channels" : "contacts");
  job.n_items = 0; job.sent = 0;
  int cap = channels ? MAX_CH : MAX_CT;
  for (const char* x = arr ? MSJson::first(arr, e) : nullptr; x; x = MSJson::next(x, e)) {
    if (job.n_items >= cap) { job.skipped++; continue; }
    bool good = channels ? readChannel(x, e, ((Channel*)items)[job.n_items]) && ((Channel*)items)[job.n_items].idx < MAX_GROUP_CHANNELS
                         : readContact(x, e, ((Contact*)items)[job.n_items]);
    if (good) job.n_items++; else job.skipped++;
  }
  return arr != nullptr;
}
static bool push_some(bool channels) {   // true = all sent
  while (job.sent < job.n_items && MSCmd::queueFree() > 1) {   // leave one slot for the screens' own commands
    if (channels) {
      const Channel& c = ((Channel*)items)[job.sent];
      MSCmd::setChannel(c.idx, c.name, c.key);
    } else {
      const Contact& k = ((Contact*)items)[job.sent];
      ContactInfo ci; memset(&ci, 0, sizeof(ci));
      memcpy(ci.id.pub_key, k.pub, 32); strlcpy(ci.name, k.name, sizeof(ci.name));
      ci.type = k.type; ci.flags = k.flags; ci.out_path_len = k.path_len; memcpy(ci.out_path, k.path, sizeof(ci.out_path));
      ci.gps_lat = k.lat; ci.gps_lon = k.lon; ci.last_advert_timestamp = k.advert_ts; ci.lastmod = k.lastmod;
      if (!MSCmd::putContact(ci)) break;
    }
    job.sent++; job.ok++;
  }
  return job.sent >= job.n_items;
}

void serviceUI() {
  if (restart_at && (int32_t)(millis() - restart_at) >= 0) { Serial.println("BACKUP restarting to load the restored settings"); delay(50); ESP.restart(); }
  if (job.state != S_PENDING && job.state != S_RUNNING) return;
  bool first = false;
  portENTER_CRITICAL(&mux);
  if (job.state == S_PENDING) { job.state = S_RUNNING; first = true; }
  portEXIT_CRITICAL(&mux);
  if (!scratch() || !items) { snprintf(job.msg, sizeof(job.msg), "Out of memory."); job.ok = -1; job.state = S_DONE; return; }
  bool done = true;
  switch (job.kind) {
    case J_HEAD: if (!step_head()) job.ok = -1; break;
    case J_CHANNELS: step_channels(); break;
    case J_CONTACTS: step_contacts(); break;
    case J_R_SETTINGS: start_restore_settings(); break;
    case J_R_CHANNELS: case J_R_CONTACTS: {
      bool ch = job.kind == J_R_CHANNELS;
      if (first && !start_restore_list(ch)) { snprintf(job.msg, sizeof(job.msg), "No %s in the request.", ch ? "channels" : "contacts"); break; }
      done = push_some(ch);
      if (done) snprintf(job.msg, sizeof(job.msg), "%d %s sent to the radio", job.ok, ch ? "channels" : "contacts");
      break;
    }
    case J_FINISH: {
      int nc = the_mesh.getNumContacts(), nch = 0; ChannelDetails cd;
      for (int i = 0; i < MAX_GROUP_CHANNELS; i++) if (the_mesh.getChannel(i, cd) && cd.name[0]) nch++;
      // contacts are saved by MeshCore 5 s after the last change: restart after that
      if (job.restart && settings_written) restart_at = millis() + 8000;
      snprintf(job.msg, sizeof(job.msg), "{\"contacts\":%d,\"channels\":%d,\"restart\":%s}", nc, nch, restart_at ? "true" : "false");
      if (restart_at) MSUI::toast("Restore", "Settings restored. The radio restarts in a few seconds to load them.", -1);
      else MSUI::toast("Restore", "Restored from a backup file", -1);
      break;
    }
  }
  if (done) job.state = S_DONE;
}

// web task: hand the job to the UI loop and wait. A job not started within timeout_ms is withdrawn; one that started is
// always waited for (every job is short).
static bool run(uint8_t kind, uint32_t timeout_ms) {
  uint32_t t0 = millis();
  while (job.state != S_IDLE) { if (millis() - t0 > 3000) return false; vTaskDelay(pdMS_TO_TICKS(10)); }   // a previous request's job
  job.kind = kind; job.ok = 0; job.skipped = 0; job.msg[0] = 0; job.next = -1;
  portENTER_CRITICAL(&mux); job.state = S_PENDING; portEXIT_CRITICAL(&mux);
  for (;;) {
    if (job.state == S_DONE) { job.state = S_IDLE; return true; }
    if (millis() - t0 > timeout_ms) {
      bool withdrawn = false;
      portENTER_CRITICAL(&mux); if (job.state == S_PENDING) { job.state = S_IDLE; withdrawn = true; } portEXIT_CRITICAL(&mux);
      if (withdrawn) return false;
    }
    vTaskDelay(pdMS_TO_TICKS(job.state == S_RUNNING ? 5 : 10));
  }
}

#ifdef MS_TDECK_UI
static bool ensure_items();
static char* cf = nullptr; static size_t cf_n = 0, cf_cap = 0; static int cf_at = 0, cf_cur = 0, cf_tot = 0, cf_ch = 0, cf_ct = 0, cf_set = 0; static const char* cf_x = nullptr;
static bool cf_add(const char* t, size_t n) {
  if (cf_n + n + 1 > cf_cap) { size_t c = cf_cap + n + 65536; char* q = (char*) heap_caps_realloc(cf, c, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); if (!q) return false; cf = q; cf_cap = c; }
  memcpy(cf + cf_n, t, n); cf_n += n; cf[cf_n] = 0; return true;
}
static int cf_fail() { free(cf); cf = nullptr; cf_at = 0; return -1; }
bool cardSaveBegin() {
  if (cf || job.state != S_IDLE || !ensure_items()) return false;
  cf_cap = 65536; cf = (char*)ps_alloc(cf_cap); if (!cf) return false;
  cf_n = 0; cf_at = 0; cf_cur = cf_tot = cf_ch = cf_ct = 0; return true;
}
int cardSaveStep(char** file, size_t* len, int* channels, int* contacts) {
  if (!cf || job.state != S_IDLE) return cf ? 0 : -1;    // the web page is making a backup: wait
  static char* piece = nullptr; if (!piece) piece = (char*)ps_alloc(6144); if (!piece) return cf_fail();
  job.o.init(piece, 6144); job.ok = 0;
  if (cf_at == 0) { if (!step_head() || !cf_add(piece, job.o.n) || !cf_add(",\"channels\":[", 13)) return cf_fail(); cf_at = 1; return 0; }
  job.cursor = cf_cur; job.n_items = cf_tot; job.next = -1;
  if (cf_at == 1) step_channels(); else step_contacts();
  if (!cf_add(piece, job.o.n)) return cf_fail();
  cf_tot += job.ok; cf_cur = job.next;
  if (job.next >= 0 && job.ok) return 0;
  if (cf_at == 1) { cf_ch = cf_tot; cf_tot = cf_cur = 0; cf_at = 2; return cf_add("],\"contacts\":[", 14) ? 0 : cf_fail(); }
  cf_ct = cf_tot; if (!cf_add("]}", 2)) return cf_fail();
  *file = cf; *len = cf_n; *channels = cf_ch; *contacts = cf_ct; cf = nullptr; return 1;
}
bool cardRestoreBegin(char* file, size_t len) {
  char f[24] = ""; if (cf || job.state != S_IDLE || !ensure_items() || !MSJson::getStr(file, file + len, "format", f, sizeof(f)) || strcmp(f, FORMAT)) return false;
  cf = file; cf_n = len; cf_at = 0; cf_ch = cf_ct = cf_set = 0; cf_x = nullptr; return true;
}
int cardRestoreStep(int* settings, int* channels, int* contacts) {
  if (!cf) return -1; const char* e = cf + cf_n; *settings = cf_set; *channels = cf_ch; *contacts = cf_ct;
  if (cf_at == 0) { const char* q = MSJson::get(cf, e, "settings"); NvsStore st; int sk = 0; if (q) cf_set = readSettings(q, e, (1u << G_COUNT) - 1, st, &sk); cf_at = 1; return 0; }
  if (cf_at == 1 || cf_at == 3) { const char* q = MSJson::get(cf, e, cf_at == 1 ? "channels" : "contacts"); cf_x = q ? MSJson::first(q, e) : nullptr; cf_at++; return 0; }
  for (int k = 0; k < 4 && cf_x && MSCmd::queueFree() > 1; k++) {     // a few each pass, as the queue to MeshCore has room
    if (cf_at == 2) { Channel& c = *(Channel*)items; if (readChannel(cf_x, e, c) && c.idx < MAX_GROUP_CHANNELS) { MSCmd::setChannel(c.idx, c.name, c.key); cf_ch++; } }
    else {
      Contact& q = *(Contact*)items; if (readContact(cf_x, e, q)) {
        ContactInfo ci; memset(&ci, 0, sizeof(ci)); memcpy(ci.id.pub_key, q.pub, 32); strlcpy(ci.name, q.name, sizeof(ci.name));
        ci.type = q.type; ci.flags = q.flags; ci.out_path_len = q.path_len; memcpy(ci.out_path, q.path, sizeof(ci.out_path)); ci.gps_lat = q.lat; ci.gps_lon = q.lon; ci.last_advert_timestamp = q.advert_ts; ci.lastmod = q.lastmod;
        if (!MSCmd::putContact(ci)) return 0; cf_ct++;
      }
    }
    cf_x = MSJson::next(cf_x, e);
  }
  if (cf_x) return 0;
  if (cf_at == 2) { cf_at = 3; return 0; }
  free(cf); cf = nullptr; *channels = cf_ch; *contacts = cf_ct; if (cf_set) restart_at = millis() + 10000;    // contacts are saved 5 s after the last one
  return 1;
}
#endif

// ------------------------------------------------------------------ web routes (web task)
static uint8_t bad_codes = 0; static uint32_t locked_until = 0;
static void send_text(int status, const char* t) { srv->sendHeader("Cache-Control", "no-store"); srv->send(status, "text/plain; charset=utf-8", t); }
static bool authorized() {
  if (MSAppApi::authorized(*srv)) return true;
  if (locked_until && (int32_t)(locked_until - millis()) > 0) { send_text(429, "Too many wrong codes. Wait a minute and try again."); return false; }
  String c = srv->arg("code");
  if (c.length() == 6 && c == String(MSWeb::code())) { bad_codes = 0; return true; }
  if (++bad_codes >= 5) { bad_codes = 0; locked_until = millis() + 60000; }
  send_text(403, "Wrong code. Type the 6-digit code shown on the radio's Wi-Fi screen.");
  return false;
}
static bool ensure_items() {
  if (!items) items = ps_alloc(sizeof(Contact) * MAX_CT > sizeof(Channel) * MAX_CH ? sizeof(Contact) * MAX_CT : sizeof(Channel) * MAX_CH);
  return items && scratch();
}

static void h_backup() {
  if (!authorized()) return;
  if (!ensure_items()) { send_text(503, "Out of memory."); return; }
  const size_t CAP = 6144;
  char* buf = (char*)ps_alloc(CAP);
  if (!buf) { send_text(503, "Out of memory."); return; }
  job.o.init(buf, CAP);
  if (!run(J_HEAD, 5000) || job.ok < 0) { free(buf); send_text(503, "The radio is busy. Try again."); return; }
  char fn[80]; char nm[13]; MSUI::hex6(the_mesh.self_id.pub_key, nm);
  snprintf(fn, sizeof(fn), "attachment; filename=\"meshsonar-backup-%s.json\"", nm);
  srv->sendHeader("Content-Disposition", fn);
  srv->sendHeader("Cache-Control", "no-store");
  srv->setContentLength(CONTENT_LENGTH_UNKNOWN);
  srv->send(200, "application/json", "");
  srv->sendContent(buf, job.o.n);
  int nch = 0, nct = 0;
  for (int pass = 0; pass < 2; pass++) {   // channels, then contacts
    srv->sendContent(pass == 0 ? ",\"channels\":[" : "],\"contacts\":[");
    int cursor = 0, total = 0;
    do {
      job.o.init(buf, CAP); job.cursor = cursor; job.n_items = total;
      if (!run(pass == 0 ? J_CHANNELS : J_CONTACTS, 5000)) break;   // keeps the file valid JSON, just shorter
      // ok = items in this piece; n_items = the running total (for the commas between pieces)
      total += job.ok;
      if (job.o.n) srv->sendContent(buf, job.o.n);
      if (job.next < 0 || job.ok == 0) break;
      cursor = job.next;
    } while (true);
    (pass == 0 ? nch : nct) = total;
  }
  srv->sendContent("]}");
  srv->sendContent("");   // end of the chunked reply
  free(buf);
  Serial.printf("BACKUP sent: %d channels, %d contacts\n", nch, nct);
}

// restore steps: the body (JSON, up to 24 KB) is copied to PSRAM and handed to the UI loop
static void h_restore(uint8_t kind) {
  if (!authorized()) return;
  if (!ensure_items()) { send_text(503, "Out of memory."); return; }
  const String& body = srv->arg("plain");
  if (body.length() < 2 || body.length() > 24576) { send_text(400, "Send the restore as a JSON body (up to 24 KB per request)."); return; }
  char* b = (char*)ps_alloc(body.length() + 1);
  if (!b) { send_text(503, "Out of memory."); return; }
  memcpy(b, body.c_str(), body.length() + 1);
  job.body = b; job.blen = body.length();
  job.restart = false;
  if (kind == J_FINISH) job.restart = MSJson::getBool(b, b + job.blen, "restart", false);
  bool ok = run(kind, 15000);
  job.body = nullptr;
  free(b);
  if (!ok) { send_text(503, "The radio is busy. Try again."); return; }
  char out[200];
  if (kind == J_FINISH) snprintf(out, sizeof(out), "%s", job.msg);
  else snprintf(out, sizeof(out), "{\"ok\":%d,\"skipped\":%d,\"message\":\"%s\"}", job.ok, job.skipped, job.msg);
  srv->sendHeader("Cache-Control", "no-store");
  srv->send(200, "application/json", out);
}

void registerRoutes(WebServer& server) {
  srv = &server;
  memset(&job, 0, sizeof(job));
  server.on("/backup", HTTP_POST, h_backup);
  server.on("/restore/settings", HTTP_POST, []() { h_restore(J_R_SETTINGS); });
  server.on("/restore/channels", HTTP_POST, []() { h_restore(J_R_CHANNELS); });
  server.on("/restore/contacts", HTTP_POST, []() { h_restore(J_R_CONTACTS); });
  server.on("/restore/finish", HTTP_POST, []() { h_restore(J_FINISH); });
}

// ------------------------------------------------------------------ console (UI loop)
void console(const char* arg) {
  if (!scratch()) { Serial.println("ERR out of memory"); return; }
  const size_t CAP = 4096;
  char* buf = (char*)ps_alloc(CAP);
  if (!buf) { Serial.println("ERR out of memory"); return; }
  Out o; o.init(buf, CAP);
  NvsStore st;
  int n = writeSettings(o, st, (1u << G_COUNT) - 1);
  int nch = 0; ChannelDetails cd;
  for (int i = 0; i < MAX_GROUP_CHANNELS; i++) if (the_mesh.getChannel(i, cd) && cd.name[0]) nch++;
  Serial.printf("BACKUP holds %d settings, %d channels, %d contacts, %d Wi-Fi network names (no passwords); web page %s\n",
                n, nch, the_mesh.getNumContacts(), MSWifi::savedCount(), MSWeb::isOpen() ? "open" : "closed (Wi-Fi screen > Phone or computer)");
  if (arg && strcmp(arg, "settings") == 0) { Serial.println(buf); }
  free(buf);
}

}  // namespace MSBackup
