// Drive engine: pings #wardriving on a time + distance schedule, records which repeaters repeated each ping, keeps the
// drive on SPIFFS and uploads it to MeshSonar over Wi-Fi. Behaviour follows the MeshSonar phone app (meshsonar
// lib/radio/wardrive_engine.dart, lib/radio/packet.dart classifyEcho / _buildEchoes, lib/core/sync_service.dart) and the
// server's validator (meshcore-insights src/lib/drive/validate.ts, handlers.ts, docs/MESHSONAR_DRIVE_FORMAT.md).
// Notes, limits and the file format: docs/FEATURES.md "Drive".
#include "MSDrive.h"
#include "MSDriveExport.h"
#include "MSMapNet.h"
#include "MSTlsWdt.h"
#include "UITask.h"
#include "MSUplink.h"
#include "MSRegions.h"
#include "MSWifi.h"
#include "MSNetGate.h"
#include "MSCmd.h"
#include "MSUnits.h"
#include "MSNetStats.h"
#include <target.h>
#include <MeshCore.h>
#include <Packet.h>
#include <Utils.h>
#include <SHA256.h>
#include <SPIFFS.h>
#include <Preferences.h>
#include <helpers/AdvertDataHelpers.h>
#include <esp_heap_caps.h>
#include <esp_http_client.h>
#include <esp_random.h>
#include <math.h>
#include <time.h>
#include <stdarg.h>
#include <stddef.h>
#include <new>
#include <freertos/FreeRTOS.h>

extern MyMesh the_mesh;
extern "C" esp_err_t esp_crt_bundle_attach(void* conf);   // ESP-IDF bundle (Arduino's WiFiClientSecure shadows the header)

