// Pure drive export writers and drive rules: see MSDriveExport.h.
#include "MSDriveExport.h"
#include <math.h>
#include <string.h>
#include <stdio.h>
#include <time.h>

namespace MSDriveExport {

// ------------------------------------------------------------------ bounded writer
namespace {
struct W {
  char* p; size_t cap, len; bool over;
  W(char* o, size_t n) : p(o), cap(n), len(0), over(n == 0) { if (n) p[0] = 0; }
  void c(char ch) { if (over) return; if (len + 1 >= cap) { over = true; return; } p[len++] = ch; p[len] = 0; }
  void s(const char* t) { while (*t && !over) c(*t++); }
  void u(uint32_t v) { char b[12]; int i = 0; do { b[i++] = (char)('0' + v % 10); v /= 10; } while (v); while (i) c(b[--i]); }
  void i(int32_t v) { if (v < 0) { c('-'); u((uint32_t)(-(int64_t)v)); } else u((uint32_t)v); }
  void frac(uint32_t v, int digits) { char b[8]; for (int k = digits - 1; k >= 0; k--) { b[k] = (char)('0' + v % 10); v /= 10; } for (int k = 0; k < digits; k++) c(b[k]); }
  void e6(int32_t v) {   // degrees x 1e6 -> "-83.000123"
    int64_t a = v; if (a < 0) { c('-'); a = -a; }
    u((uint32_t)(a / 1000000)); c('.'); frac((uint32_t)(a % 1000000), 6);
  }
  void snr(int8_t s4) {  // SNR x4 -> "-7.25"
    int a = s4 * 25; if (a < 0) { c('-'); a = -a; }
    u((uint32_t)(a / 100)); c('.'); frac((uint32_t)(a % 100), 2);
  }
  void x(const char* t) {   // XML text / attribute
    for (; *t && !over; t++) {
      unsigned char ch = (unsigned char)*t;
      if (ch == '&') s("&amp;"); else if (ch == '<') s("&lt;"); else if (ch == '>') s("&gt;");
      else if (ch == '"') s("&quot;"); else if (ch == '\'') s("&apos;");
      else if (ch < 0x20 && ch != '\t') c(' ');
      else c((char)ch);
    }
  }
  void q(const char* t) {   // CSV field: quoted when it holds a comma, quote or line break
    bool need = false;
    for (const char* k = t; *k; k++) if (*k == ',' || *k == '"' || *k == '\n' || *k == '\r') { need = true; break; }
    if (!need) { s(t); return; }
    c('"');
    for (; *t && !over; t++) { if (*t == '"') c('"'); c(*t == '\n' || *t == '\r' ? ' ' : *t); }
    c('"');
  }
  int done() { return over ? -1 : (int)len; }
};
}  // namespace

// ------------------------------------------------------------------ helpers
double distM(double la1, double lo1, double la2, double lo2) {
  const double r = 6371000.0, k = M_PI / 180.0;
  double dla = (la2 - la1) * k, dlo = (lo2 - lo1) * k;
  double a = sin(dla / 2) * sin(dla / 2) + cos(la1 * k) * cos(la2 * k) * sin(dlo / 2) * sin(dlo / 2);
  return 2 * r * atan2(sqrt(a), sqrt(1 - a));
}
double distME6(int32_t la1, int32_t lo1, int32_t la2, int32_t lo2) { return distM(la1 / 1e6, lo1 / 1e6, la2 / 1e6, lo2 / 1e6); }

bool inHomeZone(uint16_t r, int32_t hla, int32_t hlo, int32_t lat, int32_t lon) {
  return r && (hla || hlo) && distME6(hla, hlo, lat, lon) < r;
}

int8_t bestSnr4(const Ping& p) {
  int8_t b = SNR_NONE;
  for (int k = 0; k < p.n && k < MAX_ECHO; k++) if (p.e[k].snr4 > b) b = p.e[k].snr4;
  return b;
}
Band band(const Ping& p) {
  if (p.n <= 0) return B_NONE;
  int8_t b = bestSnr4(p);
  return b >= 20 ? B_GREEN : b >= -20 ? B_YELLOW : B_RED;   // +5 dB, -5 dB (the Drive sheet's "Coverage now" grades)
}

void isoTime(char out[24], uint32_t t) {
  time_t tt = (time_t)t; struct tm g; gmtime_r(&tt, &g);
  snprintf(out, 24, "%04d-%02d-%02dT%02d:%02d:%02dZ", g.tm_year + 1900, g.tm_mon + 1, g.tm_mday, g.tm_hour, g.tm_min, g.tm_sec);
}
void fileName(char* out, size_t n, const DriveMeta& m, const char* ext) {
  time_t tt = (time_t)m.start; struct tm g; gmtime_r(&tt, &g);
  snprintf(out, n, "drive-%04d%02d%02d-%02d%02d-%08lx.%s", g.tm_year + 1900, g.tm_mon + 1, g.tm_mday, g.tm_hour, g.tm_min, (unsigned long)m.id, ext);
}

// ------------------------------------------------------------------ CSV (MeshMapper import layout)
int csvHeader(char* out, size_t n) {
  W w(out, n);
  w.s("Time,Latitude,Longitude,Status,Repeater,Name,SNR,RSSI,RemoteSNR,Packet,Accuracy,RptLat,RptLon\r\n");
  return w.done();
}
static void csv_pos(W& w, int32_t la, int32_t lo) { if (la || lo) { w.e6(la); w.c(','); w.e6(lo); } else w.c(','); }
int csvRows(char* out, size_t n, const Ping& p) {
#ifdef MS_TDECK_UI
  if (p.mark) { if (n) out[0] = 0; return 0; }   // the CSV layout has pings only
#endif
  W w(out, n);
  char t[24]; isoTime(t, p.ts);
  auto lead = [&](int status) { w.s(t); w.c(','); w.e6(p.lat_e6); w.c(','); w.e6(p.lon_e6); w.c(','); w.i(status); w.c(','); };
  for (int k = 0; k < p.n && k < MAX_ECHO; k++) {   // 5: a repeater repeated the ping and we heard the repeat
    const Echo& e = p.e[k];
    lead(5); w.s(e.rep); w.c(','); w.q(e.name); w.c(','); w.snr(e.snr4); w.c(',');
    if (e.rssi != RSSI_NONE) w.i(e.rssi);
    w.s(",,"); w.s(p.hash); w.s(",,"); csv_pos(w, e.rlat_e6, e.rlon_e6); w.s("\r\n");
  }
  if (p.n <= 0) { lead(0); w.s(",,,,,"); w.s(p.hash); w.s(",,,\r\n"); }   // 0: nothing repeated the ping
  if (p.has_nb) {   // 6: the two-way check (zero-hop discover) answered: our SNR of it, and its SNR of us
    lead(6); w.s(p.nb_rep); w.c(','); w.q(p.nb_name); w.c(','); w.snr(p.nb_in4); w.s(",,"); w.snr(p.nb_out4); w.c(',');
    w.s(p.hash); w.s(",,"); csv_pos(w, p.nb_lat_e6, p.nb_lon_e6); w.s("\r\n");
  }
  return w.done();
}

// ------------------------------------------------------------------ GPX (a track of the pings)
static void title(W& w, const DriveMeta& m) {
  if (m.label[0]) { w.x(m.label); return; }
  char t[24]; isoTime(t, m.start); w.s("Drive "); w.s(t);
}
int gpxHeader(char* out, size_t n, const DriveMeta& m) {
  W w(out, n);
  char t[24]; isoTime(t, m.start);
  w.s("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<gpx version=\"1.1\" creator=\"MeshSonar Firmware\" "
      "xmlns=\"http://www.topografix.com/GPX/1/1\" xmlns:ms=\"https://meshsonar.com/xmlns/drive/1\">\n<metadata><name>");
  title(w, m); w.s("</name><time>"); w.s(t); w.s("</time></metadata>\n<trk><name>"); title(w, m);
  w.s("</name>");
  if (m.node[0]) { w.s("<src>"); w.x(m.node); w.s("</src>"); }
  w.s("<trkseg>\n");
  return w.done();
}
int gpxPoint(char* out, size_t n, const Ping& p) {
  W w(out, n);
  char t[24]; isoTime(t, p.ts);
#ifdef MS_TDECK_UI
  if (p.mark) {
    w.s("<trkpt lat=\""); w.e6(p.lat_e6); w.s("\" lon=\""); w.e6(p.lon_e6); w.s("\"><time>"); w.s(t); w.s("</time><name>Mark "); w.i(p.mark); w.s("</name></trkpt>\n");
    return w.done();
  }
#endif
  w.s("<trkpt lat=\""); w.e6(p.lat_e6); w.s("\" lon=\""); w.e6(p.lon_e6); w.s("\"><time>"); w.s(t); w.s("</time>");
  w.s("<extensions><ms:heard>"); w.i(p.n); w.s("</ms:heard>");
  if (p.n > 0) {
    w.s("<ms:snr>"); w.snr(bestSnr4(p)); w.s("</ms:snr><ms:repeaters>");
    for (int k = 0; k < p.n && k < MAX_ECHO; k++) { if (k) w.c(' '); w.s(p.e[k].rep); }
    w.s("</ms:repeaters>");
  }
  if (p.has_nb) {
    w.s("<ms:twoway repeater=\""); w.s(p.nb_rep); w.s("\" in=\""); w.snr(p.nb_in4); w.s("\" out=\""); w.snr(p.nb_out4); w.s("\"/>");
  }
  if (p.manual) w.s("<ms:manual>1</ms:manual>");
  w.s("</extensions></trkpt>\n");
  return w.done();
}
int gpxFooter(char* out, size_t n) { W w(out, n); w.s("</trkseg></trk>\n</gpx>\n"); return w.done(); }

// ------------------------------------------------------------------ KML (placemarks coloured by best SNR)
// KML colours are aabbggrr
static const char* const STYLE_ID[] = { "none", "red", "yellow", "green" };
static const char* const STYLE_COL[] = { "ff9e9e9e", "ff3c3cff", "ff00d7ff", "ff50c84b" };
int kmlHeader(char* out, size_t n, const DriveMeta& m) {
  W w(out, n);
  w.s("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<kml xmlns=\"http://www.opengis.net/kml/2.2\"><Document><name>");
  title(w, m);
  w.s("</name><description>Pings colored by the best SNR of the repeats heard: green +5 dB or better, yellow -5 to +5 dB, "
      "red below -5 dB, grey heard nothing.</description>\n");
  for (int k = 0; k < 4; k++) {
    w.s("<Style id=\""); w.s(STYLE_ID[k]); w.s("\"><IconStyle><color>"); w.s(STYLE_COL[k]);
    w.s("</color><scale>0.7</scale><Icon><href>http://maps.google.com/mapfiles/kml/shapes/shaded_dot.png</href></Icon></IconStyle></Style>\n");
  }
  return w.done();
}
int kmlPlacemark(char* out, size_t n, const Ping& p) {
  W w(out, n);
  char t[24]; isoTime(t, p.ts);
#ifdef MS_TDECK_UI
  if (p.mark) {
    w.s("<Placemark><name>Mark "); w.i(p.mark); w.s("</name><TimeStamp><when>"); w.s(t); w.s("</when></TimeStamp><Point><coordinates>");
    w.e6(p.lon_e6); w.c(','); w.e6(p.lat_e6); w.s("</coordinates></Point></Placemark>\n");
    return w.done();
  }
#endif
  Band b = band(p);
  w.s("<Placemark><name>"); w.s(t + 11); w.s("</name><TimeStamp><when>"); w.s(t); w.s("</when></TimeStamp><styleUrl>#");
  w.s(STYLE_ID[b]); w.s("</styleUrl><description>");
  if (p.n > 0) {
    w.s("Heard by "); w.i(p.n); w.s(", best SNR "); w.snr(bestSnr4(p)); w.s(" dB:");
    for (int k = 0; k < p.n && k < MAX_ECHO; k++) {
      w.c(' '); w.x(p.e[k].name[0] ? p.e[k].name : p.e[k].rep); w.s(" ("); w.snr(p.e[k].snr4); w.s(")");
      if (k + 1 < p.n) w.c(',');
    }
  } else w.s("Heard nothing");
  if (p.has_nb) {
    w.s(". Two-way: "); w.x(p.nb_name[0] ? p.nb_name : p.nb_rep); w.s(" in "); w.snr(p.nb_in4); w.s(" / out "); w.snr(p.nb_out4); w.s(" dB");
  }
  w.s("</description><Point><coordinates>"); w.e6(p.lon_e6); w.c(','); w.e6(p.lat_e6); w.s("</coordinates></Point></Placemark>\n");
  return w.done();
}
int kmlFooter(char* out, size_t n) { W w(out, n); w.s("</Document></kml>\n"); return w.done(); }

// ------------------------------------------------------------------ Smart pinging
double h3EdgeKm(int res) {
  static const double E[16] = { 1281.256, 483.057, 182.513, 68.979, 26.072, 9.854, 3.725, 1.406, 0.531, 0.201, 0.0759,
                                0.0287, 0.0108, 0.00410, 0.00155, 0.000584 };
  return res >= 0 && res < 16 ? E[res] : E[8];
}
int cellAt(const CovCell* c, int n, int res, double lat, double lon) {
  if (!c || n <= 0) return -1;
  double lim = h3EdgeKm(res) * 1000.0;
  // a cheap box test first: a degree of latitude is ~111 km, of longitude 111 km x cos(lat)
  double dlat = lim / 111000.0, dlon = lim / (111000.0 * (cos(lat * M_PI / 180.0) > 0.01 ? cos(lat * M_PI / 180.0) : 0.01));
  int best = -1; double bd = 1e18;
  for (int i = 0; i < n; i++) {
    if (fabs(c[i].lat - lat) > dlat || fabs(c[i].lon - lon) > dlon) continue;
    double d = distM(lat, lon, c[i].lat, c[i].lon);
    if (d < bd) { bd = d; best = i; }
  }
  return best >= 0 && bd <= lim ? best : -1;
}
bool cellCovered(const CovCell& c) { return c.pings > 0 && c.heard_pct >= 50; }
bool cellRecent(const CovCell& c, uint32_t now, uint32_t days) {
  return c.heard_pct > 0 && c.last && (c.last >= now || now - c.last <= days * 86400UL);
}

}  // namespace MSDriveExport
