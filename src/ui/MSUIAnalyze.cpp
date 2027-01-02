// MeshSonar Firmware (GPL-3.0). T-Deck: the Analyze tab. One line of controls (views, source, time) over the map or a page of
// figures, from what this radio heard (MSHeard, MSDrive, the message store) and, with Wi-Fi, from MeshSonar's region data.
#include "MSBig.h"
#include "MSKit.h"
#include "MSUIAnalyze.h"
#include "MSUIFocus.h"
#include "MSHeard.h"
#include "MSUplink.h"
#include "MSMapNet.h"
#include "MSNetStats.h"
#include "MSWifi.h"
#include "MSDrive.h"
#include "MSCmd.h"
#include "MSRfTools.h"
#include "MSHomeData.h"
#include "MSUnits.h"
#include <Packet.h>
#include <esp_heap_caps.h>
#include <math.h>
#include <algorithm>

namespace MSUI {
using MSHeard::Win;
static const char* const VN[AV_COUNT] = { "Coverage", "Repeaters", "Links", "Traffic", "Radio", "My messages", "IDs" };
static const char* const WN[3] = { "Hour", "Day", "Week" };
static const int TOP = 30;
static int view = AV_COVERAGE, win = MSHeard::W_DAY; static bool site = false, links_map = true;
static lv_obj_t *page, *chips, *b_src, *b_win, *body, *pill, *lines;
static bool fit = false;   // the links were just chosen: the map shows all of them
static uint32_t drawn_ms = 0, drawn_seq = 0; static bool stale = true;
static uint32_t rtc() { return rtc_clock.getCurrentTime(); }

// ------------------------------------------------------------------ nodes known here: contacts, then MeshSonar's repeaters
struct Nd { uint8_t k[6]; uint8_t kn, type, src; int32_t lat, lon; char name[24]; };   // src 1 contact, 2 MeshSonar, 3 both
static Nd* N = nullptr; static int nn = 0; static uint32_t nn_ms = 0;
static const int MAX_N = 700;
static void nodes_index(bool now = false) {
  if (!N) N = (Nd*) heap_caps_malloc(MAX_N * sizeof(Nd), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!N || (nn_ms && !now && millis() - nn_ms < 30000)) return;
  nn = 0; nn_ms = millis() | 1;
  ContactsIterator it = the_mesh.startContactsIterator(); ContactInfo c;
  while (nn < MAX_N && it.hasNext(&the_mesh, c)) {
    Nd& n = N[nn++]; memcpy(n.k, c.id.pub_key, 6); n.kn = 6; n.type = c.type; n.src = 1; n.lat = c.gps_lat; n.lon = c.gps_lon; utf8_copy(n.name, c.name, sizeof(n.name));
  }
  int nc = nn; const MSMapNet::Rpt* r = MSMapNet::rpts();
  for (int i = 0; r && i < MSMapNet::rptCount() && nn < MAX_N; i++) {
    bool dup = false; for (int j = 0; j < nc && !dup; j++) if (memcmp(N[j].k, r[i].key, 4) == 0) { N[j].src = 3; if (!N[j].lat && !N[j].lon) { N[j].lat = r[i].lat_e6; N[j].lon = r[i].lon_e6; } dup = true; }
    if (dup) continue;
    Nd& n = N[nn++]; memset(&n, 0, sizeof(n)); memcpy(n.k, r[i].key, 4); n.kn = 4; n.type = ADV_TYPE_REPEATER; n.src = 2; n.lat = r[i].lat_e6; n.lon = r[i].lon_e6; utf8_copy(n.name, r[i].name, sizeof(n.name));
  }
}
// the repeater with this ID; hits = how many known here have it (a place or a name is only given for one)
static const Nd* nd_by(const uint8_t* h, int sz, int* hits) {
  const Nd* f = nullptr; int k = 0;
  for (int i = 0; i < nn; i++) if ((N[i].type == ADV_TYPE_REPEATER || N[i].type == ADV_TYPE_ROOM) && memcmp(N[i].k, h, sz) == 0) { if (!f) f = &N[i]; k++; }
  if (hits) *hits = k; return f;
}
static void id_hex(const uint8_t* h, int sz, char* o) { *o = 0; for (int i = 0; i < sz; i++) sprintf(o + i * 2, "%02X", h[i]); }
static void id_name(const uint8_t* h, int sz, char* o, size_t n) {
  int k; const Nd* d = nd_by(h, sz, &k); char x[8]; id_hex(h, sz, x);
  if (k == 1 && d->name[0]) snprintf(o, n, "%s", d->name); else if (k > 1) snprintf(o, n, "%s (%d share this ID)", x, k); else snprintf(o, n, "%s", x);
}
static double km_between(double a, double b, double c, double d) { double y = (c - a) * 111.2, x = (d - b) * 111.2 * cos(a * M_PI / 180); return sqrt(x * x + y * y); }
static uint32_t snr_color(int snr4) { return snr4 >= 20 ? C_GOOD : snr4 >= -20 ? C_BEACON : C_DANGER; }

// ------------------------------------------------------------------ parts
static int BW() { return DW - 20; }
static lv_obj_t* text(const char* t, uint32_t c = NONE) {
  lv_obj_t* l = label(body, &ms_font_11, c == NONE ? C_MUTED : c, t); lv_obj_set_width(l, BW()); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP); lv_obj_set_style_margin_left(l, 10, 0); return l;
}
static void num(char* o, size_t n, uint32_t v) { if (v >= 1000000) snprintf(o, n, "%.1f M", v / 1e6); else if (v >= 10000) snprintf(o, n, "%.1f k", v / 1000.0); else snprintf(o, n, "%lu", (unsigned long)v); }
// stats in one line: name and value pairs
struct St { const char* name; char v[20]; };
static void stats_line(const St* s, int n) {
  lv_obj_t* r = box(body, DW, LV_SIZE_CONTENT, NONE); lv_obj_set_style_pad_hor(r, 10, 0); lv_obj_set_style_pad_top(r, 6, 0);
  flex(r, LV_FLEX_FLOW_ROW, 6); int w = (BW() - 6 * (n - 1)) / n;
  for (int i = 0; i < n; i++) lv_label_set_text(kit_stat(r, w, s[i].name), s[i].v);
}
// a bar chart: thin bars of one color, the newest brighter, its highest value and the two ends named
static void chart(const char* title, const uint32_t* v, int n, const char* left, const char* right, int h = 46, const char* peak = nullptr, int lowest = 0) {
  lv_obj_t* c = box(body, DW, h + 36, NONE);
  int l11 = lv_font_get_line_height(&ms_font_11);
  lv_obj_t* t = label(c, &ms_font_11, C_TEXT, title); lv_obj_set_pos(t, 10, 4);
  uint32_t mx = 1; for (int i = 0; i < n; i++) if (v[i] > mx) mx = v[i];
  char b[40]; if (!peak) { char k[16]; num(k, sizeof(k), mx); snprintf(b, sizeof(b), "Most %s", k); peak = b; }
  lv_obj_t* p = label(c, &ms_font_11, C_MUTED, peak); lv_obj_align(p, LV_ALIGN_TOP_RIGHT, -10, 4);
  int y = 6 + l11, step = BW() / n, x0 = 10 + (BW() - step * n) / 2, bw = LV_MAX(2, LV_MIN(step - 2, 18));
  lv_obj_t* base = box(c, BW(), 1, C_OUTLINE_V); lv_obj_set_pos(base, 10, y + h);
  for (int i = 0; i < n; i++) {
    if (!v[i]) continue;
    int bh = LV_MAX(2, (int)((int64_t)LV_MAX(0, (int64_t)v[i] - lowest) * h / LV_MAX(1, (int64_t)mx - lowest)));
    lv_obj_t* o = box(c, bw, bh, i == n - 1 ? C_ACCENT : C_CHART_BAR, LV_MIN(2, bw / 2)); lv_obj_set_pos(o, x0 + i * step + (step - bw) / 2, y + h - bh);
  }
  lv_obj_t* a = label(c, &ms_font_11, C_MUTED, left); lv_obj_set_pos(a, 10, y + h + 2);
  lv_obj_t* z = label(c, &ms_font_11, C_MUTED, right); lv_obj_align(z, LV_ALIGN_TOP_RIGHT, -10, y + h + 2);
  lv_obj_set_height(c, y + h + 4 + l11);
}
// one line of a share list: name, a thin bar, count
static void share_row(const char* name, uint32_t v, uint32_t of, uint32_t mx, const char* val = nullptr, uint32_t color = NONE) {
  int l = lv_font_get_line_height(&ms_font_11); lv_obj_t* r = box(body, DW, l + 5, NONE);
  lv_obj_t* a = label(r, &ms_font_11, C_TEXT, name); lv_obj_set_size(a, 104, l); lv_label_set_long_mode(a, LV_LABEL_LONG_DOT); lv_obj_align(a, LV_ALIGN_LEFT_MID, 10, 0);
  lv_obj_t* p = kit_progress(r, DW - 10 - 104 - 80 - 12, mx ? (int)((uint64_t)v * 100 / mx) : 0, color == NONE ? C_ACCENT : color); lv_obj_align(p, LV_ALIGN_LEFT_MID, 118, 0);
  char b[32]; if (!val) { char k[16]; num(k, sizeof(k), v); snprintf(b, sizeof(b), "%s · %u%%", k, of ? (unsigned)((uint64_t)v * 100 / of) : 0); val = b; }
  lv_obj_t* z = label(r, &ms_font_11, C_MUTED, val); lv_obj_align(z, LV_ALIGN_RIGHT_MID, -10, 0);
}
static void gap(int h) { box(body, DW, h, NONE); }