namespace MSDrive {

// ------------------------------------------------------------------ constants
static const char* CHANNEL = "#wardriving";
// Uploads go to https://meshsonar.com/api/cmh/<fn>, the one MeshSonar API namespace (the phone app's address too): "cmh"
// there is the API's name, not a region. The server files each ping under the region its own position is in, and the
// upload host plays no part (meshcore-insights src/server/drive.server.ts). Before 2.2.0 the radio wrote the region into
// the path (/api/aus/drive-upload), a route the server never had, so drives outside Columbus never uploaded. A chunk
// still never mixes regions (MSRegions), which keeps each upload's figures per region.
static const char* url_upload = "https://meshsonar.com/api/cmh/drive-upload";
static const char* url_key = "https://meshsonar.com/api/cmh/driver-request";
static char chunk_region[4] = "";
static void ping_region(int32_t lat, int32_t lon, char out[4]) {
  if (MSRegions::lookup(lat / 1e6, lon / 1e6, out)) return;
  const char* c = MSUplink::iata();
  if (c && strlen(c) == 3) { memcpy(out, c, 4); return; }
  strcpy(out, "CMH");
}
static void set_urls(const char* code) { (void)code; }   // one address for every region (see url_upload)
static const char* DIR = "/drv";
static const char* INDEX_PATH = "/drv/index.bin";
static const uint32_t IDX_MAGIC = 0x3149534D;    // "MSI1"
static const uint32_t HDR_MAGIC = 0x5644534D;    // "MSDV"
static const int MAX_DRIVES = 64;
static const int MAX_POINTS = 4000;              // PSRAM working set of the current drive (Map trail)
static const int MAX_SNRS = 8000;                // every echo's SNR (median)
static const int MAX_REPS = 64;
static const int MAX_ECHO = 32;                  // per ping (the server takes up to 64)
static const uint32_t FILES_MAX = 1024UL * 1024; // all drive files together
static const uint32_t SPIFFS_SPARE = 48 * 1024;  // never fill SPIFFS below this (MeshCore keeps contacts and settings there)
static const int CHUNK_MAX = 200;                // pings per upload
static const uint32_t TRAIL_M = 25;              // a position-only trail point every 25 m moved
static const uint32_t LISTEN_MAX_MS = 15000, EXTEND_GAP_MS = 4000, EXTEND_STEP_MS = 500, ADAPT_MIN_BASE_MS = 5000;
static const uint32_t SKIP_RETRY_MS = 2000, USER_GAP_MS = 2000;
static const uint32_t BUDGET_WINDOW_MS = 600000; // rolling 10 minutes
static const uint32_t BUDGET_MS = BUDGET_WINDOW_MS / 50;   // 2 %
static const uint32_t CLOCK_MIN = 1735689600;    // 2025-01-01: the RTC is set (GPS, Wi-Fi time, phone, mesh)
static const int STACK = 7168;                   // internal RAM, only while an upload runs (TLS handshake runs on it)

// ------------------------------------------------------------------ records (SPIFFS, little-endian, packed)
enum : uint8_t { R_HDR = 0, R_PING = 1, R_TRAIL = 2, R_END = 3 };
struct __attribute__((packed)) HdrRec {
  uint32_t magic; uint8_t type, ver; uint16_t size;
  uint8_t uuid[16]; uint32_t start;
  float freq_mhz, bw_khz; uint8_t sf, cr; int8_t tx_dbm; uint8_t pad;
  char node[32]; uint8_t pub[32]; char label[40]; char fw[24];
};
struct __attribute__((packed)) PingRec {
  uint8_t type, n_echo, flags; int8_t tx_dbm;
  uint8_t uuid[16]; uint32_t ts; int32_t lat_e6, lon_e6; uint32_t tx_epoch;
  char tag[10]; uint8_t hash[8]; uint16_t window_ms; int16_t noise_dbm; uint8_t pad[2];
};
enum : uint8_t { PF_HASH = 1, PF_MANUAL = 2, PF_NOISE = 4, PF_NEIGH = 8, PF_DISC = 16 };   // PF_DISC (2.2.0): a Smart pinging discover, no flood
// two-way check result (0.4), written after the echoes when PF_NEIGH is set: the best repeater that answered a zero-hop
// discover right after the ping, its key prefix, our SNR of it (in) and its SNR of us (out)
struct __attribute__((packed)) NeighRec { uint8_t prefix[8]; int8_t snr_in4, snr_out4; };
struct __attribute__((packed)) EchoRec { uint8_t rep[3]; uint8_t meta; int8_t snr4; int8_t rssi; uint16_t delay_ms; };   // meta: hash size-1 | hops<<2
struct __attribute__((packed)) TrailRec { uint8_t type, pad[3]; uint32_t ts; int32_t lat_e6, lon_e6; };
struct __attribute__((packed)) EndRec { uint8_t type, pad[3]; uint32_t end; };
static const int8_t RSSI_NONE = 127;

// index of drives (/drv/index.bin), oldest first
enum : uint8_t { F_RUNNING = 1, F_ENDED = 2, F_ENDSENT = 4, F_UPFAIL = 8 };
struct Idx {
  uint32_t id, start, end, pings, heard, synced, synced_off, bytes, dist_m;
  uint8_t flags, pad; uint16_t skipped; char label[24];   // skipped (0.4) sits in what was padding: old index files read as 0
};
static_assert(sizeof(Idx) == 64, "Idx is stored on SPIFFS: its size must not change");

// ------------------------------------------------------------------ state
static UITask* T = nullptr;
static bool inited = false, loaded = false;
static Settings S = { 30, 15, 10, true, 5, true, 0, 0, 0, true };   // two-way check on, home zone off, smart pinging on

static Idx* idx = nullptr; static int nidx = 0;
static volatile State st = IDLE;
static uint32_t cur_id = 0;          // current or last drive
static HdrRec* cur_hdr = nullptr;    // its header (PSRAM)

// working set (PSRAM)
static Point* pts = nullptr; static int npts = 0;
struct ELog { uint16_t pt; uint8_t rep; int8_t snr4; };   // one echo: ping point (0xFFFF = none), repeater slot, SNR x4
static ELog* snrs = nullptr; static int nsnr = 0;
struct Rep { uint8_t rep[3]; uint8_t hs; uint16_t count; int8_t best, worst; int32_t sum; };
static Rep* reps = nullptr; static int nreps = 0;
static uint8_t rep_ord[64];          // repeater slots, most pings first (slots never move: the echo log points at them)
static const int MAX_TW = 1024;
static TwoWay* tws = nullptr; static int ntw = 0;
static bool brk_next = true;         // the next point starts a new stretch (start, resume)
static uint32_t s_pings = 0, s_heard = 0, s_dist = 0, s_end = 0, s_skipped = 0;
static uint32_t s_tw_asked = 0, s_tw_ok = 0; static bool s_tw_known = true;   // two-way checks of this drive (Drive Stats)
static uint32_t ver = 1;

// channel
static int ch_idx = -1; static mesh::GroupChannel ch;
static bool joining = false; static uint32_t join_deadline = 0; static bool join_sent = false;

// cadence
static uint32_t due_ms = 0; static bool due_set = false;
static uint32_t retry_ms = 0, nofix_since = 0, last_track_ms = 0, result_ms = 0;
static bool have_last_ping_pos = false; static int32_t last_ping_lat = 0, last_ping_lon = 0;
static bool have_track = false; static int32_t track_lat = 0, track_lon = 0;
static bool have_trail = false; static int32_t trail_lat = 0, trail_lon = 0;
static bool stopping = false;
static char status_txt[96] = "Not driving";
static int metres_to_go = -1; static bool gps_fix = false, fix_old = false, at_home = false;
// two-way check of the last ping (Drive strip and sheet)
static uint8_t tw_state = 0; static uint8_t tw_prefix[8]; static int8_t tw_in4 = 0, tw_out4 = 0; static uint32_t tw_ms = 0;

// airtime ledger of our pings
struct Air { uint32_t at, ms; };
static Air air[64]; static int air_i = 0;

// the ping being listened to (PSRAM)
struct Echo { uint8_t rep[3]; uint8_t hs, hops; int8_t snr4, rssi; uint16_t delay; };
struct Cur {
  uint8_t uuid[16]; uint32_t ts, tx_epoch; int32_t lat, lon; char tag[11]; char text[16];
  int8_t tx_dbm; int16_t noise; bool noise_ok, manual, has_hash, cut; uint8_t hash[8];
  uint32_t sent_ms, win_ms, ceil_ms; int32_t last_echo; float freq, bw; uint8_t sf;
  int n; Echo e[MAX_ECHO];
  bool disc, disc_sent, neigh; uint32_t disc_ms; NeighRec nb;   // two-way check
  bool disc_only;   // 2.2.0 Smart pinging: this "ping" is a zero-hop discover, no flood
};
static Cur* P = nullptr;
static bool listening = false;

// trail points waiting to be appended
static TrailRec trail_q[16]; static int trail_n = 0;

// upload
static char drv_key[96] = ""; static char drv_id[40] = "";
static volatile KeyState key_state = KEY_NONE;
static char up_last[96] = "Nothing to upload";
static bool force_up = false, prune_wanted = false;
static uint32_t backoff_until = 0, backoff_ms = 0, last_live_up = 0, last_job_end = 0;
static int chunk_max = CHUNK_MAX;

// ------------------------------------------------------------------ small helpers
static void* ps_alloc(size_t n) { return heap_caps_calloc(1, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
static uint32_t rtc_now() { return rtc_clock.getCurrentTime(); }
static void set_status(const char* fmt, ...) {
  va_list ap; va_start(ap, fmt); vsnprintf(status_txt, sizeof(status_txt), fmt, ap); va_end(ap);
}
static void set_up(const char* fmt, ...) {
  va_list ap; va_start(ap, fmt); vsnprintf(up_last, sizeof(up_last), fmt, ap); va_end(ap);
}
static void file_path(char* out, uint32_t id) { snprintf(out, 24, "%s/%08lx.bin", DIR, (unsigned long)id); }
static void hex(char* out, const uint8_t* b, int n) { static const char* H = "0123456789abcdef"; for (int i = 0; i < n; i++) { out[2 * i] = H[b[i] >> 4]; out[2 * i + 1] = H[b[i] & 15]; } out[2 * n] = 0; }
static void rand_bytes(uint8_t* b, int n) { for (int i = 0; i < n; i += 4) { uint32_t r = esp_random(); memcpy(b + i, &r, (n - i) < 4 ? (n - i) : 4); } }
static void new_uuid(uint8_t u[16]) { rand_bytes(u, 16); u[6] = 0x40 | (u[6] & 0x0F); u[8] = 0x80 | (u[8] & 0x3F); }
static void uuid_str(char* out, const uint8_t* u) {
  char h[33]; hex(h, u, 16);
  snprintf(out, 37, "%.8s-%.4s-%.4s-%.4s-%.12s", h, h + 8, h + 12, h + 16, h + 20);
}
static void iso(char* out, uint32_t t) {
  time_t tt = (time_t)t; struct tm g; gmtime_r(&tt, &g);
  snprintf(out, 24, "%04d-%02d-%02dT%02d:%02d:%02dZ", g.tm_year + 1900, g.tm_mon + 1, g.tm_mday, g.tm_hour, g.tm_min, g.tm_sec);
}
static double hav_m(int32_t la1, int32_t lo1, int32_t la2, int32_t lo2) {
  const double r = 6371000.0, k = M_PI / 180.0 / 1e6;
  double dla = (la2 - la1) * k, dlo = (lo2 - lo1) * k;
  double a = sin(dla / 2) * sin(dla / 2) + cos(la1 * k) * cos(la2 * k) * sin(dlo / 2) * sin(dlo / 2);
  return 2 * r * atan2(sqrt(a), sqrt(1 - a));
}
static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static int idx_find(uint32_t id) { for (int i = 0; i < nidx; i++) if (idx[i].id == id) return i; return -1; }

static bool get_fix(int32_t& lat, int32_t& lon) {
  SensorManager* s = T ? T->sensors() : nullptr;
  LocationProvider* lp = s ? s->getLocationProvider() : nullptr;
  if (!lp || !lp->isValid()) return false;
  lat = lp->getLatitude(); lon = lp->getLongitude();
  return !(lat == 0 && lon == 0) && lat >= -90000000 && lat <= 90000000 && lon >= -180000000 && lon <= 180000000;
}

// the home zone rule (MSDriveExport::inHomeZone, also used by the web export): no pings, uploads or exports from there
static bool in_home_zone(int32_t lat, int32_t lon) { return MSDriveExport::inHomeZone(S.home_radius_m, S.home_lat_e6, S.home_lon_e6, lat, lon); }

// ------------------------------------------------------------------ settings and key (NVS "msdrive")
static void clamp_settings(Settings& s) {
  s.interval_s = clampi(s.interval_s, 10, 120); s.min_distance_m = clampi(s.min_distance_m, 15, 500);
  s.listen_s = clampi(s.listen_s, 4, 20); s.upload_every_min = clampi(s.upload_every_min, 1, 60);
  if (s.home_radius_m > 5000) s.home_radius_m = 5000;
}
static void load_prefs() {
  Preferences p;
  if (!p.begin("msdrive", true)) return;
  S.interval_s = p.getUShort("int", 30); S.min_distance_m = p.getUShort("dist", 15); S.listen_s = p.getUChar("listen", 10);
  S.upload_live = p.getBool("uplive", true); S.upload_every_min = p.getUChar("upmin", 5);
  S.two_way = p.getBool("tw", true); S.home_radius_m = p.getUShort("homer", 0);
  S.home_lat_e6 = p.getInt("homela", 0); S.home_lon_e6 = p.getInt("homelo", 0);
  S.smart = p.getBool("hyb", true);   // 2.2.0: the hybrid Smart pinging (the old "smart" key was the skip-only setting)
  String k = p.getString("key", ""), d = p.getString("drvid", "");
  strncpy(drv_key, k.c_str(), sizeof(drv_key) - 1); strncpy(drv_id, d.c_str(), sizeof(drv_id) - 1);
  key_state = !drv_key[0] ? KEY_NONE : p.getBool("keybad", false) ? KEY_BAD : KEY_OK;
  p.end();
  clamp_settings(S);
}
static void save_settings() {
  Preferences p;
  if (!p.begin("msdrive", false)) return;
  p.putUShort("int", S.interval_s); p.putUShort("dist", S.min_distance_m); p.putUChar("listen", S.listen_s);
  p.putBool("uplive", S.upload_live); p.putUChar("upmin", S.upload_every_min);
  p.putBool("tw", S.two_way); p.putUShort("homer", S.home_radius_m); p.putInt("homela", S.home_lat_e6); p.putInt("homelo", S.home_lon_e6);
  p.putBool("hyb", S.smart);
  p.end();
}
static void save_key() {
  Preferences p;
  if (!p.begin("msdrive", false)) return;
  p.putString("key", drv_key); p.putString("drvid", drv_id); p.putBool("keybad", key_state == KEY_BAD);
  p.end();
}

Settings settings() { return S; }
void setSettings(const Settings& s) { S = s; clamp_settings(S); save_settings(); }
bool setHomeHere(uint16_t r) {
  if (r == 0) { S.home_radius_m = 0; save_settings(); return true; }
  int32_t la, lo;
  if (!get_fix(la, lo)) return false;
  S.home_radius_m = r; S.home_lat_e6 = la; S.home_lon_e6 = lo; clamp_settings(S); save_settings();
  return true;
}

// ------------------------------------------------------------------ index
static void idx_save() {
  File f = SPIFFS.open(INDEX_PATH, FILE_WRITE);
  if (!f) return;
  uint32_t h[3] = { IDX_MAGIC, (uint32_t)sizeof(Idx), (uint32_t)nidx };
  f.write((const uint8_t*)h, sizeof(h));
  f.write((const uint8_t*)idx, sizeof(Idx) * nidx);
  f.close();
}
static void idx_load() {
  nidx = 0;
  File f = SPIFFS.open(INDEX_PATH, FILE_READ);
  if (!f) return;
  uint32_t h[3];
  if (f.read((uint8_t*)h, sizeof(h)) == sizeof(h) && h[0] == IDX_MAGIC && h[1] == sizeof(Idx) && h[2] <= (uint32_t)MAX_DRIVES) {
    if (f.read((uint8_t*)idx, sizeof(Idx) * h[2]) == sizeof(Idx) * h[2]) nidx = h[2];
  }
  f.close();
}
static uint32_t files_total() { uint32_t t = 0; for (int i = 0; i < nidx; i++) t += idx[i].bytes; return t; }
static bool idx_synced(const Idx& e) { return (e.flags & F_ENDED) && (e.flags & F_ENDSENT) && e.synced >= e.pings; }

static void remove_drive(int i) {
  char p[24]; file_path(p, idx[i].id);
  Serial.printf("DRIVE removed %08lx (%lu pings, %s) to keep drive storage under %lu KB\n", (unsigned long)idx[i].id,
                (unsigned long)idx[i].pings, idx_synced(idx[i]) ? "uploaded" : "NOT uploaded", (unsigned long)(FILES_MAX / 1024));
  SPIFFS.remove(p);
  for (int j = i; j < nidx - 1; j++) idx[j] = idx[j + 1];
  nidx--;
}
static bool job_busy();
static uint32_t job_id();
// keeps the drive files under FILES_MAX and the index under MAX_DRIVES: oldest uploaded drives first, then the oldest
// others; never the current drive or one being uploaded
static void prune(uint32_t extra) {
  if (job_busy()) { prune_wanted = true; return; }
  prune_wanted = false;
  bool changed = false;
  for (int pass = 0; pass < 2; pass++) {
    for (int i = 0; i < nidx && (files_total() + extra > FILES_MAX || nidx >= MAX_DRIVES); ) {
      bool skip = idx[i].id == cur_id || (idx[i].flags & F_RUNNING) || (pass == 0 && !idx_synced(idx[i]));
      if (skip) { i++; continue; }
      remove_drive(i); changed = true;
    }
  }
  if (changed) idx_save();
}

// ------------------------------------------------------------------ working set
static bool alloc_ws() {
  if (!pts) pts = (Point*) ps_alloc(sizeof(Point) * MAX_POINTS);
  if (!snrs) snrs = (ELog*) ps_alloc(sizeof(ELog) * MAX_SNRS);
  if (!tws) tws = (TwoWay*) ps_alloc(sizeof(TwoWay) * MAX_TW);
  if (!reps) reps = (Rep*) ps_alloc(sizeof(Rep) * MAX_REPS);
  if (!P) P = (Cur*) ps_alloc(sizeof(Cur));
  if (!cur_hdr) cur_hdr = (HdrRec*) ps_alloc(sizeof(HdrRec));
  if (!idx) idx = (Idx*) ps_alloc(sizeof(Idx) * MAX_DRIVES);
  return pts && snrs && tws && reps && P && cur_hdr && idx;
}
#ifdef MS_TDECK_UI
static int n_marks = 0;
#endif
static void ws_clear() {
#ifdef MS_TDECK_UI
  n_marks = 0;
#endif
  npts = nsnr = nreps = ntw = 0; brk_next = true; s_pings = s_heard = s_dist = s_end = s_skipped = 0; s_tw_asked = s_tw_ok = 0; s_tw_known = true; ver++; }
static void add_point(int32_t lat, int32_t lon, uint32_t ts, uint8_t ping, uint8_t heard, uint8_t nrep, int8_t best) {
  if (npts >= MAX_POINTS) return;
  pts[npts++] = { lat, lon, ts, ping, heard, nrep, best, (uint8_t)(brk_next ? 1 : 0) };
#ifdef MS_TDECK_UI
  pts[npts - 1].mark = 0;
#endif
  brk_next = false;
  ver++;
}
static void sort_reps() {   // order only: the slots stay where they are
  for (int i = 0; i < nreps; i++) rep_ord[i] = (uint8_t)i;
  for (int i = 1; i < nreps; i++) { uint8_t r = rep_ord[i]; int j = i - 1; while (j >= 0 && reps[rep_ord[j]].count < reps[r].count) { rep_ord[j + 1] = rep_ord[j]; j--; } rep_ord[j + 1] = r; }
}
// the echoes of one ping; pt = its point in the working set (-1 = none)
static void note_echoes(const Echo* e, int n, int pt) {
  for (int k = 0; k < n; k++) {
    int f = -1;
    for (int i = 0; i < nreps; i++) if (reps[i].hs == e[k].hs && memcmp(reps[i].rep, e[k].rep, e[k].hs) == 0) { f = i; break; }
    if (f < 0 && nreps < MAX_REPS) { f = nreps++; memset(&reps[f], 0, sizeof(Rep)); memcpy(reps[f].rep, e[k].rep, e[k].hs); reps[f].hs = e[k].hs; reps[f].best = -128; reps[f].worst = 127; }
    if (nsnr < MAX_SNRS) snrs[nsnr++] = { (uint16_t)(pt >= 0 ? pt : 0xFFFF), (uint8_t)(f >= 0 ? f : 0xFF), e[k].snr4 };
    if (f < 0) continue;
    if (reps[f].count < 65535) reps[f].count++;
    if (e[k].snr4 > reps[f].best) reps[f].best = e[k].snr4;
    if (e[k].snr4 < reps[f].worst) reps[f].worst = e[k].snr4;
    reps[f].sum += e[k].snr4;
  }
  sort_reps();
}
static void note_two_way(int8_t in4, int8_t out4) { if (ntw < MAX_TW) tws[ntw++] = { in4, out4 }; }
static void best_of(const Echo* e, int n, int8_t& best) { best = -128; for (int k = 0; k < n; k++) if (e[k].snr4 > best) best = e[k].snr4; }

// reads a drive file into the working set (the Map trail and the stats); returns the last record time
static uint32_t load_drive(uint32_t id, uint32_t* pings, uint32_t* heard) {
  ws_clear();
  char p[24]; file_path(p, id);
  File f = SPIFFS.open(p, FILE_READ);
  uint32_t last_ts = 0, np = 0, nh = 0;
  if (!f) return 0;
  if (f.read((uint8_t*)cur_hdr, sizeof(HdrRec)) != sizeof(HdrRec) || cur_hdr->magic != HDR_MAGIC) { f.close(); return 0; }
  last_ts = cur_hdr->start;
  Echo e[MAX_ECHO];
  bool have_prev = false; int32_t pla = 0, plo = 0; double dist = 0;
  for (;;) {
    int t = f.peek();
    if (t < 0) break;
    if (t == R_PING) {
      PingRec r; if (f.read((uint8_t*)&r, sizeof(r)) != sizeof(r) || r.n_echo > MAX_ECHO) break;
      bool ok = true;
      for (int k = 0; k < r.n_echo; k++) {
        EchoRec er; if (f.read((uint8_t*)&er, sizeof(er)) != sizeof(er)) { ok = false; break; }
        memcpy(e[k].rep, er.rep, 3); e[k].hs = (er.meta & 3) + 1; e[k].hops = er.meta >> 2; e[k].snr4 = er.snr4; e[k].rssi = er.rssi; e[k].delay = er.delay_ms;
      }
      int8_t nb_best = -128;
      if (ok && (r.flags & PF_NEIGH)) { NeighRec nb; if (f.read((uint8_t*)&nb, sizeof(nb)) != sizeof(nb)) ok = false; else { s_tw_ok++; note_two_way(nb.snr_in4, nb.snr_out4); nb_best = nb.snr_in4 < nb.snr_out4 ? nb.snr_in4 : nb.snr_out4; } }
      if (!ok) break;
      s_tw_known = false;   // the file keeps answers only, not how many checks were asked
      bool disc = (r.flags & PF_DISC) != 0;   // a Smart pinging discover a repeater answered: heard, no echoes
      np++; if (r.n_echo || disc) nh++;
      if (cur_hdr->start < CLOCK_MIN) cur_hdr->start = r.ts;
      int8_t best; best_of(e, r.n_echo, best);
      if (disc) best = nb_best;
      int before = npts;
      add_point(r.lat_e6, r.lon_e6, r.ts, 1, (r.n_echo || disc) ? 1 : 0, disc ? 1 : r.n_echo, best);
      note_echoes(e, r.n_echo, npts > before ? npts - 1 : -1);
      if (have_prev) dist += hav_m(pla, plo, r.lat_e6, r.lon_e6);
      pla = r.lat_e6; plo = r.lon_e6; have_prev = true;
      last_ts = r.ts;
    } else if (t == R_TRAIL) {
      TrailRec r; if (f.read((uint8_t*)&r, sizeof(r)) != sizeof(r)) break;
      add_point(r.lat_e6, r.lon_e6, r.ts, 0, 0, 0, -128);
#ifdef MS_TDECK_UI
      if (r.pad[0] && npts < MAX_POINTS) { pts[npts - 1].mark = r.pad[0]; n_marks++; }
#endif
      if (have_prev) dist += hav_m(pla, plo, r.lat_e6, r.lon_e6);
      pla = r.lat_e6; plo = r.lon_e6; have_prev = true;
      last_ts = r.ts;
    } else if (t == R_END) {
      EndRec r; if (f.read((uint8_t*)&r, sizeof(r)) != sizeof(r)) break;
      last_ts = r.end;
    } else break;   // a record cut off by a restart, or damage: what came before is kept
  }
  f.close();
  s_pings = np; s_heard = nh; s_dist = (uint32_t)dist;
  { int i = idx_find(id); s_skipped = i >= 0 ? idx[i].skipped : 0; }
  if (pings) *pings = np;
  if (heard) *heard = nh;
  return last_ts;
}

static bool append(uint32_t id, const void* a, size_t an, const void* b = nullptr, size_t bn = 0) {
  char p[24]; file_path(p, id);
  File f = SPIFFS.open(p, FILE_APPEND);
  if (!f) return false;
  bool ok = f.write((const uint8_t*)a, an) == an && (!b || f.write((const uint8_t*)b, bn) == bn);
  uint32_t sz = f.size();
  f.close();
  int i = idx_find(id);
  if (i >= 0) idx[i].bytes = sz;
  return ok;
}
static void flush_trail() {
  if (!trail_n || !cur_id) return;
  append(cur_id, trail_q, sizeof(TrailRec) * trail_n);
  trail_n = 0;
}

// ------------------------------------------------------------------ public reads
State state() { return st; }
bool ending() { return st != IDLE && stopping; }
uint32_t startedAt() { return cur_id && cur_hdr ? cur_hdr->start : 0; }
int pointCount() { return npts; }
bool point(int i, Point& out) { if (!pts || i < 0 || i >= npts) return false; out = pts[i]; return true; }
uint32_t version() { return ver; }
uint32_t driveId() { return cur_id; }
const char* statusText() { return status_txt; }

void live(Live& o) {
  o.text = status_txt; o.listening = listening; o.heard_so_far = listening && P ? P->n : 0;
  { int32_t la, lo; o.gps_fix = st == IDLE ? get_fix(la, lo) : gps_fix; }   // idle: track() does not run, read the GPS now
  o.metres_to_go = st == IDLE ? -1 : metres_to_go;
  o.next_in_s = -1;
  if (st != IDLE && due_set && !listening) { int32_t d = (int32_t)(due_ms - millis()); o.next_in_s = d > 0 ? (d + 999) / 1000 : 0; }
  if (st == IDLE) { int32_t la, lo; o.in_home = get_fix(la, lo) && in_home_zone(la, lo); o.fix_old = false; }
  else { o.in_home = at_home; o.fix_old = gps_fix && fix_old; }
  o.tw_state = tw_state; o.tw_in4 = tw_in4; o.tw_out4 = tw_out4;
  hex(o.tw_hex, tw_prefix, 8);
  o.tw_age_s = tw_state ? (millis() - tw_ms) / 1000 : 0;
}

// ---- pause (0.4): no pings, no distance and no trail while paused; the paused time is left out of the duration
static bool user_pause = false;
static uint32_t pause_since = 0, paused_total_s = 0;   // RTC seconds
bool paused() { return st != IDLE && user_pause; }
bool setPaused(bool on) {
  if (st == IDLE) { set_status("Not driving"); return false; }
  if (on == user_pause) return true;
  user_pause = on;
  uint32_t now = rtc_now();
  if (on) { pause_since = now; set_status("Paused: no pings until you resume"); }
  else {
    if (pause_since && now > pause_since) paused_total_s += now - pause_since;
    pause_since = 0;
    have_track = false; have_trail = false;   // no distance or trail line across the paused stretch
    brk_next = true;                          // the next point starts a new stretch (Drive Stats: no distance across it)
    set_status("Driving");
  }
  return true;
}

void totals(uint32_t& pings, uint32_t& heard) { pings = s_pings; heard = s_heard; }

void stats(Stats& o) {
  memset(&o, 0, sizeof(o));
  o.pings = s_pings; o.heard = s_heard; o.heard_pct = s_pings ? (uint8_t)((s_heard * 100 + s_pings / 2) / s_pings) : 0;
  o.distance_m = s_dist;
  uint32_t start = startedAt();
  if (start) {
    uint32_t end = st != IDLE ? rtc_now() : s_end; o.duration_s = end > start ? end - start : 0;
    uint32_t p = paused_total_s + (user_pause && pause_since && end > pause_since ? end - pause_since : 0);
    o.duration_s = o.duration_s > p ? o.duration_s - p : 0;
  }
  o.repeaters = nreps; o.skipped = s_skipped;
  o.tw_asked = s_tw_asked; o.tw_answered = s_tw_ok; o.tw_asked_known = s_tw_known;
  if (nsnr > 0) {
    o.has_snr = true;
    uint16_t cnt[256] = {};   // SNR x4 is an int8: count each value, then walk to the middle
    for (int i = 0; i < nsnr; i++) cnt[(uint8_t)(snrs[i].snr4 + 128)]++;
    int half = nsnr / 2, acc = 0; bool med = false;
    for (int v = 0; v < 256; v++) {
      if (!cnt[v]) continue;
      o.best_snr4 = (int8_t)(v - 128);
      acc += cnt[v];
      if (!med && acc > half) { o.median_snr4 = (int8_t)(v - 128); med = true; }
    }
  }
}
int lastPing(LastEcho* out, int max, bool* listening_now) {
  if (listening_now) *listening_now = listening;
  if (!P || !P->sent_ms || (s_pings == 0 && !listening)) return -1;   // nothing sent in this drive yet
  int n = 0;
  for (int k = 0; k < P->n && n < max; k++) { hex(out[n].hex, P->e[k].rep, P->e[k].hs); out[n].snr4 = P->e[k].snr4; n++; }
  return n;
}
uint8_t radioSf() { return T && T->prefs() ? T->prefs()->sf : 0; }
int repeaterCount() { return nreps; }
bool repeaterById(int id, Repeater& o) {
  if (!reps || id < 0 || id >= nreps) return false;
  const Rep& r = reps[id];
  hex(o.hex, r.rep, r.hs); o.count = r.count; o.best_snr4 = r.best; o.worst_snr4 = r.count ? r.worst : r.best;
  o.avg_snr4 = r.count ? (int8_t)(r.sum >= 0 ? (r.sum + r.count / 2) / r.count : -((-r.sum + r.count / 2) / r.count)) : r.best;
  o.id = (uint8_t)id;
  return true;
}
bool repeaterAt(int i, Repeater& o) { return reps && i >= 0 && i < nreps && repeaterById(rep_ord[i], o); }
int echoCount() { return nsnr; }
bool echoAt(int i, EchoEntry& o) {
  if (!snrs || i < 0 || i >= nsnr) return false;
  o.point = snrs[i].pt == 0xFFFF ? -1 : snrs[i].pt; o.rep = snrs[i].rep; o.snr4 = snrs[i].snr4;
  return true;
}
int twoWayCount() { return ntw; }
bool twoWayAt(int i, TwoWay& o) { if (!tws || i < 0 || i >= ntw) return false; o = tws[i]; return true; }
int driveCount() { return nidx; }
bool driveAt(int i, DriveInfo& o) {
  if (i < 0 || i >= nidx) return false;
  const Idx& e = idx[nidx - 1 - i];
  memset(&o, 0, sizeof(o));
  o.id = e.id; o.start = e.start; o.end = (e.flags & F_RUNNING) ? 0 : e.end; o.pings = e.pings;
  o.heard_pct = e.pings ? (uint8_t)((e.heard * 100 + e.pings / 2) / e.pings) : 0;
  o.synced = idx_synced(e); o.running = (e.flags & F_RUNNING) != 0; o.skipped = e.skipped;
  o.dist_m = e.dist_m; o.waiting = e.pings > e.synced ? e.pings - e.synced : 0;
  memcpy(o.label, e.label, sizeof(o.label)); o.label[sizeof(o.label) - 1] = 0;
  return true;
}

// ------------------------------------------------------------------ channel
static void channel_secret(uint8_t out16[16]) {
  uint8_t d[32]; SHA256 sha; sha.update(CHANNEL, strlen(CHANNEL)); sha.finalize(d, 32);
  memcpy(out16, d, 16);
}
// slot of #wardriving with the right key, or -1; *named = a slot with that name but another key (or -1)
static int find_channel(int* named) {
  uint8_t sec[16]; channel_secret(sec);
  if (named) *named = -1;
  for (int i = 0; i < MAX_GROUP_CHANNELS; i++) {
    ChannelDetails d;
    if (!the_mesh.getChannel(i, d) || strcasecmp(d.name, CHANNEL) != 0) continue;
    if (memcmp(d.channel.secret, sec, 16) == 0) { ch = d.channel; return i; }
    if (named && *named < 0) *named = i;
  }
  return -1;
}
static int free_slot() {
  for (int i = 0; i < MAX_GROUP_CHANNELS; i++) { ChannelDetails d; if (!the_mesh.getChannel(i, d) || d.name[0] == 0) return i; }
  return -1;
}

// ------------------------------------------------------------------ drive start / stop
static void finish_stop();
static bool do_ping(bool manual, uint32_t now);
static uint32_t last_disc_ms = 0, last_flood_ms = 0;
static bool flood_next = false;                 // the last discover found no repeater: the next ping floods
static uint32_t s_disc = 0, s_disc_miss = 0;    // this drive: discovers sent instead of a flood, and those nobody answered

bool start(const char* label) {
  if (!inited || !alloc_ws()) { set_status("Drive: out of memory"); return false; }
  if (st != IDLE) { set_status("Already driving"); return false; }
  user_pause = false; pause_since = 0; paused_total_s = 0;
  // 0.4: a phone app may stay connected (MSRoute keeps the drive's command replies away from it); don't also drive from the app
  if (SPIFFS.totalBytes() - SPIFFS.usedBytes() < SPIFFS_SPARE + 16 * 1024) { set_status("Storage full: upload or remove drives"); return false; }
  int named = -1;
  int ci = find_channel(&named);
  if (ci < 0) {
    int slot = named >= 0 ? named : free_slot();
    if (slot < 0) { set_status("No free channel slot for #wardriving (40 used)"); return false; }
    uint8_t sec[16]; channel_secret(sec);
    MSCmd::setChannel(slot, CHANNEL, sec);
    joining = true; join_sent = true; join_deadline = millis() + 8000;
  } else { ch_idx = ci; joining = false; }
  prune(64 * 1024);
  // new drive file with its header record
  uint32_t id = 0;
  do { id = esp_random(); } while (id == 0 || idx_find(id) >= 0);
  memset(cur_hdr, 0, sizeof(HdrRec));
  HdrRec& h = *cur_hdr;
  h.magic = HDR_MAGIC; h.type = R_HDR; h.ver = 1; h.size = sizeof(HdrRec);
  new_uuid(h.uuid); h.start = rtc_now();
  NodePrefs* pr = T->prefs();
  h.freq_mhz = pr->freq; h.bw_khz = pr->bw; h.sf = pr->sf; h.cr = pr->cr; h.tx_dbm = pr->tx_power_dbm;
  strncpy(h.node, pr->node_name, sizeof(h.node) - 1);
  memcpy(h.pub, the_mesh.self_id.pub_key, 32);
  if (label) strncpy(h.label, label, sizeof(h.label) - 1);
  strncpy(h.fw, FIRMWARE_VERSION, sizeof(h.fw) - 1);
  char p[24]; file_path(p, id);
  File f = SPIFFS.open(p, FILE_WRITE);
  if (!f) { set_status("Can't write the drive to storage"); joining = false; return false; }
  bool ok = f.write((const uint8_t*)&h, sizeof(h)) == sizeof(h);
  uint32_t sz = f.size();
  f.close();
  if (!ok) { SPIFFS.remove(p); set_status("Can't write the drive to storage"); joining = false; return false; }
  Idx e = {};
  e.id = id; e.start = h.start; e.synced_off = sizeof(HdrRec); e.bytes = sz; e.flags = F_RUNNING;
  strncpy(e.label, h.label, sizeof(e.label) - 1);
  for (int i = 0; nidx >= MAX_DRIVES && i < nidx; ) { if (job_busy() && idx[i].id == job_id()) i++; else remove_drive(i); }
  idx[nidx++] = e;
  idx_save();
  cur_id = id;
  ws_clear();
  due_set = false; retry_ms = 0; nofix_since = millis(); have_last_ping_pos = have_track = have_trail = false;
  trail_n = 0; stopping = false; listening = false; metres_to_go = -1; air_i = 0; memset(air, 0, sizeof(air));
  tw_state = 0; fix_old = false; at_home = false;
  flood_next = false; last_disc_ms = 0; s_disc = s_disc_miss = 0;
  MSUplink::setTapForced(true);   // echoes reach us even with "Log packets heard" off
  st = RUNNING;
  last_live_up = millis();
  set_status(joining ? "Joining #wardriving" : "Driving");
  Serial.printf("DRIVE start %08lx label=%s\n", (unsigned long)id, h.label);
  return true;
}

void stop() {
  if (st == IDLE) { set_status("Not driving"); return; }
  if (stopping) return;
  stopping = true;
  if (!listening) {
    finish_stop();
  }
  else set_status("Stopping after this ping");
}

static void finish_stop() {
  if (user_pause && pause_since) { uint32_t n = rtc_now(); if (n > pause_since) paused_total_s += n - pause_since; }
  user_pause = false; pause_since = 0;
  flush_trail();
  uint32_t end = rtc_now();
  if (end < startedAt()) end = startedAt();
  EndRec r = { R_END, { 0, 0, 0 }, end };
  append(cur_id, &r, sizeof(r));
  int i = idx_find(cur_id);
  if (i >= 0) { idx[i].end = end; idx[i].flags = (idx[i].flags & ~F_RUNNING) | F_ENDED; idx[i].pings = s_pings; idx[i].heard = s_heard; idx[i].dist_m = s_dist; }
  idx_save();
  s_end = end;
  st = IDLE; stopping = false; listening = false; joining = false; ch_idx = -1;
  MSUplink::setTapForced(false);
#ifdef MS_TDECK_UI
  if (s_pings == 0 && n_marks && i >= 0) { idx[i].flags |= F_ENDSENT; idx_save(); set_status("Drive saved: %d marks, no pings", n_marks); return; }
#endif
  if (s_pings == 0 && i >= 0 && !(job_busy() && job_id() == cur_id)) {   // nothing was pinged: keep no empty drive
    remove_drive(i); idx_save();
    cur_id = 0; ws_clear();
    if (nidx > 0) { cur_id = idx[nidx - 1].id; load_drive(cur_id, nullptr, nullptr); if (idx[nidx - 1].dist_m) s_dist = idx[nidx - 1].dist_m; s_end = idx[nidx - 1].end; }
    set_status("Drive stopped: no pings, nothing saved");
    Serial.println("DRIVE stop: no pings, drive not kept");
    return;
  }
  force_up = true;   // upload the rest now (Wi-Fi permitting), then the end time
  set_status("Drive saved: %lu pings, %lu heard", (unsigned long)s_pings, (unsigned long)s_heard);
  Serial.printf("DRIVE stop %08lx pings=%lu heard=%lu\n", (unsigned long)cur_id, (unsigned long)s_pings, (unsigned long)s_heard);
}

// ------------------------------------------------------------------ one ping
static uint32_t base_window_ms() {
  // the configured window, but never so long that it eats the interval: at most interval - 1 s, at least 7 s (phone app)
  uint32_t w = S.listen_s * 1000UL, room = (S.interval_s > 8 ? S.interval_s - 1 : 7) * 1000UL;
  if (room < 7000) room = 7000;
  return w < room ? w : room;
}
static uint32_t min_gap_ms() { uint32_t i = S.interval_s * 1000UL, w = base_window_ms(); return i < w ? w : i; }

static uint32_t ping_airtime_ms(size_t text_len = 13) {
  // flood GRP_TXT: header, path_len, (transport codes when scoped), channel hash, MAC, ciphertext of "ts flags name: MS:xxxxxxxxxx[ note]"
  int plain = 5 + (int)strlen(T->prefs()->node_name) + 2 + (int)text_len;
  int enc = (plain + 15) / 16 * 16;
  return radio_driver.getEstAirtimeFor(2 + 4 + 1 + 2 + enc);
}
static uint32_t airtime_used(uint32_t now) {
  uint32_t t = 0;
  for (int i = 0; i < 64; i++) if (air[i].ms && now - air[i].at < BUDGET_WINDOW_MS) t += air[i].ms;
  return t;
}
static bool user_sent_recently(uint32_t now) {
  int n = T->messageCount();
  for (int i = n - 1; i >= 0 && i >= n - 8; i--) {
    const MSMessage* m = T->message(i);
    if (!m || (m->kind != MK_DM_OUT && m->kind != MK_CH_OUT)) continue;
    if (m->sent_ms && now - m->sent_ms < USER_GAP_MS) return true;
  }
  return false;
}
static void rebuild_hash(uint8_t out[8]) {
  // the GRP_TXT the companion built (BaseChatMesh::sendGroupMessage + Mesh::createGroupDatagram), byte for byte
  uint8_t temp[5 + 160 + 32]; uint8_t pl[MAX_PACKET_PAYLOAD];
  memcpy(temp, &P->tx_epoch, 4); temp[4] = 0;
  int n = snprintf((char*)temp + 5, 160, "%s: %s", T->prefs()->node_name, P->text);
  if (n > 160) n = 160;
  pl[0] = ch.hash[0];
  int len = 1 + mesh::Utils::encryptThenMAC(ch.secret, pl + 1, temp, 5 + n);
  uint8_t t = PAYLOAD_TYPE_GRP_TXT;
  mesh::Utils::sha256(out, 8, &t, 1, pl, len);
}

// the GPS position is from a fix taken in the last 5 s (a drive must not pin a ping on where the car was minutes ago)
static bool fix_fresh() {
  SensorManager* s = T ? T->sensors() : nullptr;
  LocationProvider* lp = s ? s->getLocationProvider() : nullptr;
  if (!lp) return false;
  LocationProvider::LastFix f = lp->getLastFix();
  return f.valid && (uint32_t)(millis() - f.acquiredAt) < 5000;
}

// Smart pinging (2.2.0, the app's Hybrid pinging, MeshMapper's Hybrid mode; no code taken): an automatic ping in a spot
// that is mapped already checks nearby repeaters with one zero-hop discover instead of flooding #wardriving. Mapped, as in
// the app: a repeater heard a ping in this coverage cell in the last 3 days (the region can set its own number), or one of
// this drive's own pings was heard here. Without overlay cells only the drive's own pings count.
static_assert(sizeof(MSMapNet::Cell) == sizeof(MSDriveExport::CovCell) && offsetof(MSMapNet::Cell, lat) == offsetof(MSDriveExport::CovCell, lat) &&
              offsetof(MSMapNet::Cell, lon) == offsetof(MSDriveExport::CovCell, lon) && offsetof(MSMapNet::Cell, pings) == offsetof(MSDriveExport::CovCell, pings) &&
              offsetof(MSMapNet::Cell, heard_pct) == offsetof(MSDriveExport::CovCell, heard_pct) && offsetof(MSMapNet::Cell, last) == offsetof(MSDriveExport::CovCell, last), "CovCell must match MSMapNet::Cell");
static const double SMART_NEAR_M = 140;         // about the size of the app's 250 m squares
static const uint32_t DISC_GAP_MS = 30000;      // repeaters answer at most 4 discovers per 2 minutes
static const uint32_t DISC_LISTEN_MS = 7000;    // how long a discover listens (MeshMapper: 7 s)
static bool hybrid_here(int32_t lat, int32_t lon) {
  int n = MSMapNet::cellCount();
  const MSMapNet::Cell* c = MSMapNet::cells();
  if (n > 0 && c) {
    const MSDriveExport::CovCell* cc = reinterpret_cast<const MSDriveExport::CovCell*>(c);
    int k = MSDriveExport::cellAt(cc, n, MSMapNet::cellRes(), lat / 1e6, lon / 1e6);
    if (k >= 0 && MSDriveExport::cellRecent(cc[k], rtc_now(), MSMapNet::driveRules().fresh_days)) return true;
  }
  for (int i = npts - 1; i >= 0; i--)
    if (pts[i].ping && pts[i].heard == 1 && hav_m(pts[i].lat_e6, pts[i].lon_e6, lat, lon) <= SMART_NEAR_M) return true;
  return false;
}

// the due time after a ping or discover sent at now: on the grid of the previous one; after a long wait (more than half
// an interval late) the grid restarts from this send; a manual or first ping restarts it too
static void next_due(bool manual, uint32_t now) {
  uint32_t gap = min_gap_ms();
  if (manual || !due_set || (int32_t)(now - due_ms) > (int32_t)(gap / 2)) due_ms = now + gap;
  else due_ms += gap;
  due_set = true; retry_ms = 0;
}

static bool start_discover(int32_t lat, int32_t lon, uint32_t now) {
  if (!radio_driver.isInRecvMode() || radio_driver.isReceiving()) { set_status("Ping skipped: radio busy"); retry_ms = now + SKIP_RETRY_MS; return false; }
  if (airtime_used(now) + 60 > BUDGET_MS) { set_status("Ping skipped: ping airtime budget used up for now"); retry_ms = now + SKIP_RETRY_MS; return false; }
  if (!T->startDiscovery()) return false;
  memset(P, 0, sizeof(Cur));
  P->disc_only = true;
  air[air_i] = { now, 60 }; air_i = (air_i + 1) % 64;
  new_uuid(P->uuid);
  P->ts = rtc_now(); P->lat = lat; P->lon = lon;
  NodePrefs* pr = T->prefs();
  P->tx_dbm = pr->tx_power_dbm; P->freq = pr->freq; P->bw = pr->bw; P->sf = pr->sf;
  int nf = radio_driver.getNoiseFloor();
  P->noise_ok = nf < 0 && nf >= -160; P->noise = nf;
  P->sent_ms = now; P->last_echo = -1;
  uint32_t w = base_window_ms(); P->win_ms = w < DISC_LISTEN_MS ? w : DISC_LISTEN_MS;
  last_disc_ms = now; if (!last_disc_ms) last_disc_ms = 1;
  s_disc++;
  listening = true;
  set_status("Checking nearby repeaters (no flood)");
  return true;
}

// a discover that a repeater answered: one ping record with no echoes and the best answer as its "neighbor" (the
// server's DISC status, as the app sends it), counted as heard
static void finish_discover() {
  listening = false;
  PingRec r = {};
  r.type = R_PING; r.n_echo = 0; r.tx_dbm = P->tx_dbm;
  memcpy(r.uuid, P->uuid, 16); r.ts = P->ts; r.lat_e6 = P->lat; r.lon_e6 = P->lon; r.tx_epoch = 0;
  r.flags = PF_DISC | PF_NEIGH | (P->noise_ok ? PF_NOISE : 0);
  r.window_ms = (uint16_t)min<uint32_t>(P->win_ms, 60000); r.noise_dbm = P->noise;
  bool saved = append(cur_id, &r, sizeof(r), nullptr, 0) && append(cur_id, &P->nb, sizeof(NeighRec));
  if (!saved) Serial.println("DRIVE could not save a discover");
  if (cur_hdr->start < CLOCK_MIN) cur_hdr->start = P->ts;
  s_pings++; s_heard++;
  int i = idx_find(cur_id);
  if (i >= 0 && idx[i].skipped < 65535) idx[i].skipped++;   // 2.2.0: floods saved in covered spots
  s_skipped++;
  int8_t best = P->nb.snr_in4 < P->nb.snr_out4 ? P->nb.snr_in4 : P->nb.snr_out4;
  have_last_ping_pos = true; last_ping_lat = P->lat; last_ping_lon = P->lon;
  have_trail = true; trail_lat = P->lat; trail_lon = P->lon;
  flush_trail();
  add_point(P->lat, P->lon, P->ts, 1, 1, 1, best);
  if (i >= 0 && idx[i].start < CLOCK_MIN) idx[i].start = cur_hdr->start;
  if (i >= 0) { idx[i].pings = s_pings; idx[i].heard = s_heard; idx[i].dist_m = s_dist; if (s_pings % 10 == 0) idx_save(); }
  result_ms = millis();
  tw_state = 1; tw_ms = result_ms; memcpy(tw_prefix, P->nb.prefix, 8); tw_in4 = P->nb.snr_in4; tw_out4 = P->nb.snr_out4;
  s_tw_asked++; s_tw_ok++; note_two_way(tw_in4, tw_out4);
  set_status("A nearby repeater answered (no flood needed)");
  char pre[17]; hex(pre, P->nb.prefix, 4);
  Serial.printf("DRIVE discover answered by %s in=%.1f out=%.1f\n", pre, P->nb.snr_in4 / 4.0, P->nb.snr_out4 / 4.0);
}

static bool do_ping(bool manual, uint32_t now) {
  int32_t lat, lon;
  if (ch_idx < 0) { set_status("Joining #wardriving"); return false; }
  if (rtc_now() < CLOCK_MIN) { set_status("Waiting for the clock (GPS time or Wi-Fi)"); retry_ms = now + SKIP_RETRY_MS; return false; }
  if (!get_fix(lat, lon)) { set_status(manual ? "No GPS fix: can't ping" : "Waiting for GPS"); return false; }
  if (!fix_fresh()) { set_status("GPS fix is old: waiting for a new one"); retry_ms = now + SKIP_RETRY_MS; return false; }
  if (in_home_zone(lat, lon)) { set_status("In your home zone: not pinging here"); retry_ms = now + 10000; return false; }
  const MSDriveRules::Rules rules = MSMapNet::driveRules();   // a copy: the Wi-Fi task may replace them
  if (rules.forced == MSDriveRules::LISTEN) { set_status("This region asks for listening only"); retry_ms = now + 10000; return false; }
  bool no_flood = rules.floodsOff() || (!manual && last_flood_ms && now - last_flood_ms + 500 < rules.floodGapMs());
  if (rules.floodsOff() || (!manual && !flood_next && S.smart && hybrid_here(lat, lon))) {
    if (last_disc_ms && now - last_disc_ms < DISC_GAP_MS) {   // repeaters' limit: wait for the next discover, don't flood
      set_status("Next check of nearby repeaters in %lu s", (unsigned long)((DISC_GAP_MS - (now - last_disc_ms) + 999) / 1000));
      retry_ms = last_disc_ms + DISC_GAP_MS; if (!retry_ms) retry_ms = 1;
      return false;
    }
    retry_ms = 0;
    if (start_discover(lat, lon, now)) return true;
    if (retry_ms) return false;   // held (radio busy, budget): asked again shortly
  }
  if (no_flood) {   // the region has no floods, or the last one was too short a time ago
    if (rules.floodsOff()) { flood_next = false; retry_ms = now + SKIP_RETRY_MS; return false; }
    set_status("Next ping in %lu s", (unsigned long)((rules.floodGapMs() - (now - last_flood_ms) + 999) / 1000));
    retry_ms = last_flood_ms + rules.floodGapMs(); if (!retry_ms) retry_ms = 1;
    return false;
  }
  if (!radio_driver.isInRecvMode() || radio_driver.isReceiving()) {
    set_status("Ping skipped: radio busy"); retry_ms = now + SKIP_RETRY_MS; return false;
  }
  if (user_sent_recently(now)) { set_status("Ping skipped: message just sent"); retry_ms = now + SKIP_RETRY_MS; return false; }
  static const char* A = "0123456789abcdefghijklmnopqrstuvwxyz";
  memset(P, 0, sizeof(Cur));
  for (int i = 0; i < 10; i++) { uint32_t r; do { r = esp_random() & 63; } while (r >= 36); P->tag[i] = A[r]; }
  snprintf(P->text, sizeof(P->text), "MS:%s", P->tag);   // the ping and nothing else goes on the air
  uint32_t at = ping_airtime_ms(strlen(P->text));
  if (airtime_used(now) + at > BUDGET_MS) { set_status("Ping skipped: ping airtime budget used up for now"); retry_ms = now + SKIP_RETRY_MS; return false; }
  uint32_t ts = rtc_now();
  uint32_t epoch = ts;
  if (!T->sendPing(ch_idx, P->text, &epoch, rules.scope)) { set_status("Ping failed: could not send"); retry_ms = now + 5000; return false; }
  flood_next = false; last_flood_ms = now ? now : 1;
  P->tx_epoch = epoch;
  air[air_i] = { now, at }; air_i = (air_i + 1) % 64;
  new_uuid(P->uuid);
  P->ts = ts; P->lat = lat; P->lon = lon; P->manual = manual;
  NodePrefs* pr = T->prefs();
  P->tx_dbm = pr->tx_power_dbm; P->freq = pr->freq; P->bw = pr->bw; P->sf = pr->sf;
  int nf = radio_driver.getNoiseFloor();
  P->noise_ok = nf < 0 && nf >= -160; P->noise = nf;
  P->sent_ms = now; P->last_echo = -1;
  next_due(manual, now);
  P->win_ms = base_window_ms();
  int32_t room = (int32_t)(due_ms - now) - 1000;   // never listen into the time the next ping is due
  P->ceil_ms = LISTEN_MAX_MS;
  if (room < (int32_t)P->ceil_ms) P->ceil_ms = room < 0 ? 0 : room;
  if (P->ceil_ms < P->win_ms) P->ceil_ms = P->win_ms;
  have_last_ping_pos = true; last_ping_lat = lat; last_ping_lon = lon;
  have_trail = true; trail_lat = lat; trail_lon = lon;
  flush_trail();
  add_point(lat, lon, ts, 1, 2, 0, -128);
  listening = true;
  set_status("Listening %lu s", (unsigned long)(P->win_ms / 1000));
  return true;
}

// raw packets heard (MSUplink tap, mesh loop = this task)
static void on_raw(const uint8_t* raw, size_t len, int8_t snr4) {
  if (!listening || !P || len < 4 || len > 255) return;
  mesh::Packet pk;
  if (!pk.readFrom(raw, (uint8_t)len)) return;
  if (pk.getPayloadType() != PAYLOAD_TYPE_GRP_TXT || !pk.isRouteFlood()) return;
  if (pk.payload_len < PATH_HASH_SIZE + CIPHER_MAC_SIZE + CIPHER_BLOCK_SIZE || pk.payload[0] != ch.hash[0]) return;
  uint8_t plain[MAX_PACKET_PAYLOAD + 1];
  int n = mesh::Utils::MACThenDecrypt(ch.secret, plain, &pk.payload[PATH_HASH_SIZE], pk.payload_len - PATH_HASH_SIZE);
  if (n <= 5) return;                              // other channel or bad MAC
  if (pk.getPathHashCount() == 0) return;          // our own transmission heard back, not a repeat
  uint32_t ts; memcpy(&ts, plain, 4);
  if (ts != P->tx_epoch) return;                   // an earlier ping, or someone else's message
  while (n > 5 && plain[n - 1] == 0) n--;
  plain[n] = 0;
  const char* text = (const char*)plain + 5;
  size_t tl = strlen(text), pl = strlen(P->text);
  bool match = strcmp(text, P->text) == 0 || (tl >= pl + 2 && strcmp(text + tl - pl, P->text) == 0 && text[tl - pl - 1] == ' ' && text[tl - pl - 2] == ':');
  if (!match) return;
  uint32_t now = millis();
  uint8_t hs = pk.getPathHashSize(); if (hs > 3) return;
  uint8_t hops = pk.getPathHashCount();
  int8_t rssi = MSUplink::lastRawRssi();
  if (rssi != RSSI_NONE && rssi > -30) return;    // a repeater in the same car (MeshMapper's rule): not coverage
  Echo e = {}; memcpy(e.rep, pk.path, hs); e.hs = hs; e.hops = hops; e.snr4 = snr4; e.rssi = rssi; e.delay = (uint16_t)min<uint32_t>(now - P->sent_ms, 65535);
  if (!P->has_hash) { pk.calculatePacketHash(P->hash); P->has_hash = true; }
  P->last_echo = (int32_t)(now - P->sent_ms);
  // one echo per repeater: the copy that reached us most directly, then the best SNR
  for (int i = 0; i < P->n; i++) {
    Echo& o = P->e[i];
    if (o.hs != hs || memcmp(o.rep, e.rep, hs) != 0) continue;
    if (hops < o.hops || (hops == o.hops && snr4 > o.snr4)) o = e;
    return;
  }
  if (P->n < MAX_ECHO) P->e[P->n++] = e;
  if (npts > 0 && pts[npts - 1].ping && pts[npts - 1].heard == 2) { pts[npts - 1].repeaters = P->n; ver++; }
}

static void finish_ping() {
  listening = false;
  if (P->cut && P->n == 0) {   // a listen cut short by a radio problem is no evidence of "heard nothing"
    if (npts > 0 && pts[npts - 1].ping && pts[npts - 1].heard == 2) { npts--; ver++; }
    set_status("Ping cut short by the radio: not counted");
    return;
  }
  PingRec r = {};
  r.type = R_PING; r.n_echo = P->n; r.tx_dbm = P->tx_dbm;
  memcpy(r.uuid, P->uuid, 16); r.ts = P->ts; r.lat_e6 = P->lat; r.lon_e6 = P->lon; r.tx_epoch = P->tx_epoch;
  memcpy(r.tag, P->tag, 10);
  if (!P->has_hash) { rebuild_hash(P->hash); P->has_hash = true; }
  memcpy(r.hash, P->hash, 8);
  r.flags = PF_HASH | (P->manual ? PF_MANUAL : 0) | (P->noise_ok ? PF_NOISE : 0) | (P->neigh ? PF_NEIGH : 0);
  r.window_ms = (uint16_t)min<uint32_t>(P->win_ms, 60000); r.noise_dbm = P->noise;
  EchoRec er[MAX_ECHO];
  for (int k = 0; k < P->n; k++) {
    memcpy(er[k].rep, P->e[k].rep, 3); er[k].meta = (uint8_t)((P->e[k].hs - 1) | (min<uint8_t>(P->e[k].hops, 63) << 2));
    er[k].snr4 = P->e[k].snr4; er[k].rssi = P->e[k].rssi; er[k].delay_ms = P->e[k].delay;
  }
  bool saved = append(cur_id, &r, sizeof(r), er, sizeof(EchoRec) * P->n) && (!P->neigh || append(cur_id, &P->nb, sizeof(NeighRec)));
  if (!saved) Serial.println("DRIVE could not save a ping");
  if (cur_hdr->start < CLOCK_MIN) cur_hdr->start = P->ts;   // started before the clock was set: the drive starts at its first ping
  s_pings++; if (P->n) s_heard++;
  note_echoes(P->e, P->n, npts > 0 && pts[npts - 1].ping && pts[npts - 1].heard == 2 ? npts - 1 : -1);
  int8_t best; best_of(P->e, P->n, best);
  if (npts > 0 && pts[npts - 1].ping && pts[npts - 1].heard == 2) { Point& pt = pts[npts - 1]; pt.heard = P->n ? 1 : 0; pt.repeaters = P->n; pt.best_snr4 = best; ver++; }
  int i = idx_find(cur_id);
  if (i >= 0 && idx[i].start < CLOCK_MIN) idx[i].start = cur_hdr->start;
  if (i >= 0) { idx[i].pings = s_pings; idx[i].heard = s_heard; idx[i].dist_m = s_dist; if (s_pings % 10 == 0) idx_save(); }
  result_ms = millis();
  if (P->disc_sent) {   // the two-way check ran for this ping: keep its result for the Drive strip and sheet
    tw_state = P->neigh ? 1 : 2; tw_ms = result_ms;
    s_tw_asked++; if (P->neigh) s_tw_ok++;
    if (P->neigh) { memcpy(tw_prefix, P->nb.prefix, 8); tw_in4 = P->nb.snr_in4; tw_out4 = P->nb.snr_out4; note_two_way(tw_in4, tw_out4); }
  }
  if (P->n) set_status("Heard by %d", P->n); else set_status("Heard nothing");
  Serial.printf("DRIVE ping %s heard=%d window=%lu ms\n", P->text, P->n, (unsigned long)P->win_ms);
  if (SPIFFS.totalBytes() - SPIFFS.usedBytes() < SPIFFS_SPARE || (i >= 0 && idx[i].bytes > FILES_MAX)) {
    stopping = true; finish_stop(); set_status("Drive stopped: storage full");
  }
}

static void listen_step(uint32_t now) {
  uint32_t waited = now - P->sent_ms;
  NodePrefs* pr = T->prefs();
  if (P->disc_only) {   // Smart pinging discover: wait, then take the best repeater that answered
    if (pr->freq != P->freq || pr->bw != P->bw || pr->sf != P->sf) { listening = false; set_status("Check cut short by the radio: not counted"); return; }
    if (waited < P->win_ms) { set_status("Checking nearby repeaters, %lu s", (unsigned long)((P->win_ms - waited + 999) / 1000)); return; }
    UITask::Discovered d[24]; int nd = T->discovered(d, 24);
    int best = -1, best_score = -1000;
    for (int i = 0; i < nd; i++) {
      if (d[i].type != ADV_TYPE_REPEATER) continue;
      int score = d[i].snr_in4 < d[i].snr_out4 ? d[i].snr_in4 : d[i].snr_out4;
      if (score > best_score) { best_score = score; best = i; }
    }
    if (best >= 0) {
      P->neigh = true; memcpy(P->nb.prefix, d[best].prefix, 8); P->nb.snr_in4 = d[best].snr_in4; P->nb.snr_out4 = d[best].snr_out4;
      finish_discover();
      next_due(false, P->sent_ms);
    } else {   // nobody in direct range: a gap after all, so the flood goes out now
      listening = false; s_disc_miss++; retry_ms = 0;
      if (MSMapNet::driveRules().floodsOff()) {   // nothing more to send here: the next check comes at its own time
        next_due(false, P->sent_ms);
        set_status("No repeater answered the check");
        Serial.println("DRIVE discover: no answer, no floods in this region");
        return;
      }
      flood_next = true;
      set_status("No repeater answered the check: pinging the mesh");
      Serial.println("DRIVE discover: no answer, flooding");
    }
    return;
  }
  if (pr->freq != P->freq || pr->bw != P->bw || pr->sf != P->sf) { P->cut = true; finish_ping(); return; }
  if (waited < P->win_ms) {
    uint32_t left = (P->win_ms - waited + 999) / 1000;
    if (P->n) set_status("Listening %lu s, heard by %d", (unsigned long)left, P->n); else set_status("Listening %lu s", (unsigned long)left);
    return;
  }
  // repeats still arriving (the newest under 4 s old): keep listening in 500 ms steps, up to 15 s, never into the next due time
  if (base_window_ms() >= ADAPT_MIN_BASE_MS && P->last_echo >= 0 && P->win_ms < P->ceil_ms && P->win_ms - (uint32_t)P->last_echo < EXTEND_GAP_MS) {
    uint32_t step = P->ceil_ms - P->win_ms; if (step > EXTEND_STEP_MS) step = EXTEND_STEP_MS;
    P->win_ms += step;
    return;
  }
  // two-way check: one zero-hop discover after the listen window, when the next ping is at least 4 s away and the ping
  // airtime budget has room; the repeaters that answer give their SNR of us and ours of them (Drive Format "neighbor")
  if (S.two_way && !P->disc) {
    P->disc = true;
    if ((int32_t)(due_ms - now) >= 4000 && airtime_used(now) + 60 <= BUDGET_MS && T->startDiscovery()) {
      air[air_i] = { now, 60 }; air_i = (air_i + 1) % 64;
      P->disc_ms = now; P->disc_sent = true; set_status("Two-way check");
      return;
    }
  }
  if (P->disc && P->disc_ms) {
    if (now - P->disc_ms < 3000) return;
    UITask::Discovered d[24]; int nd = T->discovered(d, 24);
    int best = -1, best_score = -1000;
    for (int i = 0; i < nd; i++) {
      if (d[i].type != ADV_TYPE_REPEATER) continue;
      int score = d[i].snr_in4 < d[i].snr_out4 ? d[i].snr_in4 : d[i].snr_out4;   // the weaker direction limits the link
      if (score > best_score) { best_score = score; best = i; }
    }
    if (best >= 0) { P->neigh = true; memcpy(P->nb.prefix, d[best].prefix, 8); P->nb.snr_in4 = d[best].snr_in4; P->nb.snr_out4 = d[best].snr_out4; }
    P->disc_ms = 0;
  }
  finish_ping();
}

#ifdef MS_TDECK_UI
// A mark is a trail record with its number in the spare bytes: older firmware reads it as a plain point of the trail.
int markCount() { return n_marks; }
int mark() {
  int32_t lat, lon;
  if (st == IDLE || !get_fix(lat, lon) || !fix_fresh() || rtc_now() < CLOCK_MIN) return 0;
  uint8_t no = n_marks < 255 ? n_marks + 1 : 255;
  if (trail_n >= 16) flush_trail();
  TrailRec r = { R_TRAIL, { no, 0, 0 }, rtc_now(), lat, lon };
  trail_q[trail_n++] = r;
  flush_trail();                       // on storage at once
  if (npts < MAX_POINTS) { add_point(lat, lon, r.ts, 0, 0, 0, -128); pts[npts - 1].mark = no; }
  n_marks++;
  return no;
}
#endif
bool pingNow() {
  if (st == IDLE) { set_status("Not driving"); return false; }
  if (st == PAUSED) { set_status("Phone app connected: paused"); return false; }
  if (user_pause) { set_status("Paused: resume to ping"); return false; }
  if (listening) { set_status("Still listening to the last ping"); return false; }
  return do_ping(true, millis());
}

// ------------------------------------------------------------------ drive loop
static void track(uint32_t now) {
  int32_t lat, lon;
  gps_fix = get_fix(lat, lon);
  if (!gps_fix) { at_home = false; fix_old = false; return; }
  fix_old = !fix_fresh();
  at_home = in_home_zone(lat, lon);
  if (!have_track) { have_track = true; track_lat = lat; track_lon = lon; }
  double d = hav_m(track_lat, track_lon, lat, lon);
  if (d >= 8) { s_dist += (uint32_t)d; track_lat = lat; track_lon = lon; }   // 8 m: GPS jitter standing still is not distance
  if (!have_trail) { have_trail = true; trail_lat = lat; trail_lon = lon; }
  if (hav_m(trail_lat, trail_lon, lat, lon) >= TRAIL_M && rtc_now() >= CLOCK_MIN) {
    trail_lat = lat; trail_lon = lon;
    TrailRec r = { R_TRAIL, { 0, 0, 0 }, rtc_now(), lat, lon };
    trail_q[trail_n++] = r;
    add_point(lat, lon, r.ts, 0, 0, 0, -128);
    if (trail_n == 16) flush_trail();
  }
  metres_to_go = 0;
  if (have_last_ping_pos) {
    double m = S.min_distance_m - hav_m(last_ping_lat, last_ping_lon, lat, lon);
    metres_to_go = m > 0 ? (int)ceil(m) : 0;
  }
}

static void drive_loop(uint32_t now) {
  if (st == IDLE) return;
  if (joining) {
    int ci = find_channel(nullptr);
    if (ci >= 0) { ch_idx = ci; joining = false; set_status("Driving"); }
    else if ((int32_t)(now - join_deadline) > 0) { joining = false; set_status("Couldn't join #wardriving"); stop(); return; }
    else return;
  }
  if (listening) { listen_step(now); if (!listening && stopping) finish_stop(); return; }
  if (stopping) { finish_stop(); return; }
  if (st == PAUSED) { st = RUNNING; set_status("Driving"); }   // (before 0.4 a connected phone app paused the drive)
  if (user_pause) return;   // paused by the user: the ping on the air finished above; nothing else until resume
  if (now - last_track_ms >= 1000) { last_track_ms = now; track(now); }
  if (!gps_fix) {
    if (!nofix_since) nofix_since = now;
    uint32_t s = (now - nofix_since) / 1000;
    if (!have_last_ping_pos) set_status("Waiting for GPS (%lu s)", (unsigned long)s);
    else set_status(s >= 20 ? "No GPS fix: check Tools, GPS" : "No GPS fix: waiting to ping");
    return;
  }
  nofix_since = 0;
  if (rtc_now() < CLOCK_MIN) { set_status("Waiting for the clock (GPS time or Wi-Fi)"); return; }
  if (retry_ms && (int32_t)(now - retry_ms) < 0) return;   // a skipped ping is asked again 2 s later
  if (!due_set) { do_ping(false, now); return; }   // the first ping goes as soon as there is a fix
  int32_t to_due = (int32_t)(due_ms - now);
  if (to_due > 0) {
    if (result_ms && now - result_ms < 5000) return;   // keep "Heard by N" up for a moment
    if (metres_to_go > 0) set_status("Next ping in %ld s, move %d %s more", (long)((to_due + 999) / 1000), MSUnits::shortValue(metres_to_go), MSUnits::shortUnit());
    else set_status("Next ping in %ld s", (long)((to_due + 999) / 1000));
    return;
  }
  if (metres_to_go > 0) { set_status("Move %d %s more", MSUnits::shortValue(metres_to_go), MSUnits::shortUnit()); return; }   // feet or metres (Distances)
  do_ping(false, now);
}

// ------------------------------------------------------------------ upload: body builder (runs in steps on the UI loop)
struct Buf {
  char* p = nullptr; size_t cap = 0, len = 0; bool over = false;
  void add(const char* fmt, ...) {
    if (over) return;
    va_list ap; va_start(ap, fmt); int n = vsnprintf(p + len, cap - len, fmt, ap); va_end(ap);
    if (n < 0 || (size_t)n >= cap - len) { over = true; return; }
    len += n;
  }
  void str(const char* s) {   // JSON string with escapes; control characters dropped (the server removes them anyway)
    add("\"");
    for (; *s && !over; s++) {
      unsigned char c = (unsigned char)*s;
      if (c == '"' || c == '\\') add("\\%c", c);
      else if (c >= 0x20) { if (len + 1 >= cap) { over = true; break; } p[len++] = c; p[len] = 0; }
    }
    add("\"");
  }
};

enum JobKind { J_NONE = 0, J_UPLOAD, J_KEY };
struct Job {
  JobKind kind; uint32_t id; int n; uint32_t end_off; bool pingless, live;
  Buf body; char* resp; int resp_len;
  volatile bool running, done; int status; int retry_after;
};
static Job job = {};
static struct { bool on; File f; uint32_t id, off, stop_off; int n; bool live; } bld = {};

static bool job_busy() { return bld.on || job.running || job.done; }
static uint32_t job_id() { return bld.on ? bld.id : job.id; }

static void session_json(Buf& b, const HdrRec& h, const Idx& e) {
  char u[40], t[24];
  b.add("{\"format\":\"meshsonar.drive.v1.3\",\"app\":{\"name\":\"MeshSonar Firmware\",\"version\":\"%s\",\"platform\":\"esp32\"},", MS_FW_VERSION);
  uint32_t start = h.start >= CLOCK_MIN ? h.start : e.start;
  uuid_str(u, h.uuid); iso(t, start);
  b.add("\"session\":{\"id\":\"%s\",\"started_at\":\"%s\",\"ended_at\":", u, t);
  if (e.flags & F_ENDED) { iso(t, e.end < start ? start : e.end); b.add("\"%s\"", t); } else b.add("null");
  b.add(",\"label\":"); if (h.label[0]) b.str(h.label); else b.add("null");
  b.add(",\"channel\":\"%s\",\"radio\":{\"freq_mhz\":%.3f,\"bw_khz\":%.1f,\"sf\":%u,\"cr\":%u,\"tx_dbm\":%d},", CHANNEL,
        h.freq_mhz, h.bw_khz, h.sf, h.cr, h.tx_dbm);
  b.add("\"antenna\":{\"type\":\"internal\",\"gain_dbi\":null,\"height_m\":null},");
  char pk[65]; hex(pk, h.pub, 32);
  b.add("\"companion\":{\"public_key\":\"%s\",\"name\":", pk);
  if (h.node[0]) b.str(h.node); else b.add("null");
  b.add(",\"firmware\":"); b.str(h.fw);
  b.add("},\"enrich\":{\"weather\":true}},\"pings\":[");
}

static void ping_json(Buf& b, const PingRec& r, const EchoRec* er, bool first, const NeighRec* nb) {
  char u[40], t[24], tag[11], hh[17];
  uuid_str(u, r.uuid); iso(t, r.ts); memcpy(tag, r.tag, 10); tag[10] = 0;
  b.add("%s{\"id\":\"%s\",\"ts\":\"%s\",\"lat\":%.6f,\"lon\":%.6f,\"gps_accuracy_m\":null,\"speed_mps\":null,\"kind\":\"tx\",\"noise_floor_dbm\":",
        first ? "" : ",", u, t, r.lat_e6 / 1e6, r.lon_e6 / 1e6);
  if (r.flags & PF_NOISE) b.add("%d", r.noise_dbm); else b.add("null");
  b.add(",\"echoes\":[");
  for (int k = 0; k < r.n_echo; k++) {
    char rep[7]; hex(rep, er[k].rep, (er[k].meta & 3) + 1);
    b.add("%s{\"repeater\":\"%s\",\"snr_db\":%.2f,\"rssi_dbm\":", k ? "," : "", rep, er[k].snr4 / 4.0);
    if (er[k].rssi != RSSI_NONE && er[k].rssi <= 0) b.add("%d", er[k].rssi); else b.add("null");
    b.add(",\"hops\":%u,\"path\":null,\"delay_ms\":%u}", er[k].meta >> 2, er[k].delay_ms);
  }
  // A Smart pinging discover a repeater answered: that repeater heard us directly, so it is a hop-1 echo and the ping
  // is heard (outcome "echo"), as on the radio's own map and as the app (1.0.12) and MeshMapper's DISC upload it. Up to
  // 2.2.1 it went up with no echoes and outcome "no_reply"; the server repairs those (site migration 0200).
  bool disc_heard = (r.flags & PF_DISC) && nb;
  if (disc_heard) {
    char rk[17]; hex(rk, nb->prefix, 8);
    b.add("%s{\"repeater\":\"%s\",\"snr_db\":%.2f,\"rssi_dbm\":null,\"hops\":1,\"path\":null,\"delay_ms\":null}", r.n_echo ? "," : "", rk, nb->snr_in4 / 4.0);
  }
  b.add("]");
  if (nb) {   // Drive Format "neighbor": { repeater, local_snr_db, local_rssi_dbm, remote_snr_db }
    char rk[17]; hex(rk, nb->prefix, 8);
    b.add(",\"neighbor\":{\"repeater\":\"%s\",\"local_snr_db\":%.2f,\"local_rssi_dbm\":null,\"remote_snr_db\":%.2f}", rk, nb->snr_in4 / 4.0, nb->snr_out4 / 4.0);
  } else b.add(",\"neighbor\":null");
  if (r.flags & PF_HASH) { hex(hh, r.hash, 8); b.add(",\"pkt_hash\":\"%s\"", hh); }
  if (r.flags & PF_DISC) b.add(",\"tx_epoch_s\":null,\"wire_tag\":null,\"tx_dbm\":%d", r.tx_dbm);   // a discover: nothing on the channel
  else b.add(",\"tx_epoch_s\":%lu,\"wire_tag\":\"%s\",\"tx_dbm\":%d", (unsigned long)r.tx_epoch, tag, r.tx_dbm);
  if (r.window_ms >= 1000 && r.window_ms <= 60000) b.add(",\"window_ms\":%u", r.window_ms);
  b.add(",\"outcome\":\"%s\"}", (r.n_echo || disc_heard) ? "echo" : "no_reply");
}

static void http_task(void*);

static bool alloc_buffers(size_t want) {
  size_t ps = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
  size_t cap = want; if (ps < cap + 128 * 1024) cap = ps > 144 * 1024 ? ps - 128 * 1024 : 0;
  if (cap < 8 * 1024) return false;
  job.body.p = (char*) heap_caps_malloc(cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  job.resp = (char*) heap_caps_malloc(2048, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (job.resp) job.resp[0] = 0;   // a failed connection never writes it: the log printed old PSRAM bytes
  if (!job.body.p || !job.resp) { if (job.body.p) heap_caps_free(job.body.p); if (job.resp) heap_caps_free(job.resp); job.body.p = job.resp = nullptr; return false; }
  job.body.cap = cap; job.body.len = 0; job.body.over = false; job.body.p[0] = 0;
  return true;
}
static void free_buffers() {
  if (job.body.p) heap_caps_free(job.body.p);
  if (job.resp) heap_caps_free(job.resp);
  job.body.p = job.resp = nullptr; job.body.cap = job.body.len = 0;
}

// a job built but waiting for the uplink to hand back its RAM (MSUplink::makeRoom closes it off the main loop)
static uint8_t room_wait = 0;   // 0 none, 1 an upload, 2 a key request
static bool launch_task() {
  if (!MSUplink::makeRoom((size_t)STACK + 1536)) { set_up("Waiting for free memory"); return false; }
  job.running = true; job.done = false; job.status = 0; job.retry_after = -1; job.resp_len = 0;
  MSUplink::jobStart();
  if (xTaskCreatePinnedToCore(http_task, "msdrive", STACK, nullptr, 0,   /* idle priority, like MSNetStats / MSMapNet */ nullptr, 0) != pdPASS) {
    MSUplink::jobEnd(); job.running = false; set_up("Waiting for free memory"); return false;
  }
  return true;
}

static bool begin_build(int di, bool live) {
  Idx& e = idx[di];
  char p[24]; file_path(p, e.id);
  bld.f = SPIFFS.open(p, FILE_READ);
  if (!bld.f) { e.flags |= F_UPFAIL; set_up("Drive file missing"); return false; }
  HdrRec h;
  if (bld.f.read((uint8_t*)&h, sizeof(h)) != sizeof(h) || h.magic != HDR_MAGIC) { bld.f.close(); e.flags |= F_UPFAIL; set_up("Drive file damaged"); return false; }
  if (!alloc_buffers(CHUNK_MAX * 900 + 4096)) { bld.f.close(); set_up("Waiting for free memory"); return false; }
  bld.on = true; bld.id = e.id; bld.n = 0; bld.live = live;
  bld.off = e.synced_off < sizeof(HdrRec) ? sizeof(HdrRec) : e.synced_off;
  bld.stop_off = bld.f.size();   // records appended while building wait for the next upload
  bld.f.seek(bld.off);
  session_json(job.body, h, e);
  job.pingless = e.pings <= e.synced;
  return true;
}

// adds up to 20 pings per call; returns true when the body is finished (or abandoned: bld.on false)
static bool build_step() {
  EchoRec er[MAX_ECHO];
  for (int k = 0; k < 20; k++) {
    if (bld.n >= chunk_max || bld.off >= bld.stop_off) return true;
    if (job.body.cap - job.body.len < 1024 + MAX_ECHO * 140) return true;
    int t = bld.f.peek();
    if (t < 0) return true;
    if (t == R_PING) {
      PingRec r;
      if (bld.f.read((uint8_t*)&r, sizeof(r)) != sizeof(r) || r.n_echo > MAX_ECHO) { bld.stop_off = bld.off; return true; }
      if (bld.f.read((uint8_t*)er, sizeof(EchoRec) * r.n_echo) != sizeof(EchoRec) * r.n_echo) { bld.stop_off = bld.off; return true; }
      NeighRec nb; bool has_nb = r.flags & PF_NEIGH;
      if (has_nb && bld.f.read((uint8_t*)&nb, sizeof(nb)) != sizeof(nb)) { bld.stop_off = bld.off; return true; }
      size_t rec_len = sizeof(r) + sizeof(EchoRec) * r.n_echo + (has_nb ? sizeof(NeighRec) : 0);
      if (in_home_zone(r.lat_e6, r.lon_e6)) { bld.off += rec_len; continue; }   // home zone (also older pings): never uploaded
      { char rc[4]; ping_region(r.lat_e6, r.lon_e6, rc);   // one region per upload: a new region starts the next chunk
        if (bld.n == 0) memcpy(chunk_region, rc, 4);
        else if (strcmp(rc, chunk_region) != 0) { bld.stop_off = bld.off; return true; } }
      size_t mark = job.body.len;
      ping_json(job.body, r, er, bld.n == 0, has_nb ? &nb : nullptr);
      if (job.body.over) { job.body.over = false; job.body.len = mark; job.body.p[mark] = 0; return true; }
      bld.n++;
      bld.off += rec_len;
    } else if (t == R_TRAIL) { bld.f.seek(bld.off + sizeof(TrailRec)); bld.off += sizeof(TrailRec); }
    else if (t == R_END) { bld.f.seek(bld.off + sizeof(EndRec)); bld.off += sizeof(EndRec); }
    else { bld.stop_off = bld.off; return true; }
  }
  return false;
}

static void finish_build() {
  bld.f.close(); bld.on = false;
  int di = idx_find(bld.id);
  if (di < 0) { free_buffers(); return; }
  job.body.add("]}");
  if (job.body.over) { free_buffers(); set_up("Upload too big for memory"); chunk_max = max(1, chunk_max / 2); return; }
  if (bld.n == 0 && !job.pingless) {
    // nothing readable past the synced mark: the counts in the index were ahead of the file (a restart mid-ping)
    idx[di].pings = idx[di].synced; idx_save(); free_buffers(); return;
  }
  if (bld.n == 0 && (!(idx[di].flags & F_ENDED) || (idx[di].flags & F_ENDSENT))) { free_buffers(); return; }
  job.kind = J_UPLOAD; job.id = bld.id; job.n = bld.n; job.end_off = bld.off; job.live = bld.live; job.pingless = bld.n == 0;
  if (bld.n == 0 && !chunk_region[0]) { const char* c = MSUplink::iata(); if (c && strlen(c) == 3) memcpy(chunk_region, c, 4); }
  set_urls(chunk_region);
  if (!launch_task()) {
    if (MSUplink::roomComing()) { room_wait = 1; return; }   // keep the job: launched as soon as the RAM is back
    free_buffers(); job.kind = J_NONE; backoff_until = millis() + 30000; return;
  }
  set_up(job.pingless ? "Sending the drive's end time" : "Uploading %d pings", job.n);
}

// ------------------------------------------------------------------ upload: HTTPS task
static volatile int hdr_retry = -1;
static esp_err_t http_ev(esp_http_client_event_t* e) {
  if (e->event_id == HTTP_EVENT_ON_HEADER && e->header_key && e->header_value && strcasecmp(e->header_key, "Retry-After") == 0)
    hdr_retry = atoi(e->header_value);
  return ESP_OK;
}

// Internal RAM is the tightest resource: never start a TLS handshake while the uplink is (re)connecting (MSMapNet's rule)
static void wait_uplink_quiet() {
  uint32_t since = millis();
  for (int i = 0; i < 40; i++) {
    if (!MSUplink::connecting() || !MSWifi::connected()) return;
    if (millis() - since > 120000) return;
    vTaskDelay(pdMS_TO_TICKS(500));
  }
}

static void http_task(void*) {
  MSTlsWdt::begin();   // see MSTlsWdt.h
  bool gated = MSNetGate::take();   // one background HTTPS job at a time
  wait_uplink_quiet();
  hdr_retry = -1;
  int status = -1;
  if (MSWifi::connected()) {
    esp_http_client_config_t cfg = {};
    cfg.url = job.kind == J_KEY ? url_key : url_upload;
    cfg.method = HTTP_METHOD_POST;
    cfg.crt_bundle_attach = esp_crt_bundle_attach;
    cfg.timeout_ms = 20000;
    cfg.buffer_size = 1024;
    cfg.buffer_size_tx = 1024;
    cfg.user_agent = "MeshSonar-Firmware/" MS_FW_VERSION;
    cfg.event_handler = http_ev;
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (c) {
      esp_http_client_set_header(c, "Content-Type", "application/json");
      if (job.kind == J_UPLOAD) esp_http_client_set_header(c, "x-driver-key", drv_key);
      if (esp_http_client_open(c, job.body.len) == ESP_OK) {
        size_t sent = 0;
        while (sent < job.body.len) {
          int w = esp_http_client_write(c, job.body.p + sent, job.body.len - sent);
          if (w <= 0) break;
          sent += w;
        }
        if (sent == job.body.len && esp_http_client_fetch_headers(c) >= 0) {
          status = esp_http_client_get_status_code(c);
          int got = 0, r;
          while (got < 2047 && (r = esp_http_client_read(c, job.resp + got, 2047 - got)) > 0) got += r;
          job.resp[got] = 0; job.resp_len = got;
        } else status = -2;
      }
      esp_http_client_close(c);
      esp_http_client_cleanup(c);
    }
  }
  job.status = status; job.retry_after = hdr_retry;
  if (gated) MSNetGate::give();
  job.running = false; job.done = true;
  MSTlsWdt::end();
  MSUplink::jobEnd();
  vTaskDelete(nullptr);
}

// ------------------------------------------------------------------ upload: results
static long json_num(const char* s, const char* key) {
  char k[32]; snprintf(k, sizeof(k), "\"%s\":", key);
  const char* p = strstr(s, k);
  return p ? atol(p + strlen(k)) : -1;
}
static bool json_str(const char* s, const char* key, char* out, size_t n) {
  char k[32]; snprintf(k, sizeof(k), "\"%s\":\"", key);
  const char* p = strstr(s, k);
  if (!p) return false;
  p += strlen(k);
  size_t i = 0;
  while (*p && *p != '"' && i < n - 1) out[i++] = *p++;
  out[i] = 0;
  return *p == '"' && i > 0;
}
static void backoff(uint32_t ms) { backoff_until = millis() + ms; }
static void soft_fail() {   // 5xx, timeouts, no network: everything stays, back off 30 s doubling to 15 min
  backoff_ms = backoff_ms ? min<uint32_t>(backoff_ms * 2, 900000) : 30000;
  backoff(backoff_ms);
}

static void job_result() {
  int st_code = job.status;
  const char* resp = job.resp ? job.resp : "";
  if (job.kind == J_KEY) {
    char k[96] = "", d[40] = "";
    if (st_code == 201 && json_str(resp, "key", k, sizeof(k))) {
      json_str(resp, "driverId", d, sizeof(d));
      strncpy(drv_key, k, sizeof(drv_key) - 1); strncpy(drv_id, d, sizeof(drv_id) - 1);
      key_state = KEY_OK; save_key(); backoff_ms = 0;
      set_up("Driver key ready (%.6s...)", drv_key);
      Serial.printf("DRIVE key issued %.6s... driver %s\n", drv_key, drv_id);
    } else {
      key_state = KEY_NONE;
      if (st_code == 429) { set_up("MeshSonar is busy: key request later"); backoff(job.retry_after > 0 ? job.retry_after * 1000UL : 60000); }
      else { set_up(st_code < 0 ? "Can't reach MeshSonar for a driver key" : "MeshSonar refused the key request (%d)", st_code); soft_fail(); }
      Serial.printf("DRIVE key request failed: HTTP %d\n", st_code);
    }
    return;
  }
  int di = idx_find(job.id);
  if (job.live) last_live_up = millis();
  if (st_code == 200) {
    backoff_ms = 0;
    long stored = json_num(resp, "stored"), dup = json_num(resp, "duplicate"), rej = json_num(resp, "rejected");
    if (di >= 0) {
      Idx& e = idx[di];
      if (job.pingless) e.flags |= F_ENDSENT;
      else { e.synced += job.n; e.synced_off = job.end_off; if (e.synced > e.pings) e.pings = e.synced; }
      idx_save();
    }
    if (job.pingless) set_up("Drive uploaded");
    else if (rej > 0) set_up("Uploaded %d pings (%ld rejected)", job.n, rej);
    else set_up("Uploaded %d pings", job.n);
    Serial.printf("DRIVE upload %08lx ok n=%d stored=%ld duplicate=%ld rejected=%ld\n", (unsigned long)job.id, job.n, stored, dup, rej);
    if (chunk_max < CHUNK_MAX) chunk_max = min(CHUNK_MAX, chunk_max * 2);
    backoff(1500);   // a short gap between requests (the server allows 30 a minute per key)
    return;
  }
  Serial.printf("DRIVE upload %08lx HTTP %d %.120s\n", (unsigned long)job.id, st_code, resp);
  if (st_code == 413) {
    if (job.n > 1) { chunk_max = max(1, job.n / 2); set_up("Upload too large: sending smaller parts"); backoff(1000); }
    else if (di >= 0) {   // the server refused a single ping as too large: count it as rejected, never resend it
      idx[di].synced += 1; idx[di].synced_off = job.end_off; idx_save(); set_up("One ping refused as too large");
    }
  } else if (st_code == 401 || st_code == 403) {
    key_state = KEY_BAD; save_key();
    set_up(st_code == 401 ? "Driver key refused: get a new one in Drive settings" : "Driver key not approved");
  } else if (st_code == 429) {
    set_up("MeshSonar asked us to slow down");
    backoff(job.retry_after > 0 ? job.retry_after * 1000UL : 60000);
  } else if (st_code == 400 || st_code == 409) {
    char err[64] = ""; json_str(resp, "error", err, sizeof(err));
    if (di >= 0) { idx[di].flags |= F_UPFAIL; idx_save(); }
    force_up = false;   // a forced upload would otherwise pick the refused drive again at once
    set_up("Upload refused: %s", err[0] ? err : (st_code == 409 ? "session belongs to another driver" : "bad drive"));
  } else {
    set_up(st_code < 0 ? "Can't reach MeshSonar: will retry" : "MeshSonar error %d: will retry", st_code);
    soft_fail();
  }
}

static int pick_upload(uint32_t now, bool* live) {
  *live = false;
  int ci = idx_find(cur_id);
  if (st != IDLE && ci >= 0) {
    Idx& e = idx[ci];
    bool due = force_up || (S.upload_live && now - last_live_up >= S.upload_every_min * 60000UL);
    if (due && e.pings > e.synced) { *live = true; return ci; }
  }
  for (int i = 0; i < nidx; i++) {
    if (st != IDLE && i == ci) continue;
    Idx& e = idx[i];
    if ((e.flags & F_RUNNING) || ((e.flags & F_UPFAIL) && !force_up)) continue;
    if (e.pings > e.synced || ((e.flags & F_ENDED) && !(e.flags & F_ENDSENT))) return i;
  }
  return -1;
}

static void up_loop(uint32_t now) {
  if (job.done) { job.done = false; job_result(); free_buffers(); job.kind = J_NONE; last_job_end = now; if (prune_wanted) prune(0); return; }
  if (job.running) return;
  if (room_wait) {
    uint8_t w = room_wait;
    if (launch_task()) { room_wait = 0; if (w == 1) set_up(job.pingless ? "Sending the drive's end time" : "Uploading %d pings", job.n); else set_up("Asking MeshSonar for a driver key"); return; }
    if (MSUplink::roomComing()) return;
    room_wait = 0; free_buffers(); if (w == 2) key_state = KEY_NONE; job.kind = J_NONE; backoff(30000); return;
  }
  if (bld.on) { if (build_step()) finish_build(); return; }
  if (prune_wanted) prune(0);
  if (now - last_job_end < 3000) return;   // the finished task's stack is released by the idle task first
  if ((int32_t)(now - backoff_until) < 0) return;
  bool live = false;
  int di = pick_upload(now, &live);
  // the driver key is made the first time the radio is on Wi-Fi ("generate a key at install", Andy 2026-11-28), not at
  // the first upload: the radio is then ready to drive, and the key exists for the account link
  if (di < 0 && !(key_state == KEY_NONE && MSWifi::connected())) { force_up = false; return; }
  if (!MSWifi::connected()) { if (strncmp(up_last, "Waiting", 7) != 0 && !strstr(up_last, "retry")) set_up("Waiting for Wi-Fi to upload"); return; }
  if (key_state == KEY_BAD) return;
  if (key_state == KEY_NONE) {   // a key made at install, no user input (Andy's decision): "<node name> radio"
    char name[61]; const char* nn = T->prefs()->node_name;
    snprintf(name, sizeof(name), "%s radio", nn[0] ? nn : "MeshSonar");
    if (!alloc_buffers(8 * 1024)) { set_up("Waiting for free memory"); return; }   // the buffer helper keeps at least 8 KB
    job.body.add("{\"name\":"); job.body.str(name); job.body.add("}");
    job.kind = J_KEY; job.id = 0; job.n = 0; job.live = false; job.pingless = false;
    key_state = KEY_REQUESTING;
    if (!launch_task()) {
      if (MSUplink::roomComing()) { room_wait = 2; return; }
      free_buffers(); key_state = KEY_NONE; job.kind = J_NONE; backoff(30000); return;
    }
    set_up("Asking MeshSonar for a driver key");
    return;
  }
  if (di < 0) { force_up = false; return; }
  if (!begin_build(di, live)) { if (!bld.on) backoff(30000); return; }
  if (idx[di].flags & F_UPFAIL) idx[di].flags &= ~F_UPFAIL;   // a forced retry
}

void uploadNow() {
  force_up = true; backoff_until = 0; backoff_ms = 0;
  for (int i = 0; i < nidx; i++) idx[i].flags &= ~F_UPFAIL;
  if (!MSWifi::connected()) set_up("Waiting for Wi-Fi to upload");
}
void newKey() {
  drv_key[0] = 0; drv_id[0] = 0; key_state = KEY_NONE; save_key();
  backoff_until = 0; backoff_ms = 0;
  set_up(MSWifi::connected() ? "Asking MeshSonar for a new driver key" : "New driver key when Wi-Fi is up");
}
void uploadStatus(UploadStatus& o) {
  o.pending = o.synced = 0;
  for (int i = 0; i < nidx; i++) { o.synced += idx[i].synced; if (idx[i].pings > idx[i].synced) o.pending += idx[i].pings - idx[i].synced; }
  o.last = up_last; o.key = key_state;
  static char pre[8]; snprintf(pre, sizeof(pre), "%.6s", drv_key); o.key_prefix = pre;
  o.busy = job_busy();
}

// ------------------------------------------------------------------ begin / loop
static void snap_refresh();            // export copy of the drive list (below)
static uint32_t snap_ms = 0;
static bool snap_ready = false;
static void load_last() {
  if (!alloc_ws()) return;
  idx_load();
  // a drive left running by a restart becomes a stopped drive with its pings intact (counts rebuilt from the file)
  bool fixed = false;
  for (int i = 0; i < nidx; i++) {
    if (!(idx[i].flags & F_RUNNING)) continue;
    uint32_t np = 0, nh = 0;
    uint32_t last = load_drive(idx[i].id, &np, &nh);
#ifdef MS_TDECK_UI
    if (np == 0 && n_marks) idx[i].flags |= F_ENDSENT;   // only marks: kept here, nothing to send
    if (np == 0 && !n_marks) { remove_drive(i); i--; fixed = true; continue; }
#else
    if (np == 0) { remove_drive(i); i--; fixed = true; continue; }   // nothing was pinged: keep no empty drive
#endif
    if (idx[i].start < CLOCK_MIN) idx[i].start = cur_hdr->start;
    idx[i].pings = np; idx[i].heard = nh; idx[i].end = last ? last : idx[i].start; idx[i].dist_m = s_dist;
    if (idx[i].synced > np) idx[i].synced = np;
    idx[i].flags = (idx[i].flags & ~F_RUNNING) | F_ENDED;
    EndRec r = { R_END, { 0, 0, 0 }, idx[i].end };
    append(idx[i].id, &r, sizeof(r));
    fixed = true;
    Serial.printf("DRIVE %08lx was running at restart: saved as stopped (%lu pings)\n", (unsigned long)idx[i].id, (unsigned long)np);
  }
  if (fixed) idx_save();
  if (nidx > 0) {
    Idx& e = idx[nidx - 1];
    cur_id = e.id;
    load_drive(e.id, nullptr, nullptr);
    if (e.dist_m) s_dist = e.dist_m;
    s_end = e.end;
  }
  prune(0);
}

void begin(UITask* t) {
  T = t;
  load_prefs();
  MSUplink::addRawListener(on_raw);
  inited = alloc_ws();
  if (!inited) Serial.println("DRIVE out of PSRAM: drive off");
}

void loop(uint32_t now_ms) {
  if (!inited) return;
  if (!loaded) { loaded = true; load_last(); }
  drive_loop(now_ms);
  up_loop(now_ms);
  if (now_ms - snap_ms >= 1000 || !snap_ready) { snap_ms = now_ms; snap_refresh(); }   // the web export's copy of the drive list
}

// ------------------------------------------------------------------ export (MSWeb /drives, runs in the web task)
// The web task never touches the working set or the index: it reads a copy of the drive list and the home zone that
// loop() refreshes every second under snap_mux, and the drive file itself (SPIFFS serialises file access).
static portMUX_TYPE snap_mux = portMUX_INITIALIZER_UNLOCKED;
static ExportDrive* snap = nullptr; static ExportDrive* snap_tmp = nullptr; static int snap_n = 0;
static uint16_t snap_home_r = 0; static int32_t snap_home_la = 0, snap_home_lo = 0;

static void snap_refresh() {
  if (!snap) snap = (ExportDrive*) ps_alloc(sizeof(ExportDrive) * MAX_DRIVES);
  if (!snap_tmp) snap_tmp = (ExportDrive*) ps_alloc(sizeof(ExportDrive) * MAX_DRIVES);
  if (!snap || !snap_tmp || !idx) return;
  int n = 0;
  for (int i = nidx - 1; i >= 0 && n < MAX_DRIVES; i--) {   // newest first
    const Idx& e = idx[i];
    ExportDrive& d = snap_tmp[n++];
    memset(&d, 0, sizeof(d));
    d.id = e.id; d.start = e.start; d.end = (e.flags & F_RUNNING) ? 0 : e.end; d.pings = e.pings; d.bytes = e.bytes;
    d.heard_pct = e.pings ? (uint8_t)((e.heard * 100 + e.pings / 2) / e.pings) : 0;
    d.running = (e.flags & F_RUNNING) != 0;
    memcpy(d.label, e.label, sizeof(d.label)); d.label[sizeof(d.label) - 1] = 0;
  }
  portENTER_CRITICAL(&snap_mux);
  memcpy(snap, snap_tmp, sizeof(ExportDrive) * n); snap_n = n;
  snap_home_r = S.home_radius_m; snap_home_la = S.home_lat_e6; snap_home_lo = S.home_lon_e6;
  portEXIT_CRITICAL(&snap_mux);
  snap_ready = true;
}

int exportList(ExportDrive* out, int max) {
  if (!snap || !out || max <= 0) return 0;
  portENTER_CRITICAL(&snap_mux);
  int n = snap_n < max ? snap_n : max;
  memcpy(out, snap, sizeof(ExportDrive) * n);
  portEXIT_CRITICAL(&snap_mux);
  return n;
}

struct NameC { uint8_t key[8]; uint8_t n; char name[32]; int32_t la, lo; };
struct ExpCur {
  File f; uint32_t off, end_off;
  uint16_t home_r; int32_t hla, hlo; uint32_t skipped_home;
  NameC names[48]; int nn;
  EchoRec er[MAX_ECHO];
};

// a repeater's contact name and advertised position by its key prefix (cached per export; contacts are read-only here)
static void exp_name(ExpCur* c, const uint8_t* key, int n, char* name, size_t nsz, int32_t& la, int32_t& lo) {
  name[0] = 0; la = lo = 0;
  if (n <= 0) return;
  if (n > 8) n = 8;
  for (int i = 0; i < c->nn; i++)
    if (c->names[i].n == n && memcmp(c->names[i].key, key, n) == 0) { strncpy(name, c->names[i].name, nsz - 1); name[nsz - 1] = 0; la = c->names[i].la; lo = c->names[i].lo; return; }
  ContactsIterator it = the_mesh.startContactsIterator();
  ContactInfo ci;
  while (it.hasNext(&the_mesh, ci)) {
    if (ci.type != ADV_TYPE_REPEATER || memcmp(ci.id.pub_key, key, n) != 0) continue;
    strncpy(name, ci.name, nsz - 1); name[nsz - 1] = 0;
    la = ci.gps_lat; lo = ci.gps_lon;
    break;
  }
  if (c->nn < 48) {
    NameC& e = c->names[c->nn++];
    memset(&e, 0, sizeof(e)); memcpy(e.key, key, n); e.n = n; strncpy(e.name, name, sizeof(e.name) - 1); e.la = la; e.lo = lo;
  }
}

void* exportOpen(uint32_t id, MSDriveExport::DriveMeta* meta) {
  ExportDrive d = {}; bool found = false;
  uint16_t hr; int32_t hla, hlo;
  portENTER_CRITICAL(&snap_mux);
  for (int i = 0; snap && i < snap_n; i++) if (snap[i].id == id) { d = snap[i]; found = true; break; }
  hr = snap_home_r; hla = snap_home_la; hlo = snap_home_lo;
  portEXIT_CRITICAL(&snap_mux);
  if (!found) return nullptr;
  void* mem = heap_caps_calloc(1, sizeof(ExpCur), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!mem) return nullptr;
  ExpCur* c = new (mem) ExpCur();
  char p[24]; file_path(p, id);
  c->f = SPIFFS.open(p, FILE_READ);
  HdrRec h;
  if (!c->f || c->f.read((uint8_t*)&h, sizeof(h)) != sizeof(h) || h.magic != HDR_MAGIC) { exportClose(c); return nullptr; }
  c->off = sizeof(HdrRec); c->end_off = c->f.size();   // a running drive: what is on SPIFFS now
  c->home_r = hr; c->hla = hla; c->hlo = hlo;
  if (meta) {
    memset(meta, 0, sizeof(*meta));
    meta->id = id; meta->start = h.start >= CLOCK_MIN ? h.start : d.start; meta->end = d.end;
    memcpy(meta->label, h.label, sizeof(meta->label)); meta->label[sizeof(meta->label) - 1] = 0;
    memcpy(meta->node, h.node, sizeof(meta->node)); meta->node[sizeof(meta->node) - 1] = 0;
  }
  return c;
}

bool exportNext(void* cur, MSDriveExport::Ping& o) {
  ExpCur* c = (ExpCur*) cur;
  if (!c) return false;
  for (;;) {
    if (c->off >= c->end_off) return false;
    int t = c->f.peek();
    if (t < 0) return false;
    if (t == R_PING) {
      PingRec r;
      if (c->off + sizeof(r) > c->end_off || c->f.read((uint8_t*)&r, sizeof(r)) != sizeof(r) || r.n_echo > MAX_ECHO) return false;
      size_t en = sizeof(EchoRec) * r.n_echo;
      if (c->f.read((uint8_t*)c->er, en) != en) return false;
      NeighRec nb; bool has_nb = r.flags & PF_NEIGH;
      if (has_nb && c->f.read((uint8_t*)&nb, sizeof(nb)) != sizeof(nb)) return false;
      c->off += sizeof(r) + en + (has_nb ? sizeof(NeighRec) : 0);
      if (MSDriveExport::inHomeZone(c->home_r, c->hla, c->hlo, r.lat_e6, r.lon_e6)) { c->skipped_home++; continue; }   // never exported
      memset(&o, 0, sizeof(o));
      o.ts = r.ts; o.lat_e6 = r.lat_e6; o.lon_e6 = r.lon_e6; o.n = r.n_echo; o.manual = (r.flags & PF_MANUAL) != 0;
      for (int k = 0; k < r.n_echo; k++) {
        const EchoRec& e = c->er[k];
        int hs = (e.meta & 3) + 1;
        MSDriveExport::Echo& x = o.e[k];
        hex(x.rep, e.rep, hs);
        exp_name(c, e.rep, hs, x.name, sizeof(x.name), x.rlat_e6, x.rlon_e6);
        x.snr4 = e.snr4; x.rssi = (e.rssi != RSSI_NONE && e.rssi <= 0) ? e.rssi : MSDriveExport::RSSI_NONE; x.hops = e.meta >> 2;
      }
      if (has_nb) {
        o.has_nb = true; hex(o.nb_rep, nb.prefix, 8); o.nb_in4 = nb.snr_in4; o.nb_out4 = nb.snr_out4;
        exp_name(c, nb.prefix, 8, o.nb_name, sizeof(o.nb_name), o.nb_lat_e6, o.nb_lon_e6);
      }
      if (r.flags & PF_HASH) hex(o.hash, r.hash, 8);
      return true;
    } else if (t == R_TRAIL) {
#ifdef MS_TDECK_UI
      TrailRec r;
      if (c->f.read((uint8_t*)&r, sizeof(r)) != sizeof(r)) return false;
      c->off += sizeof(r);
      if (r.pad[0] && !MSDriveExport::inHomeZone(c->home_r, c->hla, c->hlo, r.lat_e6, r.lon_e6)) {
        memset(&o, 0, sizeof(o)); o.ts = r.ts; o.lat_e6 = r.lat_e6; o.lon_e6 = r.lon_e6; o.mark = r.pad[0]; return true;
      }
#else
      c->off += sizeof(TrailRec); c->f.seek(c->off);
#endif
    }
    else if (t == R_END) { c->off += sizeof(EndRec); c->f.seek(c->off); }
    else return false;   // a record cut off by a restart, or damage: what came before is exported
  }
}

uint32_t exportSkippedHome(void* cur) { return cur ? ((ExpCur*)cur)->skipped_home : 0; }

void exportClose(void* cur) {
  ExpCur* c = (ExpCur*) cur;
  if (!c) return;
  if (c->f) c->f.close();
  c->~ExpCur();
  heap_caps_free(c);
}

// ------------------------------------------------------------------ console
void console(const char* arg) {
  char a[64] = ""; if (arg) strncpy(a, arg, sizeof(a) - 1);
  char* rest = strchr(a, ' '); if (rest) { *rest++ = 0; while (*rest == ' ') rest++; }
  if (!a[0] || strcmp(a, "status") == 0) {
    Stats s; stats(s); UploadStatus u; uploadStatus(u);
    Serial.printf("DRIVE state=%s id=%08lx status=\"%s\"\n", st == IDLE ? "idle" : st == RUNNING ? "running" : "paused", (unsigned long)cur_id, status_txt);
    Serial.printf("DRIVE settings interval=%us dist=%um listen=%us upload_live=%d every=%umin twoway=%d home=%um smart=%d\n", S.interval_s, S.min_distance_m, S.listen_s, S.upload_live, S.upload_every_min, S.two_way, S.home_radius_m, S.smart);
    Serial.printf("DRIVE stats pings=%lu heard=%lu (%u%%) skipped=%lu dist=%lum dur=%lus points=%d repeaters=%d", (unsigned long)s.pings, (unsigned long)s.heard,
                  s.heard_pct, (unsigned long)s.skipped, (unsigned long)s.distance_m, (unsigned long)s.duration_s, npts, s.repeaters);
    if (s.has_snr) Serial.printf(" best_snr=%.2f median_snr=%.2f", s.best_snr4 / 4.0, s.median_snr4 / 4.0);
    Serial.println();
    { Live l; live(l); char m[20] = "";
      if (l.tw_state == 1) snprintf(m, sizeof(m), "%.6s", l.tw_hex);
      Serial.printf("DRIVE live fix=%d fix_old=%d home_zone=%d smart_cells=%d twoway=%s %s in=%.2f out=%.2f age=%lus\n", l.gps_fix, l.fix_old, l.in_home, MSMapNet::cellCount(),
                    l.tw_state == 1 ? "answered" : l.tw_state == 2 ? "no-answer" : "none", m, l.tw_in4 / 4.0, l.tw_out4 / 4.0, (unsigned long)l.tw_age_s); }
    for (int i = 0; i < nreps && i < 10; i++) { Repeater r; repeaterAt(i, r); Serial.printf("DRIVE  repeater %s x%u best %.2f dB\n", r.hex, r.count, r.best_snr4 / 4.0); }
    static const char* KS[] = { "none", "requesting", "ok", "refused" };
    Serial.printf("DRIVE upload pending=%lu synced=%lu key=%s %s last=\"%s\" busy=%d ch=%d\n", (unsigned long)u.pending, (unsigned long)u.synced,
                  KS[u.key], u.key_prefix, u.last, u.busy, ch_idx);
  } else if (strcmp(a, "start") == 0) {
    bool ok = start(rest && *rest ? rest : nullptr);
    Serial.printf("%s drive start: %s\n", ok ? "OK" : "ERR", status_txt);
  } else if (strcmp(a, "pause") == 0 || strcmp(a, "resume") == 0) {
    bool ok = setPaused(a[0] == 'p');
    Serial.printf("%s %s: %s\n", ok ? "OK" : "ERR", a, status_txt);
  } else if (strcmp(a, "stop") == 0) {
    stop(); Serial.printf("OK drive stop: %s\n", status_txt);
  } else if (strcmp(a, "now") == 0) {
    bool ok = pingNow(); Serial.printf("%s drive now: %s\n", ok ? "OK" : "ERR", status_txt);
  } else if (strcmp(a, "list") == 0) {
    Serial.printf("DRIVES %d, %lu KB\n", nidx, (unsigned long)(files_total() / 1024));
    for (int i = 0; i < driveCount(); i++) {
      DriveInfo d; driveAt(i, d); char t[24]; iso(t, d.start);
      const Idx& e = idx[nidx - 1 - i];
      Serial.printf("DRIVE %08lx %s pings=%lu heard=%u%% skipped=%lu synced=%lu/%lu%s%s%s %s\n", (unsigned long)d.id, t, (unsigned long)d.pings, d.heard_pct, (unsigned long)d.skipped,
                    (unsigned long)e.synced, (unsigned long)e.pings, d.synced ? " uploaded" : "", d.running ? " running" : "",
                    (e.flags & F_UPFAIL) ? " refused" : "", d.label);
    }
  } else if (strcmp(a, "export") == 0) {   // drive export <id|last> csv|gpx|kml [max pings]: what /drives would send (default 20 pings)
    char ids[16] = "", fmt[8] = "csv"; int maxp = 20;
    if (!rest || sscanf(rest, "%15s %7s %d", ids, fmt, &maxp) < 1) { Serial.println("ERR drive export <id|last> csv|gpx|kml [max]"); return; }
    snap_refresh();
    uint32_t id = strcmp(ids, "last") == 0 ? (nidx ? idx[nidx - 1].id : 0) : (uint32_t)strtoul(ids, nullptr, 16);
    MSDriveExport::DriveMeta m; void* c = exportOpen(id, &m);
    if (!c) { Serial.printf("ERR drive export: no drive %08lx\n", (unsigned long)id); return; }
    char* b = (char*) ps_alloc(6144);
    if (!b) { exportClose(c); Serial.println("ERR drive export: no memory"); return; }
    int f = !strcmp(fmt, "gpx") ? 1 : !strcmp(fmt, "kml") ? 2 : 0;
    int n = f == 1 ? MSDriveExport::gpxHeader(b, 6144, m) : f == 2 ? MSDriveExport::kmlHeader(b, 6144, m) : MSDriveExport::csvHeader(b, 6144);
    if (n > 0) Serial.print(b);
    MSDriveExport::Ping* pg = (MSDriveExport::Ping*) ps_alloc(sizeof(MSDriveExport::Ping));
    int np = 0;
    while (pg && np < maxp && exportNext(c, *pg)) {
      n = f == 1 ? MSDriveExport::gpxPoint(b, 6144, *pg) : f == 2 ? MSDriveExport::kmlPlacemark(b, 6144, *pg) : MSDriveExport::csvRows(b, 6144, *pg);
      if (n > 0) Serial.print(b);
      np++;
    }
    if (f && (n = f == 1 ? MSDriveExport::gpxFooter(b, 6144) : MSDriveExport::kmlFooter(b, 6144)) > 0) Serial.print(b);
    Serial.printf("OK drive export %08lx %s pings=%d home_zone_left_out=%lu\n", (unsigned long)id, fmt, np, (unsigned long)exportSkippedHome(c));
    if (pg) heap_caps_free(pg);
    heap_caps_free(b); exportClose(c);
  } else if (strcmp(a, "upload") == 0) {
    uploadNow(); Serial.printf("OK drive upload: %s\n", up_last);
  } else if (strcmp(a, "key") == 0) {
    if (rest && strcmp(rest, "new") == 0) { newKey(); Serial.printf("OK drive key new: %s\n", up_last); }
    else {
      static const char* KS[] = { "none", "requesting", "ok", "refused" };
      Serial.printf("DRIVE key=%s prefix=%.6s%s driver=%s\n", KS[key_state], drv_key, drv_key[0] ? "..." : "", drv_id[0] ? drv_id : "-");
    }
  } else if (strcmp(a, "set") == 0 && rest) {   // drive set interval|dist|listen|live|every N
    char k[16] = ""; int v = 0;
    if (sscanf(rest, "%15s %d", k, &v) == 2) {
      Settings s = S;
      if (!strcmp(k, "interval")) s.interval_s = v; else if (!strcmp(k, "dist")) s.min_distance_m = v; else if (!strcmp(k, "listen")) s.listen_s = v;
      else if (!strcmp(k, "live")) s.upload_live = v != 0; else if (!strcmp(k, "every")) s.upload_every_min = v;
      else if (!strcmp(k, "twoway")) s.two_way = v != 0;
      else if (!strcmp(k, "smart")) s.smart = v != 0;
      else if (!strcmp(k, "home")) {   // drive set home <radius m>: home point = the GPS position now (0 = off)
        int32_t la, lo;
        if (v > 0 && get_fix(la, lo)) { s.home_radius_m = v; s.home_lat_e6 = la; s.home_lon_e6 = lo; }
        else s.home_radius_m = 0;
      }
      setSettings(s);
    }
    Serial.printf("OK drive settings interval=%us dist=%um listen=%us upload_live=%d every=%umin twoway=%d home=%um smart=%d\n", S.interval_s, S.min_distance_m, S.listen_s, S.upload_live, S.upload_every_min, S.two_way, S.home_radius_m, S.smart);
  } else {
    Serial.println("ERR drive start [label]|stop|now|status|list|upload|key [new]|set interval|dist|listen|live|every|twoway|home|smart N|export <id|last> csv|gpx|kml [max]");
  }
}

}  // namespace MSDrive
