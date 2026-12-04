// Drive exports on the radio's local web page (MSWeb, port 80, open on demand):
//   GET  /drives             the page: asks for the 6-digit code shown on the radio's Wi-Fi screen (a paired app's token
//                            in the Authorization header lists the drives at once)
//   POST /drives             code=NNNNNN: the list of drives on the radio, each with CSV, GPX and KML download buttons
//   POST /drives/get         code, id (8 hex), fmt (csv|gpx|kml): the file, streamed
//   GET  /drives/get?id=&fmt=  the same for a paired app (Authorization: Bearer <token>)
// Files are streamed from the SPIFFS drive file one ping at a time (chunked HTTP); no whole-file buffer. Pings inside
// the Drive home zone are never exported (MSDrive::exportNext). Five wrong codes lock the code out for a minute.
// Runs in the web task (MSWeb.cpp); reads the drive engine only through MSDrive's export functions (thread-safe copy).
#include <Arduino.h>
#include <WebServer.h>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <time.h>
#include "MSWifi.h"
#include "MSAppApi.h"
#include "MSDrive.h"
#include "MSDriveExport.h"

namespace MSWebDrives {

static WebServer* S = nullptr;
static uint8_t fails = 0;
static uint32_t lock_until = 0;
static const size_t OUT_CAP = 8192, ROW_CAP = 6144;
static const int LIST_MAX = 64;

static const char STYLE[] PROGMEM = R"HTML(<!doctype html><html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1"><title>MeshSonar radio: drives</title>
<style>
body{margin:0;background:#0A1620;color:#E8F1F4;font:15px/1.45 system-ui,-apple-system,Segoe UI,sans-serif}
main{max-width:640px;margin:0 auto;padding:24px 18px}h1{font-size:22px;margin:0 0 4px}a{color:#3EE0CF}
.muted{color:#9FB6C2}.card{background:#0F1E2A;border:1px solid #263E4E;border-radius:10px;padding:14px 16px;margin:12px 0}
label{display:block;margin:10px 0 4px;color:#9FB6C2}input{font:inherit;color:#E8F1F4;background:#152836;border:1px solid #5D7A8A;border-radius:8px;padding:9px;width:100%;box-sizing:border-box}
button{font:inherit;font-weight:600;margin:10px 8px 0 0;background:#3EE0CF;color:#00201C;border:0;border-radius:8px;padding:9px 16px;cursor:pointer}
.err{color:#FF8A80}
</style></head><body><main>
<h1>Drives on this radio</h1><div class="muted">Download a drive as CSV (MeshMapper import columns), GPX (track) or KML (Google Earth, coloured by SNR). Pings inside your Drive home zone are never exported.</div>
)HTML";
static const char TAIL[] PROGMEM = "<p class=\"muted\"><a href=\"/\">Back to the radio page</a></p></main></body></html>";

enum Auth { A_NONE, A_WRONG, A_LOCKED, A_CODE, A_TOKEN };

static Auth check() {
  if (MSAppApi::authorized(*S)) return A_TOKEN;
  if (S->method() != HTTP_POST || !S->hasArg("code")) return A_NONE;
  if (lock_until && (int32_t)(millis() - lock_until) < 0) return A_LOCKED;
  lock_until = 0;
  String c = S->arg("code"); c.trim();
  const char* code = MSWeb::code();
  if (code[0] && c.length() == 6 && c == code) { fails = 0; return A_CODE; }
  if (++fails >= 5) { fails = 0; lock_until = millis() + 60000; Serial.println("WEB drives: 5 wrong codes, locked for 60 s"); }
  return A_WRONG;
}

// chunked response helpers
static void start(int status, const char* type, const char* disposition) {
  S->setContentLength(CONTENT_LENGTH_UNKNOWN);
  S->sendHeader("Cache-Control", "no-store");
  if (disposition) S->sendHeader("Content-Disposition", disposition);
  S->send(status, type, "");
}
static void put(const char* p, size_t n) { if (n) S->sendContent(p, n); }
static void put(const char* p) { put(p, strlen(p)); }
static void put_P(PGM_P p) { S->sendContent_P(p, strlen_P(p)); }
static void finish() { S->sendContent("", 0); }

static void code_form(const char* msg) {
  start(200, "text/html; charset=utf-8", nullptr);
  put_P(STYLE);
  put("<div class=\"card\"><form method=\"post\" action=\"/drives\">");
  if (msg) { put("<div class=\"err\">"); put(msg); put("</div>"); }
  put("<label for=\"code\">Code shown on the radio's Wi-Fi screen</label><input id=\"code\" name=\"code\" inputmode=\"numeric\" "
      "maxlength=\"6\" autocomplete=\"off\" autofocus><button type=\"submit\">Show drives</button></form></div>");
  put_P(TAIL);
  finish();
}

static void html_text(char* o, size_t n, const char* t) {   // HTML-escaped copy (labels are typed by the user)
  size_t k = 0;
  for (; *t && k + 7 < n; t++) {
    const char* e = nullptr;
    switch (*t) { case '&': e = "&amp;"; break; case '<': e = "&lt;"; break; case '>': e = "&gt;"; break; case '"': e = "&quot;"; break; default: break; }
    if (e) { size_t l = strlen(e); memcpy(o + k, e, l); k += l; } else o[k++] = *t;
  }
  o[k] = 0;
}

static void list_page(Auth a) {
  MSDrive::ExportDrive* d = (MSDrive::ExportDrive*) heap_caps_malloc(sizeof(MSDrive::ExportDrive) * LIST_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  char* b = (char*) heap_caps_malloc(1024, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!d || !b) { if (d) heap_caps_free(d); if (b) heap_caps_free(b); S->send(503, "text/plain", "The radio is short of memory. Try again."); return; }
  int n = MSDrive::exportList(d, LIST_MAX);
  start(200, "text/html; charset=utf-8", nullptr);
  put_P(STYLE);
  if (n == 0) put("<div class=\"card\">No drives on this radio yet. Start one from the Drive tab.</div>");
  // a code holder keeps the code in the forms (the browser posts it again with each download); an app token needs none
  char code[8] = ""; if (a == A_CODE) snprintf(code, sizeof(code), "%s", MSWeb::code());
  for (int i = 0; i < n; i++) {
    char when[40] = "time unknown", lbl[80] = "";
    if (d[i].start > 1700000000UL) { time_t tt = d[i].start; struct tm lt; localtime_r(&tt, &lt); strftime(when, sizeof(when), "%a %b %d %Y, %H:%M", &lt); }
    html_text(lbl, sizeof(lbl), d[i].label);
    uint32_t dur = d[i].end > d[i].start ? d[i].end - d[i].start : 0;
    char title[160];
    if (lbl[0]) snprintf(title, sizeof(title), "%s <span class=\"muted\">%s</span>", lbl, when); else snprintf(title, sizeof(title), "%s", when);
    snprintf(b, 1024,
             "<div class=\"card\"><b>%s</b><div class=\"muted\">%lu pings, %u%% heard%s%lu min, %lu KB on the radio</div>"
             "<form method=\"post\" action=\"/drives/get\"><input type=\"hidden\" name=\"code\" value=\"%s\"><input type=\"hidden\" name=\"id\" value=\"%08lx\">"
             "<button name=\"fmt\" value=\"csv\">CSV</button><button name=\"fmt\" value=\"gpx\">GPX</button><button name=\"fmt\" value=\"kml\">KML</button></form></div>",
             title, (unsigned long)d[i].pings, d[i].heard_pct,
             d[i].running ? ", running now (exports what is saved so far), " : ", ", (unsigned long)(dur / 60), (unsigned long)((d[i].bytes + 1023) / 1024),
             code, (unsigned long)d[i].id);
    put(b);
  }
  if (a == A_TOKEN) put("<p class=\"muted\">Signed in with a paired app.</p>");
  put_P(TAIL);
  finish();
  heap_caps_free(d); heap_caps_free(b);
}

static void handle_page() {
  Auth a = check();
  if (a == A_CODE || a == A_TOKEN) { list_page(a); return; }
  code_form(a == A_WRONG ? "That code is not right. Check the radio's Wi-Fi screen." : a == A_LOCKED ? "Too many wrong codes: wait a minute and try again." : nullptr);
}

static void handle_get() {
  Auth a = check();
  if (a == A_LOCKED) { S->send(429, "text/plain", "Too many wrong codes: wait a minute and try again."); return; }
  if (a != A_CODE && a != A_TOKEN) { S->send(403, "text/plain", "Not allowed. Enter the code shown on the radio's Wi-Fi screen at /drives."); return; }
  String ids = S->arg("id"), fs = S->arg("fmt");
  int f = fs == "csv" ? 0 : fs == "gpx" ? 1 : fs == "kml" ? 2 : -1;
  char* end = nullptr;
  uint32_t id = strtoul(ids.c_str(), &end, 16);
  if (f < 0 || ids.length() != 8 || !end || *end) { S->send(400, "text/plain", "Ask for id=<8 hex digits> and fmt=csv, gpx or kml."); return; }
  char* out = (char*) heap_caps_malloc(OUT_CAP + ROW_CAP, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  MSDriveExport::Ping* pg = (MSDriveExport::Ping*) heap_caps_malloc(sizeof(MSDriveExport::Ping), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  MSDriveExport::DriveMeta m;
  void* cur = (out && pg) ? MSDrive::exportOpen(id, &m) : nullptr;
  if (!cur) {
    if (out) heap_caps_free(out);
    if (pg) heap_caps_free(pg);
    if (out && pg) S->send(404, "text/plain", "No such drive on this radio."); else S->send(503, "text/plain", "The radio is short of memory. Try again.");
    return;
  }
  char* row = out + OUT_CAP;
  static const char* EXT[] = { "csv", "gpx", "kml" };
  static const char* TYPE[] = { "text/csv; charset=utf-8", "application/gpx+xml", "application/vnd.google-earth.kml+xml" };
  char fn[48], disp[80];
  MSDriveExport::fileName(fn, sizeof(fn), m, EXT[f]);
  snprintf(disp, sizeof(disp), "attachment; filename=\"%s\"", fn);
  start(200, TYPE[f], disp);
  size_t len = 0;
  auto add = [&](int n) {
    if (n <= 0) return;   // a row that does not fit (cannot happen at 6 KB: 32 echoes take ~4.3 KB) is left out
    if (len + (size_t)n > OUT_CAP) { put(out, len); len = 0; vTaskDelay(1); }
    memcpy(out + len, row, n); len += n;
  };
  add(f == 0 ? MSDriveExport::csvHeader(row, ROW_CAP) : f == 1 ? MSDriveExport::gpxHeader(row, ROW_CAP, m) : MSDriveExport::kmlHeader(row, ROW_CAP, m));
  uint32_t np = 0;
  while (MSDrive::exportNext(cur, *pg)) {
    add(f == 0 ? MSDriveExport::csvRows(row, ROW_CAP, *pg) : f == 1 ? MSDriveExport::gpxPoint(row, ROW_CAP, *pg) : MSDriveExport::kmlPlacemark(row, ROW_CAP, *pg));
    np++;
    if (!S->client().connected()) break;   // the browser gave up
  }
  if (f == 1) add(MSDriveExport::gpxFooter(row, ROW_CAP));
  if (f == 2) add(MSDriveExport::kmlFooter(row, ROW_CAP));
  put(out, len);
  finish();
  Serial.printf("WEB drive export %08lx %s: %lu pings, %lu left out (home zone)\n", (unsigned long)id, EXT[f], (unsigned long)np, (unsigned long)MSDrive::exportSkippedHome(cur));
  MSDrive::exportClose(cur);
  heap_caps_free(out); heap_caps_free(pg);
}

void registerRoutes(WebServer& s) {
  S = &s;
  s.on("/drives", HTTP_GET, handle_page);
  s.on("/drives", HTTP_POST, handle_page);
  s.on("/drives/get", HTTP_GET, handle_get);
  s.on("/drives/get", HTTP_POST, handle_get);
}

}  // namespace MSWebDrives