// ------------------------------------------------------------------ coverage
struct Near { int cells; const MSMapNet::Cell* cell; double cell_m; int pings, heard; int8_t best4; };
static void near_point(double la, double lo, Near& q) {
  memset(&q, 0, sizeof(q)); q.cell_m = 600; q.best4 = -128;
  const MSMapNet::Cell* c = MSMapNet::cells(); double ky = 111200, kx = 111200 * cos(la * M_PI / 180);
  for (int i = 0; c && i < MSMapNet::cellCount(); i++) { double y = (c[i].lat - la) * ky, x = (c[i].lon - lo) * kx, d = sqrt(x * x + y * y); if (d < q.cell_m) { q.cell_m = d; q.cell = &c[i]; } }
  for (int i = 0; i < MSDrive::pointCount(); i++) {
    MSDrive::Point p; if (!MSDrive::point(i, p) || !p.ping) continue;
    double y = (p.lat_e6 / 1e6 - la) * ky, x = (p.lon_e6 / 1e6 - lo) * kx; if (x * x + y * y > 250.0 * 250) continue;
    q.pings++; if (p.heard == 1) { q.heard++; if (p.best_snr4 > q.best4) q.best4 = p.best_snr4; }
  }
}
static void place_sheet(double la, double lo) {
  Near q; near_point(la, lo, q); nodes_index();
  char t[64], b[80];
  snprintf(t, sizeof(t), "%.4f, %.4f", la, lo);
  lv_obj_t* l = kit_sheet_open("This place", t, 150);
  if (q.cell) {
    char a[16] = ""; if (q.cell->last) fmt_age(a, sizeof(a), q.cell->last);
    snprintf(t, sizeof(t), "Pings %u · heard %u%% · SNR %d dB", q.cell->pings, q.cell->heard_pct, q.cell->snr);
    snprintf(b, sizeof(b), "MeshSonar%s%s%s", *a ? " · newest " : "", a, *a ? " ago" : ""); kit_row(l, MSI_MAP, q.cell->heard_pct >= 50 ? C_GOOD : C_BEACON, t, b, nullptr, nullptr);
  } else kit_row(l, MSI_MAP, C_MUTED, MSMapNet::cellCount() ? "Nobody has measured here yet" : "No MeshSonar coverage loaded", MSMapNet::cellCount() ? "A drive past this place fills the gap" : "Connect to Wi-Fi once to load your region", nullptr, nullptr);
  if (q.pings) { snprintf(t, sizeof(t), "%d pings · %d heard", q.pings, q.heard); if (q.heard) snprintf(b, sizeof(b), "Your drive, within 250 m · best SNR %+.1f dB", q.best4 / 4.0f); else snprintf(b, sizeof(b), "Your drive, within 250 m"); kit_row(l, MSI_CAR, q.heard * 2 >= q.pings ? C_GOOD : C_BEACON, t, b, nullptr, nullptr); }
  int used[3] = { -1, -1, -1 };
  for (int k = 0; k < 3; k++) {
    double best = 80; int bi = -1;
    for (int i = 0; i < nn; i++) { if (N[i].type != ADV_TYPE_REPEATER || (!N[i].lat && !N[i].lon) || i == used[0] || i == used[1]) continue; double d = km_between(la, lo, N[i].lat / 1e6, N[i].lon / 1e6); if (d < best) { best = d; bi = i; } }
    if (bi < 0) break; used[k] = bi; char d[16]; fmt_dist_m(d, sizeof(d), best * 1000);
    kit_row(l, MSI_TOWER, C_AREA_RADIO, N[bi].name, k == 0 ? "Nearest repeater" : "Repeater", d, [](lv_event_t* e) { int i = (int)(intptr_t)lv_event_get_user_data(e); kit_sheet_close(); if (i < nn) map_show_point(N[i].lat / 1e6, N[i].lon / 1e6, N[i].name); }, (void*)(intptr_t)bi);
  }
}
static void px_ll(double x, double y, double& la, double& lo) {   // map pixel to place: map_px is a straight line
  double x0, y0, x1, y1; map_px(0, 0, x0, y0); map_px(1, 1, x1, y1);
  double nx = (x - x0) / (x1 - x0), ny = (y - y0) / (y1 - y0); lo = nx * 360 - 180; la = atan(sinh(M_PI * (1 - 2 * ny))) * 180 / M_PI;
}
static void map_hold(lv_event_t*) {
  if (cur_page != P_ANALYZE || view != AV_COVERAGE) return;
  lv_indev_t* in = lv_indev_active(); if (!in) return;
  lv_point_t p; lv_indev_get_point(in, &p); lv_area_t a; lv_obj_get_coords(map_host(), &a);
  double la, lo; px_ll(p.x - a.x1, p.y - a.y1, la, lo); lv_indev_wait_release(in); place_sheet(la, lo);
}
static void coverage_pill(char* t, size_t n) {
  if (site) {
    int k = MSMapNet::cellCount(); if (!k) { snprintf(t, n, MSMapNet::overlayBusy() ? "Loading coverage" : MSWifi::connected() ? "No coverage here yet" : "Needs Wi-Fi once"); return; }
    uint32_t h = 0; const MSMapNet::Cell* c = MSMapNet::cells(); for (int i = 0; i < k; i++) h += c[i].heard_pct; char a[16]; fmt_age(a, sizeof(a), MSMapNet::overlayFetchedAt());
    snprintf(t, n, "%d places · %lu%% heard · %s ago", k, (unsigned long)(h / k), a);
  } else {
    MSDrive::Stats s; MSDrive::stats(s);
    if (s.pings) { char d[16]; MSUnits::trip(d, sizeof(d), s.distance_m); snprintf(t, n, SW < 280 ? "%lu pings · %u%% heard · %s" : "Last drive: %lu pings · %u%% heard · %s", (unsigned long)s.pings, s.heard_pct, d); }
    else snprintf(t, n, "No drive yet");
  }
}

