// Map data over Wi-Fi: MeshSonar basemap tiles (rendered on the device from vector tiles) and the MeshSonar overlays
// (coverage cells and repeater locations of the region), from MeshSonar's public read API. No account, no secrets.
//
// One worker task does the HTTPS work; it is created only while there is work, closes its TLS session after 4 s idle
// and ends after 8 s idle. It waits while the MeshSonar uplink is (re)connecting, so two TLS handshakes never overlap.
// Endpoints (all public GETs):
//   https://api.meshsonar.com/basemap/t/na-20261108/{z}/{x}/{y}.bin     vector tile (MVT), z 11..14 used here
//   https://<region>.meshsonar.com/api/cmh/public-coverage?res=8         coverage cells (H3 res 8), gzip
//   https://<region>.meshsonar.com/api/cmh/region-repeaters              repeaters with positions, gzip
// The overlays are kept in PSRAM and in /msmapov.bin on SPIFFS, so they stay on the map with no network.
#pragma once
#include "../drive/MSDriveRules.h"
#include <Arduino.h>

namespace MSMapNet {
  // ---- basemap tiles
  bool requestTile(int z, int x, int y);   // queue (newest first); false if not queued (no Wi-Fi, known missing, queue busy)
  // a finished tile for the UI: result 1 = i4 holds the tile (call releaseTile after use), 0 = empty land, < 0 = failed
  bool takeTile(int& z, int& x, int& y, int& result, const uint8_t*& i4);
  void releaseTile();
  bool tileMissing(int z, int x, int y);   // fetched, empty or failed recently: do not ask again yet
  void markMissing(int z, int x, int y, uint32_t ms);
  int  tilesPending();
  uint32_t tilesFetched();
  uint32_t tileBytes();                    // downloaded so far (this boot)

  // ---- overlays
  struct Cell { float lat, lon; uint16_t pings; uint8_t heard_pct; int8_t snr; uint32_t last; };   // 16 bytes; last = newest ping (epoch, 0 = not known)
  struct Rpt { int32_t lat_e6, lon_e6; uint32_t heard; uint8_t key[4]; uint8_t status; uint8_t role; char name[22]; };   // 40 bytes
  enum { ST_ACTIVE = 0, ST_QUIET, ST_NEW, ST_STALE, ST_OTHER };

  void setRegion(const char* slug);        // MeshSonar region (site slug, e.g. "cmh"); saved
  const char* region();
  bool fetchOverlays(double focus_lat, double focus_lon);   // starts a fetch; cells farther than 80 km are dropped
  bool overlayBusy();
  bool overlayOk();                        // the last fetch worked
  const char* overlayState();              // plain-English status line
  uint32_t overlayFetchedAt();             // RTC time of the data shown (0 = none)
  uint32_t overlayLastTry();               // millis() of the last fetch start (0 = never)
  uint32_t overlayVersion();               // changes whenever the data changes
  int  cellCount(); const Cell* cells(); int cellRes();
  int  rptCount();  const Rpt* rpts();
  const MSDriveRules::Rules& driveRules(); // the region's driving rules (the defaults until they were fetched)
  bool loadCache();                        // from SPIFFS (done once automatically)
  void clearCache();                       // PSRAM and file

  // ---- diagnostics
  bool taskRunning();
  int  stackHighWater();                   // bytes of the worker stack never used (last run), -1 = never ran
  const char* lastError();
}
