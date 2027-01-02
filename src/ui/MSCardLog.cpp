// MeshSonar Firmware (GPL-3.0). See MSCardLog.h.
#include "MSBig.h"
#include "MSCardLog.h"
#include "UITask.h"
#include "MSSd.h"
#include "MSUplink.h"
#include "MSDrive.h"
#include "MSDriveExport.h"
#include <Preferences.h>
#include <FS.h>
#include <esp_heap_caps.h>
#include <time.h>

namespace MSCardLog {
static const size_t CAP = 16384, OUT = 16384, ROW = 6144;
struct Buf { char* b; size_t n; uint32_t lost, rows; };      // whole lines, oldest first
static Buf bp = {}, bm = {};
static int8_t fl = -1; static uint32_t faults = 0;
static uint8_t flags() { if (fl < 0) { Preferences p; fl = p.begin("mssd", true) ? p.getUChar("keep", DRIVES) : DRIVES; p.end(); } return fl; }
static uint32_t rtc() { return rtc_clock.getCurrentTime(); }
static void* big(size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
static void iso(char* o, uint32_t t) { time_t x = t; struct tm g; gmtime_r(&x, &g); strftime(o, 24, "%Y-%m-%dT%H:%M:%SZ", &g); }

static void put(Buf& q, const char* s, size_t n) {
  if (!q.b && !(q.b = (char*)big(CAP))) return;
  if (q.n + n > CAP) { q.lost++; return; }
  memcpy(q.b + q.n, s, n); q.n += n; q.rows++;
}
static void raw(const uint8_t* d, size_t len, int8_t snr4) {
  if (!(flags() & PACKETS) || !MSSd::mounted() || len < 2) return;
  static const char* const RT[4] = { "flood scoped", "flood", "direct", "direct scoped" };
  static const char* const TY[16] = { "request", "response", "message", "ack", "advert", "channel message", "channel data", "anonymous request", "path", "trace", "multipart", "control", "12", "13", "14", "custom" };
  int rt = d[0] & 3; size_t at = 1 + (rt == 0 || rt == 3 ? 4 : 0); int hops = at < len ? d[at] & 63 : 0;
  MS_BIG(char, s, [640]); iso(s, rtc()); int n = strlen(s);
  n += snprintf(s + n, sizeof(s) - n, ",%s,%s,%d,%.2f,%d,%u,", TY[(d[0] >> 2) & 15], RT[rt], hops, snr4 / 4.0f, (int)MSUplink::lastRawRssi(), (unsigned)len);
  for (size_t i = 0; i < len && n + 4 < (int)sizeof(s); i++) n += sprintf(s + n, "%02X", d[i]);
  s[n++] = '\n'; put(bp, s, n);
}
static int quoted(char* o, const char* t) { int n = 0; o[n++] = '"'; for (; *t; t++) { if (*t == '"') o[n++] = '"'; o[n++] = *t == '\n' || *t == '\r' ? ' ' : *t; } o[n++] = '"'; return n; }
void message(const MSMessage& m) {
  if (!(flags() & MESSAGES) || !MSSd::mounted() || m.kind > MK_ROOM_IN) return;
  MS_BIG(char, s, [700]); bool mine = m.kind == MK_DM_OUT || m.kind == MK_CH_OUT, ch = m.kind == MK_CH_IN || m.kind == MK_CH_OUT;
  iso(s, msWhen(&m)); int n = strlen(s); n += snprintf(s + n, sizeof(s) - n, ",%s,", ch ? "channel" : m.kind == MK_ROOM_IN ? "room" : "direct");
  n += quoted(s + n, m.peer); s[n++] = ','; n += quoted(s + n, mine ? "You" : m.sender[0] ? m.sender : ch ? "" : m.peer); s[n++] = ','; n += quoted(s + n, m.text); s[n++] = '\n';
  put(bm, s, n);
}
bool on(What w) { return flags() & w; }
static void hear() { static bool hooked = false; if (flags() & PACKETS) { if (!hooked) hooked = MSUplink::addRawListener(raw); MSUplink::setTapForced(true, 4); } else MSUplink::setTapForced(false, 4); }
void set(What w, bool on) { uint8_t f = flags(); fl = on ? f | w : f & ~w; Preferences p; if (p.begin("mssd", false)) { p.putUChar("keep", fl); p.end(); } hear(); }

static bool dir(const char* d) { fs::FS* c = MSSd::fs(); if (!c->exists("/meshsonar")) c->mkdir("/meshsonar"); return c->exists(d) || c->mkdir(d); }
static void flush(Buf& q, const char* d, const char* fmt, const char* head) {
  if (!q.n) return;
  time_t t = rtc(); struct tm l; localtime_r(&t, &l); char day[16], p[64]; strftime(day, sizeof(day), fmt, &l); snprintf(p, sizeof(p), "%s/%s.csv", d, day);
  MSSd::lock(); File f; bool ok = dir(d); bool fresh = ok && !MSSd::fs()->exists(p);   // the size of a file just made is not known yet
  if (ok) { f = MSSd::fs()->open(p, FILE_APPEND); ok = (bool)f; }
  if (ok && fresh) ok = f.print(head) > 0;
  if (ok) ok = f.write((const uint8_t*)q.b, q.n) == q.n;
  if (f) f.close(); MSSd::unlock();
  if (ok) q.n = 0; else faults++;                            // kept and tried again; what does not fit meanwhile is counted
}

// ---- a drive that ended: CSV and GPX, a piece in each pass
static struct { void* cur; MSDriveExport::Ping* pg; char *out, *row; size_t n; File f[2]; MSDriveExport::DriveMeta m; char p[2][72]; } dx = {};
static void dx_end(bool ok) {
  MSSd::lock(); for (int i = 0; i < 2; i++) { if (dx.f[i]) dx.f[i].close(); dx.f[i] = File(); if (!ok && MSSd::fs()) MSSd::fs()->remove(dx.p[i]); } MSSd::unlock();
  if (dx.cur) MSDrive::exportClose(dx.cur); heap_caps_free(dx.pg); heap_caps_free(dx.row); dx.cur = nullptr; dx.pg = nullptr; dx.row = nullptr;
  Serial.printf("CARDLOG drive %08lx %s\n", (unsigned long)dx.m.id, ok ? "saved" : "failed");
}
static bool dx_begin(uint32_t id) {
  dx.pg = (MSDriveExport::Ping*)big(sizeof(MSDriveExport::Ping)); dx.row = (char*)big(ROW); dx.cur = dx.pg && dx.row ? MSDrive::exportOpen(id, &dx.m) : nullptr;
  if (!dx.cur) { heap_caps_free(dx.pg); heap_caps_free(dx.row); dx.pg = nullptr; dx.row = nullptr; return false; }
  static const char* const E[2] = { "csv", "gpx" }; bool ok = true; MSSd::lock(); ok = dir("/meshsonar/drives");
  for (int i = 0; i < 2; i++) { char n[48]; MSDriveExport::fileName(n, sizeof(n), dx.m, E[i]); snprintf(dx.p[i], sizeof(dx.p[i]), "/meshsonar/drives/%s", n); if (ok) { dx.f[i] = MSSd::fs()->open(dx.p[i], FILE_WRITE); ok = (bool)dx.f[i]; } }
  int n = ok ? MSDriveExport::csvHeader(dx.row, ROW) : 0; if (n > 0) ok = dx.f[0].write((uint8_t*)dx.row, n) == (size_t)n;
  n = ok ? MSDriveExport::gpxHeader(dx.row, ROW, dx.m) : 0; if (n > 0) ok = dx.f[1].write((uint8_t*)dx.row, n) == (size_t)n;
  MSSd::unlock(); if (!ok) { dx_end(false); return false; } return true;
}
static void dx_step() {
  bool more = true, ok = MSSd::mounted(); MSSd::lock();
  for (uint32_t t0 = millis(); ok && more && millis() - t0 < 25; ) {
    more = MSDrive::exportNext(dx.cur, *dx.pg); int n;
    if (more) { n = MSDriveExport::csvRows(dx.row, ROW, *dx.pg); if (n > 0) ok = dx.f[0].write((uint8_t*)dx.row, n) == (size_t)n; n = MSDriveExport::gpxPoint(dx.row, ROW, *dx.pg); }
    else n = MSDriveExport::gpxFooter(dx.row, ROW);
    if (ok && n > 0) ok = dx.f[1].write((uint8_t*)dx.row, n) == (size_t)n;
  }
  MSSd::unlock(); if (!ok || !more) dx_end(ok);
}
static void drives() {                                       // ended drives that are not on the card yet, one at a time
  static MSDrive::ExportDrive* d = nullptr; static uint32_t ver = 0xFFFFFFFF; static uint32_t bad = 0;
  uint32_t v = MSDrive::version() * 2 + (MSDrive::state() == MSDrive::IDLE); if (v == ver) return;
  if (MSDrive::state() != MSDrive::IDLE) return;
  if (!d && !(d = (MSDrive::ExportDrive*)big(sizeof(MSDrive::ExportDrive) * 32))) return;
  int n = MSDrive::exportList(d, 32);
  for (int i = 0; i < n; i++) {
    if (d[i].running || !d[i].pings || d[i].id == bad) continue;
    MSDriveExport::DriveMeta m = {}; m.id = d[i].id; m.start = d[i].start; m.end = d[i].end; char f[48], p[72]; MSDriveExport::fileName(f, sizeof(f), m, "gpx"); snprintf(p, sizeof(p), "/meshsonar/drives/%s", f);
    MSSd::lock(); bool have = MSSd::fs()->exists(p); MSSd::unlock();
    if (!have) { if (!dx_begin(d[i].id)) bad = d[i].id; return; }
  }
  ver = v;
}
void loop(uint32_t now) {
  static uint32_t last = 0; static bool started = false;
  if (!started) { started = true; hear(); }
  if (dx.cur) { dx_step(); return; }
  if (now - last < 5000 && bp.n < CAP / 2 && bm.n < CAP / 2) return;
  if (now - last < 500) return;
  last = now;
  if (!MSSd::mounted() || rtc() < 1700000000UL) return;      // without the time the rows would go to the wrong day: they wait
  flush(bp, "/meshsonar/packets", "%Y-%m-%d", "Time,Type,Route,Hops,SNR,RSSI,Bytes,Packet\n");
  flush(bm, "/meshsonar/messages", "%Y-%m", "Time,Kind,Chat,From,Text\n");
  if (flags() & DRIVES) drives();
}
void console() {
  Serial.printf("OK cardlog packets=%d messages=%d drives=%d rows=%lu/%lu lost=%lu/%lu waiting=%u/%u faults=%lu\n", on(PACKETS), on(MESSAGES), on(DRIVES), (unsigned long)bp.rows, (unsigned long)bm.rows,
                (unsigned long)bp.lost, (unsigned long)bm.lost, (unsigned)bp.n, (unsigned)bm.n, (unsigned long)faults);
}
}