// ------------------------------------------------------------------ repeaters
static void row_go(lv_event_t* e) {
  int i = (int)(intptr_t)lv_event_get_user_data(e); if (i < 0 || i >= nn) return;
  static int at; at = i; const Nd& n = N[i]; char s[48]; char k[13]; id_hex(n.k, n.kn, k); snprintf(s, sizeof(s), "%s · %s", type_name(n.type), k);
  bool con = the_mesh.lookupContactByPubKey(n.k, n.kn) != nullptr;
  KAct a[4]; int m = 0;
  if (con) { a[m++] = { 1, MSI_NODES, "Open", K_MAIN }; a[m++] = { 3, MSI_TRACE, "Trace", K_NORMAL }; a[m++] = { 4, MSI_ACTIVITY, "Link test", K_NORMAL }; }
  if (n.lat || n.lon) a[m++] = { 2, MSI_MAP, "On the map", con ? K_NORMAL : K_MAIN };
  if (!m) { toast(n.name, "Not in your contacts and no position shared", -1); return; }
  kit_sheet(n.name, s, a, m, [](int id) {
    if (at >= nn) return; const Nd& n = N[at]; ContactInfo* c = the_mesh.lookupContactByPubKey(n.k, n.kn);
    if (id == 2) map_show_point(n.lat / 1e6, n.lon / 1e6, n.name); else if (!c) return;
    else if (id == 1) open_contact(c->id.pub_key); else if (id == 3) trace_contact(c->id.pub_key); else linktest_open(c->id.pub_key);
  });
}
static void sig_bar(lv_obj_t* r, int pct, uint32_t c) { lv_obj_t* p = kit_progress(r, 58, pct, c); lv_obj_align(p, LV_ALIGN_BOTTOM_RIGHT, -8, -8); lv_obj_set_width(kit_row_sub(r), lv_obj_get_style_width(kit_row_sub(r), 0) - 66); }
static int snr_pct(int s4) { return LV_CLAMP(4, (s4 + 80) * 100 / 128, 100); }   // -20 dB .. +12 dB
static void v_repeaters() {
  char t[48], s[80], a[16], d[16]; double la, lo; bool pos = my_position(la, lo); uint32_t now = rtc();
  if (site) {
    const MSMapNet::Rpt* r = MSMapNet::rpts(); int n = MSMapNet::rptCount();
    if (!n) { kit_empty(body, "No region data yet", MSWifi::connected() ? "MeshSonar's repeaters load by themselves in a moment." : "Connect to Wi-Fi once. The list then stays on the radio.", MSWifi::connected() ? nullptr : "Wi-Fi", [](lv_event_t*) { showPage(P_WIFI); }); return; }
    static uint16_t* o = nullptr; if (!o) o = (uint16_t*) heap_caps_malloc(300 * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); if (!o) return;
    n = LV_MIN(n, 300); for (int i = 0; i < n; i++) o[i] = i;
    static const MSMapNet::Rpt* R_; static double la_, lo_; static bool pos_; R_ = r; la_ = la; lo_ = lo; pos_ = pos;
    std::sort(o, o + n, [](uint16_t x, uint16_t y) { if (pos_) return km_between(la_, lo_, R_[x].lat_e6 / 1e6, R_[x].lon_e6 / 1e6) < km_between(la_, lo_, R_[y].lat_e6 / 1e6, R_[y].lon_e6 / 1e6); return R_[x].heard > R_[y].heard; });
    fmt_age(a, sizeof(a), MSMapNet::overlayFetchedAt()); snprintf(s, sizeof(s), "%d repeaters, %s. Updated %s ago", MSMapNet::rptCount(), pos ? "nearest first" : "newest first", a); kit_caption(body, s);
    for (int i = 0; i < LV_MIN(n, 40) && !ui_mem_low(); i++) {
      const MSMapNet::Rpt& q = r[o[i]]; int k = -1; for (int j = 0; j < nn; j++) if (memcmp(N[j].k, q.key, 4) == 0) { k = j; break; }
      *d = 0; if (pos && (q.lat_e6 || q.lon_e6)) fmt_dist_m(d, sizeof(d), 1000 * km_between(la, lo, q.lat_e6 / 1e6, q.lon_e6 / 1e6));
      static const char* const ST[5] = { "Active", "Quiet", "New", "Not heard lately", "" }; fmt_age(a, sizeof(a), q.heard);
      snprintf(s, sizeof(s), "%s%s%s%s%s", ST[q.status > 4 ? 4 : q.status], q.status < 4 ? " · " : "", q.heard ? "heard " : "", q.heard ? a : "", q.heard ? " ago" : "");
      kit_row(body, MSI_TOWER, q.status == 0 ? C_GOOD : q.status == 2 ? C_ACCENT : C_MUTED, q.name, s, d, row_go, (void*)(intptr_t)k);
    }
    return;
  }
  struct It { int i; uint32_t c; }; static It* it = nullptr; if (!it) it = (It*) heap_caps_malloc(MSHeard::MAX_RPT * sizeof(It), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); if (!it) return;
  int n = 0; uint32_t tot = 0; for (int i = 0; i < MSHeard::rpts(); i++) { uint32_t c = MSHeard::rpt(i)->c.sum((Win)win, now); if (c) { it[n++] = { i, c }; tot += c; } }
  if (!n) { kit_empty(body, "No repeaters heard yet", win ? "They show up here as packets arrive." : "Nothing in the last hour. Try Day or Week.", "Discover", [](lv_event_t*) { open_discover(P_ANALYZE); }); return; }
  // one repeater heard with ids of two lengths is one row: the counts together, the row of the last one heard
  for (int i = 0; i < n; i++) {
    int hi, hj; const MSHeard::Rpt* ri = MSHeard::rpt(it[i].i); const Nd* d = nd_by(ri->h, ri->sz, &hi); if (hi != 1) continue;
    for (int j = i + 1; j < n; j++) {
      const MSHeard::Rpt* rj = MSHeard::rpt(it[j].i); if (rj->sz == ri->sz || nd_by(rj->h, rj->sz, &hj) != d || hj != 1) continue;
      it[i].c += it[j].c; if (rj->last > ri->last) { it[i].i = it[j].i; ri = rj; }
      it[j--] = it[--n];
    }
  }
  std::sort(it, it + n, [](const It& x, const It& y) { return x.c > y.c; });
  snprintf(s, sizeof(s), "%d heard directly, %lu packets, most first", n, (unsigned long)tot); kit_caption(body, s);
  for (int i = 0; i < LV_MIN(n, 40) && !ui_mem_low(); i++) {
    const MSHeard::Rpt& r = *MSHeard::rpt(it[i].i); int hits; const Nd* nd = nd_by(r.h, r.sz, &hits); id_name(r.h, r.sz, t, sizeof(t));
    *d = 0; if (pos && hits == 1 && (nd->lat || nd->lon)) fmt_dist_m(d, sizeof(d), 1000 * km_between(la, lo, nd->lat / 1e6, nd->lon / 1e6));
    fmt_age(a, sizeof(a), r.last); num(s, 16, it[i].c); char k[16]; strcpy(k, s);
    snprintf(s, sizeof(s), "%s packets · %s ago%s%s", k, a, *d ? " · " : "", d); char v[16]; snprintf(v, sizeof(v), "%+.1f dB", r.snr4 / 4.0f);
    sig_bar(kit_row(body, MSI_TOWER, snr_color(r.snr4), t, s, v, hits == 1 ? row_go : nullptr, (void*)(intptr_t)(hits == 1 ? nd - N : -1)), snr_pct(r.snr4), snr_color(r.snr4));
  }
}

