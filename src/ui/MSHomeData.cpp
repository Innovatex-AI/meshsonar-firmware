#include "MSHomeData.h"
#include "MSPlaceNames.h"
#include <helpers/SensorManager.h>
#include <helpers/sensors/LPPDataHelpers.h>
#include <MeshCore.h>
#include <target.h>
#include <SPIFFS.h>
#include "../board/MSFsWriter.h"
#include <esp_heap_caps.h>
#include <math.h>

namespace MSSensorLog {

static const char* PATH = "/mssens.bin";
static const uint32_t MAGIC = 0x3148534D;   // "MSH1"
static SensorManager* S = nullptr;
static mesh::MainBoard* B = nullptr;
static Sample* ring = nullptr; static int head = 0, n = 0;
static uint32_t s_seq = 0, next_ms = 0, file_recs = 0;

static void push(const Sample& s) {
  ring[head] = s; head = (head + 1) % CAP; if (n < CAP) n++;
  s_seq++;
}

int count() { return n; }
const Sample* at(int i) { if (!ring || i < 0 || i >= n) return nullptr; return &ring[(head - n + i + CAP) % CAP]; }
uint32_t seq() { return s_seq; }

// Writes go through the flash writer task (MSFs), not the main loop: a SPIFFS append here stalled the screen, touch
// and the mesh for up to 680 ms every 5 minutes (profiled on Andy's V4, 2026-12-05).
static void rewrite() {
  size_t bytes = 4 + (size_t)n * sizeof(Sample);
  uint8_t* buf = (uint8_t*) heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!buf) return;
  memcpy(buf, &MAGIC, 4);
  for (int i = 0; i < n; i++) memcpy(buf + 4 + (size_t)i * sizeof(Sample), at(i), sizeof(Sample));
  if (MSFs::replace(PATH, buf, bytes)) file_recs = n;
  heap_caps_free(buf);   // MSFs copied it
}

static void append(const Sample& s) {
  if (file_recs == 0 || file_recs >= (uint32_t)CAP * 2) { rewrite(); return; }   // new file, or compact to the newest 24 h
  if (MSFs::append(PATH, &s, sizeof(s))) file_recs++;
}

void begin(SensorManager* sensors, mesh::MainBoard* board) {
  S = sensors; B = board;
  if (!ring) ring = (Sample*) heap_caps_calloc(CAP, sizeof(Sample), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!ring) return;
  File f = SPIFFS.open(PATH, FILE_READ);
  if (f) {
    uint32_t m = 0;
    if (f.read((uint8_t*)&m, 4) == 4 && m == MAGIC) {
      Sample s;
      while (f.read((uint8_t*)&s, sizeof(s)) == sizeof(s)) { push(s); file_recs++; }
    }
    f.close();
  }
  next_ms = millis() + 20000;
}

void sampleNow() {
  if (!ring) return;
  Sample s = {};
  s.ts = rtc_clock.getCurrentTime();
  s.batt_mv = B ? B->getBattMilliVolts() : 0;
  if (S) {
    CayenneLPP lpp(160);
    if (S->querySensors(0xFF, lpp)) {
      LPPReader rd(lpp.getBuffer(), lpp.getSize());
      uint8_t ch, type;
      while (rd.readHeader(ch, type)) {
        float v = 0;
        if (type == LPP_TEMPERATURE) { rd.readTemperature(v); if (!(s.flags & F_TEMP)) { s.temp10 = (int16_t)lroundf(v * 10); s.flags |= F_TEMP; } }
        else if (type == LPP_BAROMETRIC_PRESSURE) { rd.readPressure(v); if (!(s.flags & F_PRESS) && v > 0) { s.press10 = (uint16_t)lroundf(v * 10); s.flags |= F_PRESS; } }
        else rd.skipData(type);
      }
    }
  }
  if (!(s.flags & F_TEMP)) {   // no temperature sensor: the ESP32-S3's own die temperature, marked as such
    float t = temperatureRead();
    if (!isnan(t) && t > -40 && t < 125) { s.temp10 = (int16_t)lroundf(t * 10); s.flags |= F_TEMP | F_TEMP_CHIP; }
  }
  push(s);
  append(s);
}

void loop() {
  if (!ring) return;
  uint32_t now = millis();
  if ((int32_t)(now - next_ms) < 0) return;
  next_ms = now + PERIOD_MS;
  sampleNow();
}

}  // namespace MSSensorLog

namespace MSPlaces {

int count() { return MS_PLACES_COUNT; }
const int16_t* lats() { return MS_PLACE_LAT; }
const int16_t* lons() { return MS_PLACE_LON; }
const char* name(int i, char* out, size_t n) { return MSPlaceNames::get(i, out, n); }

bool nearest(double lat, double lon, const char** name, const char** state, float* km) {
  if (MS_PLACES_COUNT == 0) return false;
  double coslat = cos(lat * M_PI / 180.0);
  double best = 1e18; int bi = -1;
  for (int i = 0; i < MS_PLACES_COUNT; i++) {   // equirectangular distance: exact enough at city scale
    double dy = MS_PLACE_LAT[i] / 100.0 - lat;
    double dx = (MS_PLACE_LON[i] / 100.0 - lon) * coslat;
    double d = dx * dx + dy * dy;
    if (d < best) { best = d; bi = i; }
  }
  if (bi < 0) return false;
  static char nm[48];   // the packed name, unpacked: valid until the next call (screen task only)
  if (name) *name = MSPlaceNames::get(bi, nm, sizeof(nm));
  if (state) *state = MS_PLACE_STATE[MS_PLACE_ST[bi]];
  if (km) *km = (float)(sqrt(best) * 111.2);
  return true;
}

}  // namespace MSPlaces
