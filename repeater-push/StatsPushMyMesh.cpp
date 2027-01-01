// The repeater side of stats push: what MeshCore's examples/simple_repeater knows, handed to StatsPush.
// Compiled into every repeater build; empty unless built with -D WITH_STATS_PUSH.
#include "MyMesh.h"

#ifdef WITH_STATS_PUSH
#include <helpers/SimpleMeshTables.h>
#include <stdio.h>
#include <string.h>
#if defined(WITH_MQTT_BRIDGE) && defined(ESP32)
  #include <WiFi.h>
#endif

static int8_t clamp8(float v) { return v > 127 ? 127 : v < -127 ? -127 : (int8_t)v; }

uint16_t MyMesh::spBattMv() { return board.getBattMilliVolts(); }

void MyMesh::spBasic(statspush::Basic& b) {
  float t = board.getMCUTemperature();
  b.temp_c = isnan(t) ? -128 : clamp8(t);
  b.reset_reason = (uint8_t)board.getResetReason();
  unsigned major = 0, minor = 0, patch = 0, build = 0;
  sscanf(FIRMWARE_VERSION, "v%u.%u.%u.%u", &major, &minor, &patch, &build);
  b.fw_major = major; b.fw_minor = minor; b.fw_patch = patch; b.fw_build = build;
  int noise = _radio->getNoiseFloor();
  b.noise_dbm = (noise < 0 && noise >= -127) ? noise : 0;
  b.tx_air_s = getTotalAirTime() / 1000;
  b.rx_air_s = getReceiveAirTime() / 1000;
  b.recv = radio_driver.getPacketsRecv();
  b.sent = radio_driver.getPacketsSent();
  b.rx_errors = (uint16_t)radio_driver.getPacketsRecvErrors();
  uint32_t q = _mgr->getOutboundCount(0xFFFFFFFF);
  b.queue = q > 255 ? 255 : q;
  b.board = board.getManufacturerName();
}

void MyMesh::spLink(statspush::Link& l) {
  l.rssi = clamp8(radio_driver.getLastRSSI());
  l.snr_x4 = clamp8(radio_driver.getLastSNR() * 4);
  l.sent_flood = getNumSentFlood();
  l.sent_direct = getNumSentDirect();
  l.recv_flood = getNumRecvFlood();
  l.recv_direct = getNumRecvDirect();
  l.direct_dups = ((SimpleMeshTables*)getTables())->getNumDirectDups();
  l.flood_dups = ((SimpleMeshTables*)getTables())->getNumFloodDups();
}

int MyMesh::spNeighbours(statspush::Neighbor* out, int max) {
  int n = 0;
#if MAX_NEIGHBOURS
  uint32_t now = getRTCClock()->getCurrentTime();
  for (int i = 0; i < MAX_NEIGHBOURS; i++) {
    const NeighbourInfo& nb = neighbours[i];
    if (nb.heard_timestamp == 0) continue;
    uint32_t age = now > nb.heard_timestamp ? (now - nb.heard_timestamp) / 600 : 0;
    statspush::Neighbor e;
    memcpy(e.prefix, nb.id.pub_key, 4);
    e.snr_x4 = nb.snr;
    e.age_10min = age > 254 ? 254 : age;
    // keep the list strongest first
    int at = n < max ? n : max - 1;
    if (n >= max && out[at].snr_x4 >= e.snr_x4) continue;
    while (at > 0 && out[at - 1].snr_x4 < e.snr_x4) { out[at] = out[at - 1]; at--; }
    out[at] = e;
    if (n < max) n++;
  }
#endif
  return n;
}

void MyMesh::spRadio(statspush::Radio& r) {
  r.freq_khz = (uint32_t)(_prefs.freq * 1000.0f + 0.5f);
  r.bw_100hz = (uint16_t)(_prefs.bw * 10.0f + 0.5f);
  r.sf = _prefs.sf;
  r.cr = _prefs.cr;
  r.tx_dbm = _prefs.tx_power_dbm;
  r.repeat = _prefs.disable_fwd ? 0 : 1;
  r.flood_max = _prefs.flood_max;
  r.flood_max_unscoped = _prefs.flood_max_unscoped;
  r.flood_max_advert = _prefs.flood_max_advert;
  r.advert_min_half = _prefs.advert_interval;
  r.flood_advert_h = _prefs.flood_advert_interval;
  r.path_hash_mode = _prefs.path_hash_mode;
  r.airtime_x10 = (uint8_t)(_prefs.airtime_factor * 10.0f + 0.5f);
}

void MyMesh::spRegions(char* out, int len) {
  int n = region_map.exportNamesTo(out, len - 1, REGION_DENY_FLOOD);
  out[n > 0 && n < len ? n : 0] = 0;
}

int MyMesh::spSensors(uint8_t* out, int max) {
  CayenneLPP lpp(max);
  sensors.querySensors(0xFF, lpp);
  // the position is not ours to publish: leave out GPS records (type 136)
  const uint8_t* b = lpp.getBuffer();
  int n = 0, i = 0, size = lpp.getSize();
  while (i + 2 <= size) {
    uint8_t type = b[i + 1];
    int len;
    switch (type) {
      case 0: case 1: case 102: case 104: case 120: case 142: len = 1; break;
      case 2: case 3: case 101: case 103: case 115: case 116: case 117: case 121: case 125: case 128: case 132: len = 2; break;
      case 135: len = 3; break;
      case 100: case 118: case 130: case 131: case 133: len = 4; break;
      case 113: case 134: len = 6; break;
      case 136: len = 9; break;
      default: return n;
    }
    if (i + 2 + len > size) break;
    if (type != 136 && n + 2 + len <= max) { memcpy(&out[n], &b[i], 2 + len); n += 2 + len; }
    i += 2 + len;
  }
  return n;
}

bool MyMesh::spGps(bool& present, bool& fix, uint8_t& sats) {
  LocationProvider* gps = sensors.getLocationProvider();
  if (!gps) return false;
  present = true;
  fix = gps->isValid();
  long s = gps->satellitesCount();
  sats = s < 0 ? 0 : s > 255 ? 255 : s;
  return true;
}

bool MyMesh::spMemory(uint16_t& heap_kb, uint16_t& fs_free_kb) {
#if defined(ESP32)
  heap_kb = ESP.getFreeHeap() / 1024;
  fs_free_kb = (SPIFFS.totalBytes() - SPIFFS.usedBytes()) / 1024;
  return true;
#else
  return false;
#endif
}

bool MyMesh::spWifi(int8_t& rssi, bool& connected) {
#if defined(WITH_MQTT_BRIDGE) && defined(ESP32)
  if (WiFi.status() != WL_CONNECTED) return false;
  rssi = clamp8(WiFi.RSSI());
  connected = bridge && bridge->connectedSlotCount() > 0;
  return true;
#else
  return false;
#endif
}

void MyMesh::spFlood(mesh::Packet* pkt) { sendFloodScoped(default_scope, pkt, 0, _prefs.path_hash_mode + 1); }
#endif
