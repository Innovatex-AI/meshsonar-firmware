// Drive export and drive rules as pure functions (no Arduino, no SPIFFS): CSV / GPX / KML rows of one ping, the home
// zone rule, and the coverage-cell lookup Smart pinging uses. MSDrive.cpp reads the drive file and fills a Ping;
// MSWeb.cpp streams what these functions write. Host unit tests: test/test_drive_export (pio test -e native).
//
// CSV: the column layout MeshMapper imports (as written by meshcore_cardputer's wardrive log; idea only, no code taken):
//   Time,Latitude,Longitude,Status,Repeater,Name,SNR,RSSI,RemoteSNR,Packet,Accuracy,RptLat,RptLon
// docs/FEATURES.md "0.4 Phase 4" has the exact meaning of every column.
#pragma once
#include <stdint.h>
#include <stddef.h>

namespace MSDriveExport {

static const int MAX_ECHO = 32;
static const int8_t RSSI_NONE = 127;
static const int8_t SNR_NONE = -128;

struct Echo {              // one repeater that repeated the ping
  char rep[7];             // first path hop, 1-3 bytes as lower-case hex
  char name[32];           // contact name of that repeater ("" = unknown)
  int32_t rlat_e6, rlon_e6;   // its advertised position (0, 0 = unknown)
  int8_t snr4;             // SNR x4 we heard the repeat at
  int8_t rssi;             // dBm, RSSI_NONE = unknown
  uint8_t hops;
};
struct Ping {
  uint32_t ts;             // UTC seconds
  int32_t lat_e6, lon_e6;
  int n;                   // echoes
  Echo e[MAX_ECHO];
  bool has_nb;             // two-way check answered
  char nb_rep[17];         // key prefix of the best repeater (8 bytes hex)
  char nb_name[32];
  int32_t nb_lat_e6, nb_lon_e6;
  int8_t nb_in4, nb_out4;  // our SNR of it, its SNR of us (x4)
  char hash[17];           // packet hash (8 bytes hex), "" = none
  bool manual;
#ifdef MS_TDECK_UI
  uint8_t mark;            // not a ping: mark number 1..255 dropped by the driver
#endif
};
struct DriveMeta {
  uint32_t id, start, end; // end 0 = running
  char label[40];
  char node[32];
};

// ---- small helpers
double distM(double la1, double lo1, double la2, double lo2);   // great-circle metres
double distME6(int32_t la1, int32_t lo1, int32_t la2, int32_t lo2);
// the drive's home zone: no pings sent there, none uploaded or exported from there (MSDrive in_home_zone)
bool inHomeZone(uint16_t radius_m, int32_t home_lat_e6, int32_t home_lon_e6, int32_t lat_e6, int32_t lon_e6);
int8_t bestSnr4(const Ping& p);   // SNR_NONE when nothing repeated it
enum Band { B_NONE = 0, B_RED, B_YELLOW, B_GREEN };   // grey = heard nothing; red < -5 dB; yellow -5..+5; green >= +5
Band band(const Ping& p);
void isoTime(char out[24], uint32_t t);   // 2026-12-03T14:05:09Z
void fileName(char* out, size_t n, const DriveMeta& m, const char* ext);   // drive-20261203-1405-1a2b3c4d.csv

// ---- writers: each returns the bytes written (out NUL-terminated), or -1 when it does not fit in n
int csvHeader(char* out, size_t n);
int csvRows(char* out, size_t n, const Ping& p);   // one row per echo, a status 0 row when nothing repeated it, a status 6 row for the two-way check
int gpxHeader(char* out, size_t n, const DriveMeta& m);
int gpxPoint(char* out, size_t n, const Ping& p);
int gpxFooter(char* out, size_t n);
int kmlHeader(char* out, size_t n, const DriveMeta& m);
int kmlPlacemark(char* out, size_t n, const Ping& p);
int kmlFooter(char* out, size_t n);

// ---- Smart pinging: MeshSonar coverage cells (MSMapNet::Cell has the same layout, checked in MSDrive.cpp)
struct CovCell { float lat, lon; uint16_t pings; uint8_t heard_pct; int8_t snr; uint32_t last; };   // last: newest ping, epoch seconds (0 = not known)
double h3EdgeKm(int res);  // average H3 hexagon edge (= centre to corner) at this resolution
// the cell the point lies in: the nearest centre, if no farther than one edge length (-1 = none)
int cellAt(const CovCell* c, int n, int res, double lat, double lon);
bool cellCovered(const CovCell& c);   // MeshSonar shows it as covered: heard on at least half its pings
bool cellRecent(const CovCell& c, uint32_t now, uint32_t days);   // a repeater heard a ping here in the last `days` days (the app's rule)

}  // namespace MSDriveExport