// ------------------------------------------------------------------ links
struct Ln { float ax, ay, bx, by; uint8_t w; bool me; }; static Ln* L_ = nullptr; static int nl = 0;
static const int MAX_LN = 160;
struct LkIt { int i; uint32_t c; }; static LkIt* lk = nullptr; static int nlk = 0;
static void links_sort() {
  if (!lk) lk = (LkIt*) heap_caps_malloc(MSHeard::MAX_LINK * sizeof(LkIt), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  nlk = 0; if (!lk) return; uint32_t now = rtc();
  for (int i = 0; i < MSHeard::links(); i++) { uint32_t c = MSHeard::link(i)->c.sum((Win)win, now); if (c) lk[nlk++] = { i, c }; }
  std::sort(lk, lk + nlk, [](const LkIt& x, const LkIt& y) { return x.c > y.c; });
}
static void links_lines() {
  if (!L_) L_ = (Ln*) heap_caps_malloc(MAX_LN * sizeof(Ln), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  nl = 0; if (!L_) return; double la, lo; bool pos = my_position(la, lo);
  for (int i = 0; i < nlk && nl < MAX_LN; i++) {
    const MSHeard::Link& l = *MSHeard::link(lk[i].i); int ha, hb = 1; const Nd* a = nd_by(l.a, l.sz, &ha); const Nd* b = l.me ? nullptr : nd_by(l.b, l.sz, &hb);
    if (ha != 1 || hb != 1 || (!a->lat && !a->lon) || (l.me ? !pos : (!b->lat && !b->lon))) continue;
    double by = l.me ? la : b->lat / 1e6, bx = l.me ? lo : b->lon / 1e6; if (km_between(a->lat / 1e6, a->lon / 1e6, by, bx) > 300) continue;
    Ln& q = L_[nl++]; map_norm(a->lat / 1e6, a->lon / 1e6, q.ax, q.ay); map_norm(by, bx, q.bx, q.by); q.w = lk[i].c >= 50 ? 3 : lk[i].c >= 10 ? 2 : 1; q.me = l.me;
  }
}
static void lines_draw(lv_event_t* e) {
  if (cur_page != P_ANALYZE || view != AV_LINKS || !links_map) return;
  lv_layer_t* ly = lv_event_get_layer(e); lv_area_t a; lv_obj_get_coords(lines, &a);
  lv_draw_line_dsc_t d; lv_draw_line_dsc_init(&d); d.round_start = d.round_end = 1;
  for (int i = 0; i < nl; i++) {
    double x1, y1, x2, y2; map_px(L_[i].ax, L_[i].ay, x1, y1); map_px(L_[i].bx, L_[i].by, x2, y2);
    if (LV_MAX(x1, x2) < 0 || LV_MIN(x1, x2) > DW || LV_MAX(y1, y2) < 0 || LV_MIN(y1, y2) > SH) continue;
    if (fabs(x1) > 8000 || fabs(x2) > 8000 || fabs(y1) > 8000 || fabs(y2) > 8000) continue;
    d.p1.x = a.x1 + x1; d.p1.y = a.y1 + y1; d.p2.x = a.x1 + x2; d.p2.y = a.y1 + y2;
    d.color = C(C_BG); d.width = L_[i].w + 2; d.opa = LV_OPA_60; lv_draw_line(ly, &d);
    d.color = C(L_[i].me ? C_ACCENT : C_BEACON); d.width = L_[i].w; d.opa = LV_OPA_COVER; lv_draw_line(ly, &d);
  }
}
static void v_links() {
  char t[64], s[64], a[40], b[40], g[16];
  if (!nlk) { kit_empty(body, "No links seen yet", win ? "Each packet that passes two repeaters shows one." : "Nothing in the last hour. Try Day or Week."); return; }
  kit_row(body, MSI_MAP, C_ACCENT, "Show on the map", nullptr, nullptr, [](lv_event_t*) { links_map = true; stale = true; refresh_analyze(); });
  for (int i = 0; i < LV_MIN(nlk, 40) && !ui_mem_low(); i++) {
    const MSHeard::Link& l = *MSHeard::link(lk[i].i); id_name(l.a, l.sz, a, sizeof(a)); if (l.me) strcpy(b, "This radio"); else id_name(l.b, l.sz, b, sizeof(b));
    int ha, hb = 0; const Nd* na = nd_by(l.a, l.sz, &ha); const Nd* nb = l.me ? nullptr : nd_by(l.b, l.sz, &hb); *t = 0; double la, lo;
    if (ha == 1 && (na->lat || na->lon)) { if (l.me && my_position(la, lo)) fmt_dist_m(t, 16, 1000 * km_between(la, lo, na->lat / 1e6, na->lon / 1e6)); else if (hb == 1 && (nb->lat || nb->lon)) fmt_dist_m(t, 16, 1000 * km_between(nb->lat / 1e6, nb->lon / 1e6, na->lat / 1e6, na->lon / 1e6)); }
    fmt_age(g, sizeof(g), l.last); snprintf(s, sizeof(s), "hears %s", a); char v[24]; snprintf(v, sizeof(v), "%lu%s%s", (unsigned long)lk[i].c, *t ? " · " : "", t);
    kit_row(body, l.me ? MSI_ANTENNA : MSI_TOWER, l.me ? C_ACCENT : C_BEACON, b, s, v, ha == 1 ? row_go : nullptr, (void*)(intptr_t)(ha == 1 ? na - N : -1));
  }
}

// ------------------------------------------------------------------ traffic
static const char* const TY[16] = { "Request", "Response", "Text", "ACK", "Advert", "Channel", "Channel data", "Anon request", "Path", "Trace", "Multipart", "Control", "Type 12", "Type 13", "Type 14", "Raw" };
static void v_traffic() {
  char s[96], k[24]; static const char* const LF[3] = { "1 h ago", "24 h ago", "7 days ago" };
  if (site) {
    MSNetStats::requestOverview(win); const MSNetStats::Overview* o = MSNetStats::overview(win);
    if (!o || o->state != 3) {
      kit_empty(body, !o || o->state != 1 ? "No answer from MeshSonar" : MSWifi::connected() ? "Asking MeshSonar" : "Needs Wi-Fi", o && o->state == 1 && MSWifi::connected() ? "This takes a few seconds." : "The region's traffic is read from MeshSonar when Wi-Fi is on.", MSWifi::connected() ? nullptr : "Wi-Fi", [](lv_event_t*) { showPage(P_WIFI); });
      return;
    }
    char a[16]; fmt_age(a, sizeof(a), o->at); snprintf(s, sizeof(s), "%s, from MeshSonar %s ago", MSNetStats::data().name, a); kit_caption(body, s);
    St q[4]; q[0].name = "Packets"; num(q[0].v, 20, o->packets); q[1].name = "Nodes"; num(q[1].v, 20, o->nodes); q[2].name = "Mean SNR"; snprintf(q[2].v, 20, "%+.1f", o->snr); q[3].name = "Mean RSSI"; snprintf(q[3].v, 20, "%.0f", o->rssi); stats_line(q, 4);
    if (o->nper > 1) chart(win == 2 ? "Packets per day" : "Packets per hour", o->per, o->nper, LF[win], "Now");
    kit_caption(body, "Types"); uint32_t mx = 1, all = 0; for (int i = 0; i < o->ntype; i++) { all += o->type[i].n; if (o->type[i].n > mx) mx = o->type[i].n; }
    static const struct { const char *a, *b; } NM[] = { { "REQ", "Request" }, { "RESPONSE", "Response" }, { "ADVERT", "Advert" }, { "GRP_TXT", "Channel" }, { "CONTROL", "Control" }, { "TXT_MSG", "Text" }, { "ANON_REQ", "Anon request" }, { "PATH", "Path" }, { "TRACE", "Trace" }, { "GRP_DATA", "Channel data" }, { "ACK", "ACK" }, { "MULTIPART", "Multipart" } };
    for (int i = 0; i < o->ntype; i++) { const char* nm = o->type[i].name; for (auto& x : NM) if (!strcmp(x.a, nm)) nm = x.b; share_row(nm, o->type[i].n, all, mx); }
    chart("Repeaters passed (0 to 8 or more)", o->hops, 9, "0", "8+"); gap(8); return;
  }
  uint32_t now = rtc(); MSHeard::Sum m = MSHeard::sum((Win)win, now);
  if (!m.n) { kit_empty(body, "Nothing heard yet", win ? "Counting starts with the first packet." : "Nothing in the last hour. Try Day or Week."); return; }
  uint32_t secs = win == 0 ? 3600 : win == 1 ? 86400 : 604800; if (MSHeard::since() && now > MSHeard::since() && now - MSHeard::since() < secs) secs = LV_MAX(60u, now - MSHeard::since());
  St q[3]; q[0].name = "Packets heard"; num(q[0].v, 20, m.n); q[1].name = "Airtime used"; snprintf(q[1].v, 20, "%.1f%%", m.air_ms / 10.0 / secs); q[2].name = "Per hour"; snprintf(q[2].v, 20, "%.0f", m.n * 3600.0 / LV_MAX(secs, 3600u)); stats_line(q, 3);
  uint32_t b[28]; int n = MSHeard::bars((Win)win, now, b, 28); chart(win == 0 ? "Packets per 5 minutes" : win == 1 ? "Packets per hour" : "Packets per 6 hours", b, n, LF[win], "Now");
  kit_caption(body, "Types"); int o[16]; for (int i = 0; i < 16; i++) o[i] = i; std::sort(o, o + 16, [&](int x, int y) { return m.type[x] > m.type[y]; });
  for (int i = 0; i < 6 && m.type[o[i]]; i++) share_row(TY[o[i]], m.type[o[i]], m.n, m.type[o[0]]);
  chart("Repeaters passed (0 to 8 or more)", m.hops, 9, "0", "8+");
  uint32_t zs = m.sz[0] + m.sz[1] + m.sz[2];
  if (zs) { kit_caption(body, "ID size in paths"); uint32_t zx = LV_MAX(m.sz[0], LV_MAX(m.sz[1], m.sz[2])); for (int i = 0; i < 3; i++) { snprintf(k, sizeof(k), "%d byte%s", i + 1, i ? "s" : ""); share_row(k, m.sz[i], zs, zx); } }
  // who wrote most: from the messages kept here
  struct Tk { char n[24]; uint32_t c; }; static Tk* tk = nullptr; if (!tk) tk = (Tk*) heap_caps_malloc(64 * sizeof(Tk), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  int nt = 0; uint32_t from = now - (win == 0 ? 3600 : win == 1 ? 86400 : 604800), tm = 0;
  for (int i = T->messageCount() - 1; tk && i >= 0; i--) {
    const MSMessage* g = T->message(i); if (!g || (g->kind != MK_CH_IN && g->kind != MK_DM_IN) || g->ts < from) continue;
    const char* w = g->kind == MK_CH_IN ? g->sender : g->peer; if (!*w) continue; tm++; int j = 0; while (j < nt && strncmp(tk[j].n, w, 23)) j++;
    if (j == nt) { if (nt == 64) continue; utf8_copy(tk[nt].n, w, 24); tk[nt++].c = 0; } tk[j].c++;
  }
  if (nt) { std::sort(tk, tk + nt, [](const Tk& x, const Tk& y) { return x.c > y.c; }); kit_caption(body, "Most messages received from"); for (int i = 0; i < LV_MIN(nt, 5); i++) share_row(tk[i].n, tk[i].c, tm, tk[0].c); }
  gap(8);
}

// ------------------------------------------------------------------ this radio
static void v_radio() {
  static uint32_t asked = 0; if (millis() - asked > 15000) { asked = millis() | 1; MSCmd::stats(1); MSCmd::stats(2); }
  const MSCmd::Reply* r = MSCmd::lastRadio(); const MSCmd::Reply* p = MSCmd::lastPackets(); uint32_t up = LV_MAX(1u, (uint32_t)(millis() / 1000)); char s[64];
  St q[3]; int nf = MSRfTools::noiseNow();
  q[0].name = "Noise, dBm"; if (nf) snprintf(q[0].v, 20, "%d", nf); else strcpy(q[0].v, "-");
  q[1].name = "Battery"; if (on_usb()) strcpy(q[1].v, "On USB"); else snprintf(q[1].v, 20, "%d%%", batt_pct()); q[2].name = "Running"; if (up < 3600) snprintf(q[2].v, 20, "%lu min", (unsigned long)(up / 60)); else if (up < 172800) snprintf(q[2].v, 20, "%lu h %lu min", (unsigned long)(up / 3600), (unsigned long)(up % 3600 / 60)); else snprintf(q[2].v, 20, "%lu days", (unsigned long)(up / 86400)); stats_line(q, 3);
  auto set = [&](int i, const char* n, bool ok, uint32_t v) { q[i].name = n; if (ok) num(q[i].v, 20, v); else strcpy(q[i].v, "-"); };
  set(0, "Received", p, p ? p->pk_recv : 0); set(1, "Sent", p, p ? p->pk_sent : 0); set(2, "Errors", p, p ? p->pk_recv_err : 0); stats_line(q, 3);
  q[0].name = "Time sending"; q[1].name = "Time receiving"; if (r) { snprintf(q[0].v, 20, "%.2f%%", r->air_tx_s * 100.0 / up); snprintf(q[1].v, 20, "%.1f%%", r->air_rx_s * 100.0 / up); } else { strcpy(q[0].v, "-"); strcpy(q[1].v, "-"); }
  q[2].name = "Free memory"; snprintf(q[2].v, 20, "%u KB", (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024)); stats_line(q, 3);
  float af = T->prefs()->airtime_factor; if (af > 0) snprintf(s, sizeof(s), "Sends at most %.0f%% of the time (radio settings)", 100.0f / (1.0f + af)); else snprintf(s, sizeof(s), "No limit on sending time is set"); text(s);
  uint32_t v[60]; int n = 0, lo = 0, hi = -200; auto put = [&](int x, bool ok) { v[n++] = ok ? x + 200 : 0; if (ok) { lo = LV_MIN(lo, x); hi = LV_MAX(hi, x); } };
  if (win == 0) { int8_t m[60]; MSRfTools::noiseMinutes(m, 60); for (int i = 0; i < 60; i++) put(m[i], m[i] != MSRfTools::NO_SAMPLE); } else { MSRfTools::Hour h[24]; MSRfTools::noiseHours(h); for (int i = 0; i < 24; i++) put(h[i].avg, h[i].n); }
  if (hi > -200) { snprintf(s, sizeof(s), "%d to %d dBm", lo, hi); chart(win ? "Noise floor, last 24 hours" : "Noise floor, last hour", v, n, win ? "24 h ago" : "1 h ago", "Now", 40, s, lo + 200 - 6); }
  else text("The noise floor is measured once a minute.");
  int c = MSSensorLog::count();
  if (c > 1) {
    uint32_t sum[24] = { 0 }, k[24] = { 0 }, now = rtc(); int bl = 9999, bh = 0;
    for (int i = 0; i < c; i++) { const MSSensorLog::Sample* g = MSSensorLog::at(i); if (!g->batt_mv || g->ts > now || now - g->ts >= 86400) continue; int j = 23 - (now - g->ts) / 3600; sum[j] += g->batt_mv; k[j]++; }
    for (int i = 0; i < 24; i++) { v[i] = k[i] ? sum[i] / k[i] : 0; if (v[i]) { bl = LV_MIN(bl, (int)v[i]); bh = LV_MAX(bh, (int)v[i]); } }
    if (bh) { snprintf(s, sizeof(s), "%.2f to %.2f V", bl / 1000.0, bh / 1000.0); chart("Battery, last 24 hours", v, 24, "24 h ago", "Now", 40, s, bl - 100); }
  }
  gap(8);
}

// ------------------------------------------------------------------ my messages
static void msg_sheet(lv_event_t* e) {
  uint32_t id = (uint32_t)(uintptr_t)lv_event_get_user_data(e); const MSMessage* m = nullptr;
  for (int i = T->messageCount() - 1; i >= 0; i--) { const MSMessage* g = T->message(i); if (g && g->id == id) { m = g; break; } }
  if (!m) return; const MSPathCore::Rec* r = T->paths(id); char s[64], a[16]; fmt_age(a, sizeof(a), m->ts); snprintf(s, sizeof(s), "To %s, %s ago", m->peer, a);
  lv_obj_t* l = kit_sheet_open("Message", s, 180); lv_obj_t* t = label(l, &ms_font_13, C_TEXT, m->text); lv_obj_set_width(t, kit_sheet_w()); lv_label_set_long_mode(t, LV_LABEL_LONG_WRAP);
  if (r && r->n) paths_list(l, *r, true, kit_sheet_close);
  else { lv_obj_t* n = label(l, &ms_font_11, C_MUTED, m->status == MS_DELIVERED ? "Delivered. No repeats of it were heard here." : "No repeats of it were heard here."); lv_obj_set_width(n, kit_sheet_w()); lv_label_set_long_mode(n, LV_LABEL_LONG_WRAP); }
  static uint8_t kind, key[6]; static char peer[32]; kind = UITask::convKindOf(m->kind); memcpy(key, m->key, 6); strcpy(peer, m->peer);
  kit_btn(l, 120, MSI_CHATS, "Open chat", K_NORMAL, [](lv_event_t*) { kit_sheet_close(); open_thread(kind, key, peer); });
}
static void v_mine() {
  uint32_t now = rtc(), from = now - (win == 0 ? 3600 : win == 1 ? 86400 : 604800); int dm = 0, ok = 0, fail = 0, ch = 0, heard = 0; static uint32_t rtt[64]; int nr = 0;
  for (int i = T->messageCount() - 1; i >= 0; i--) {
    const MSMessage* m = T->message(i); if (!m || m->ts < from || (m->flags & MSF_DELETED)) continue;
    if (m->kind == MK_DM_OUT) { dm++; if (m->status == MS_DELIVERED) { ok++; if (nr < 64 && m->timeout_ms) rtt[nr++] = m->timeout_ms; } else if (m->status == MS_FAILED) fail++; }
    else if (m->kind == MK_CH_OUT) { ch++; if (m->status == MS_HEARD) heard++; }
  }
  if (!dm && !ch) { kit_empty(body, "No messages sent", win == 2 ? "What you send shows up here with its way and its answer." : "Nothing in this time. Try Week.", "New message", [](lv_event_t*) { showPage(P_NEWCHAT); }); return; }
  St q[3]; q[0].name = "Delivered"; if (dm) snprintf(q[0].v, 20, "%d of %d", ok, dm); else strcpy(q[0].v, "-"); q[1].name = "Repeated"; if (ch) snprintf(q[1].v, 20, "%d of %d", heard, ch); else strcpy(q[1].v, "-");
  q[2].name = "Typical answer"; if (nr) { std::sort(rtt, rtt + nr); snprintf(q[2].v, 20, "%.1f s", rtt[nr / 2] / 1000.0); } else strcpy(q[2].v, "-"); stats_line(q, 3); gap(4);
  int n = 0; char s[80], a[16];
  for (int i = T->messageCount() - 1; i >= 0 && n < 40; i--) {
    const MSMessage* m = T->message(i); if (!m || m->ts < from || (m->flags & MSF_DELETED) || (m->kind != MK_DM_OUT && m->kind != MK_CH_OUT)) continue;
    const MSPathCore::Rec* r = T->paths(m->id); const MSMsgX* x = T->msgX(m->id); uint32_t c; int np = r ? r->n : 0; n++;
    char st[40]; if (m->status == MS_DELIVERED) { snprintf(st, sizeof(st), "Delivered in %.1f s", m->timeout_ms / 1000.0); c = C_GOOD; } else if (m->status == MS_FAILED) { strcpy(st, "Not delivered"); c = C_DANGER; } else if (m->status == MS_HEARD) { if (x && x->nrep) snprintf(st, sizeof(st), "Repeated %d time%s", x->nrep, x->nrep != 1 ? "s" : ""); else strcpy(st, "Repeated"); c = C_GOOD; } else if (m->status == MS_SENDING) { strcpy(st, "Sending"); c = C_MUTED; } else { strcpy(st, m->kind == MK_CH_OUT ? "Sent, no repeat heard" : "Sent, no answer yet"); c = C_BEACON; }
    if (np) snprintf(s, sizeof(s), "%s · %d path%s · %s", st, np, np == 1 ? "" : "s", m->peer); else snprintf(s, sizeof(s), "%s · %s", st, m->peer);
    fmt_age(a, sizeof(a), m->ts); kit_row(body, m->status == MS_FAILED ? LV_SYMBOL_CLOSE : m->status >= MS_DELIVERED ? MSI_CHECK : MSI_SEND, c, m->text, s, a, msg_sheet, (void*)(uintptr_t)m->id);
  }
}

// ------------------------------------------------------------------ IDs: two repeaters with the same first bytes
static int id_sz = 1;
static void v_ids() {
  static uint16_t* o = nullptr; if (!o) o = (uint16_t*) heap_caps_malloc(MAX_N * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); if (!o) return;
  int n = 0; for (int i = 0; i < nn; i++) if (N[i].type == ADV_TYPE_REPEATER && (site ? N[i].src & 2 : N[i].src & 1)) o[n++] = i;
  if (!n) { kit_empty(body, "No repeaters known yet", site ? "MeshSonar's repeaters load over Wi-Fi." : "They arrive with their adverts."); return; }
  std::sort(o, o + n, [](uint16_t a, uint16_t b) { return memcmp(N[a].k, N[b].k, 4) < 0; });
  int sh[4] = { 0 }; for (int z = 1; z <= 3; z++) for (int i = 0; i < n; i++) if ((i && !memcmp(N[o[i]].k, N[o[i - 1]].k, z)) || (i + 1 < n && !memcmp(N[o[i]].k, N[o[i + 1]].k, z))) sh[z]++;
  char s[96], k[16]; snprintf(s, sizeof(s), "%d repeaters %s. An ID two of them share makes paths unclear.", n, site ? "in the region" : "known to this radio"); lv_obj_t* t = text(s); lv_obj_set_style_pad_top(t, 6, 0);
  for (int z = 1; z <= 3; z++) { snprintf(k, sizeof(k), "%d-byte ID", z); char v[24]; if (sh[z]) snprintf(v, sizeof(v), "%d shared", sh[z]); else strcpy(v, "None shared"); share_row(k, sh[z], n, n, v, z == id_sz ? NONE : C_CHART_BAR); }
  static const char* const ZN[3] = { "1 byte", "2 bytes", "3 bytes" }; lv_obj_t* c = kit_chips(body, DW, ZN, 3, id_sz - 1, [](int i) { id_sz = i + 1; stale = true; lv_async_call([](void*) { refresh_analyze(); }, nullptr); }); (void)c;
  id_hex(the_mesh.self_id.pub_key, id_sz, k); int mine = 0; for (int i = 0; i < n; i++) if (!memcmp(N[o[i]].k, the_mesh.self_id.pub_key, id_sz)) mine++;
  if (mine) snprintf(s, sizeof(s), "Shared with %d repeater%s", mine, mine == 1 ? "" : "s"); else strcpy(s, "No repeater has it"); kit_row(body, MSI_USER, mine ? C_BEACON : C_GOOD, "This radio's ID", s, k, nullptr);
  int g = 0; for (int i = 0; i < n && g < 30; ) {
    int j = i + 1; while (j < n && !memcmp(N[o[i]].k, N[o[j]].k, id_sz)) j++;
    if (j - i > 1) { id_hex(N[o[i]].k, id_sz, k); int p = 0; s[0] = 0; for (int q = i; q < j && p < 76; q++) p += snprintf(s + p, sizeof(s) - p, "%s%s", q > i ? ", " : "", N[o[q]].name); char v[16]; snprintf(v, sizeof(v), "%d repeaters", j - i); kit_row(body, MSI_ALERT, C_BEACON, k, s, v, row_go, (void*)(intptr_t)o[i]); g++; }
    i = j;
  }
  if (!g) { snprintf(s, sizeof(s), "Every repeater's %d-byte ID is its own.", id_sz); kit_row(body, MSI_CHECK, C_GOOD, "No clashes", s, nullptr, nullptr); }
}

// ------------------------------------------------------------------ the page
static bool on_the_map() { return view == AV_COVERAGE || (view == AV_LINKS && links_map); }
static bool has_site() { return view == AV_COVERAGE || view == AV_REPEATERS || view == AV_TRAFFIC || view == AV_IDS; }
static bool has_win() { return view != AV_IDS && view != AV_COVERAGE && !(site && view == AV_REPEATERS); }
static void pill_set(const char* t) {
  lbl_set(lv_obj_get_child(pill, 0), t); lv_obj_set_width(pill, LV_MIN((int)lv_text_get_width(t, strlen(t), &ms_font_11, 0) + 18, DW - 70));
}
static void fill() {
  stale = false; drawn_ms = millis(); drawn_seq = MSHeard::seq(); nodes_index();
  lv_obj_t* host = map_host(); bool m = on_the_map();
  if (host) { if (m) lv_obj_remove_flag(host, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(host, LV_OBJ_FLAG_HIDDEN); }
  if (m) { lv_obj_add_flag(body, LV_OBJ_FLAG_HIDDEN); lv_obj_remove_flag(pill, LV_OBJ_FLAG_HIDDEN); lv_obj_clean(body); }
  else { lv_obj_remove_flag(body, LV_OBJ_FLAG_HIDDEN); lv_obj_add_flag(pill, LV_OBJ_FLAG_HIDDEN); }
  kit_btn_text(b_src, site ? "MeshSonar" : "This radio"); kit_btn_text(b_win, WN[win]);
  auto show = [](lv_obj_t* o, bool on) { if (on) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN); };
  show(b_src, has_site()); show(b_win, has_win());
  int r = 4; if (has_win()) { lv_obj_align(b_win, LV_ALIGN_TOP_RIGHT, -r, 3); r += 50; } if (has_site()) { lv_obj_align(b_src, LV_ALIGN_TOP_RIGHT, -r, 3); r += 80; } lv_obj_set_width(chips, DW - r); lv_obj_update_layout(chips); kit_chips_set(chips, view);
  if (view == AV_LINKS) { links_sort(); if (m) { links_lines();
      if (fit && nl) { MS_BIG(float, fx, [MAX_LN * 2]); MS_BIG(float, fy, [MAX_LN * 2]); for (int i = 0; i < nl; i++) { fx[2 * i] = L_[i].ax; fy[2 * i] = L_[i].ay; fx[2 * i + 1] = L_[i].bx; fy[2 * i + 1] = L_[i].by; } map_view_keep(); map_fit(fx, fy, nl * 2, 5); }
      fit = false; char t[48]; if (nl) snprintf(t, sizeof(t), "%d of %d links drawn · List", nl, nlk); else snprintf(t, sizeof(t), nlk ? "%d links, no positions · List" : "No links seen yet", nlk); pill_set(t); map_redraw(); } }
  if (view == AV_COVERAGE) { char t[72]; coverage_pill(t, sizeof(t)); pill_set(t); }
  if (m) return;
  int y = lv_obj_get_scroll_y(body); lv_obj_clean(body);
  switch (view) { case AV_REPEATERS: v_repeaters(); break; case AV_LINKS: v_links(); break; case AV_TRAFFIC: v_traffic(); break; case AV_RADIO: v_radio(); break; case AV_MINE: v_mine(); break; case AV_IDS: v_ids(); break; }
  lv_obj_update_layout(body); lv_obj_scroll_to_y(body, LV_MIN(y, LV_MAX(0, (int)lv_obj_get_scroll_y(body) + (int)lv_obj_get_scroll_bottom(body))), LV_ANIM_OFF);
}
static void pick_view(int v) { fit = v != view; if (v != AV_LINKS) map_view_back(); view = v; stale = true; if (body) lv_obj_scroll_to_y(body, 0, LV_ANIM_OFF); lv_async_call([](void*) { if (cur_page == P_ANALYZE) refresh_analyze(); }, nullptr); }
void analyze_open(int v) { if (v >= 0 && v < AV_COUNT) { if (v != AV_LINKS) map_view_back(); view = v; if (chips) kit_chips_set(chips, v); stale = true; fit = true; if (body) lv_obj_scroll_to_y(body, 0, LV_ANIM_OFF); } showPage(P_ANALYZE); }

void build_analyze() {
  page = pages[P_ANALYZE] = make_page(false); lines = nullptr; stale = true;
  lv_obj_t* h = box(page, DW, TOP, C_SURF); lv_obj_set_style_border_side(h, LV_BORDER_SIDE_BOTTOM, 0); lv_obj_set_style_border_color(h, C(C_OUTLINE_V), 0); lv_obj_set_style_border_width(h, 1, 0);
  chips = kit_chips(h, DW - 134, VN, AV_COUNT, view, pick_view); lv_obj_set_pos(chips, 0, 0);
  b_src = kit_btn(h, 76, nullptr, "MeshSonar", K_NORMAL, [](lv_event_t*) { site = !site; if (site) { double la, lo; if (MSMapNet::overlayLastTry() == 0 && MSWifi::connected() && my_position(la, lo)) MSMapNet::fetchOverlays(la, lo); MSNetStats::refreshIfOlder(900); } pick_view(view); });
  b_win = kit_btn(h, 46, nullptr, "Week", K_NORMAL, [](lv_event_t*) { win = (win + 1) % 3; pick_view(view); });
  for (lv_obj_t* b : { b_src, b_win }) { lv_obj_set_height(b, 24); lv_obj_t* l = lv_obj_get_child(b, 0); lv_obj_set_style_text_font(l, &ms_font_11, 0); lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0); }
  body = scroll_list(page, DW, FH() - TOP); lv_obj_set_pos(body, 0, TOP); lv_obj_set_style_pad_row(body, 0, 0);
  pill = box(page, 200, 22, C_SURF, 11); lv_obj_set_pos(pill, 6, TOP + 5); pressable(pill); lv_obj_set_style_border_width(pill, 1, 0); lv_obj_set_style_border_color(pill, C(C_OUTLINE_V), 0);
  lv_obj_t* l = label(pill, &ms_font_11, C_TEXT, ""); lv_obj_center(l);
  lv_obj_add_event_cb(pill, [](lv_event_t*) {
    if (view == AV_LINKS) { links_map = false; pick_view(view); return; }
    double la, lo; px_ll(map_w() / 2, map_h() / 2, la, lo); place_sheet(la, lo);   // the ball: what the cross points at
  }, LV_EVENT_CLICKED, nullptr);
}
void refresh_analyze() {
  if (!page || !map_host()) return;
  lv_obj_t* host = map_host();
  if (lv_obj_get_parent(host) == page) {
    map_set_viewport(0, TOP, DW, lv_obj_get_style_height(page, 0) - TOP);
    if (!lines) {
      lines = box(host, DW, SH, NONE); lv_obj_remove_flag(lines, LV_OBJ_FLAG_CLICKABLE); lv_obj_move_to_index(lines, 1);
      lv_obj_add_event_cb(lines, lines_draw, LV_EVENT_DRAW_MAIN, nullptr); lv_obj_add_event_cb(lines, [](lv_event_t*) { lines = nullptr; }, LV_EVENT_DELETE, nullptr);
      lv_obj_add_event_cb(lv_obj_get_child(host, 0), map_hold, LV_EVENT_LONG_PRESSED, nullptr);
    }
  }
  lv_obj_set_height(body, lv_obj_get_style_height(page, 0) - TOP);
  bool wait = site && view == AV_TRAFFIC, top = lv_obj_get_scroll_y(body) < 8;
  if (wait) { static uint8_t was = 0; const MSNetStats::Overview* o = MSNetStats::overview(win); uint8_t st = o ? o->state : 0; if (st != was) { was = st; stale = true; } }
  if (stale || (!body_empty() ? false : !on_the_map()) || (millis() - drawn_ms > 15000 && top && !lv_indev_active() && !focus_on() && (on_the_map() || drawn_seq != MSHeard::seq() || view >= AV_RADIO))) fill();
}
bool body_empty() { return body && !lv_obj_get_child_count(body); }
void analyze_release() { if (cur_page == P_ANALYZE || !body) return; map_view_back(); fit = true; lv_obj_clean(body); stale = true; }
}
