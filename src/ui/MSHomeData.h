// Data behind the Home page: this radio's own sensor history (temperature, pressure, battery every 5 minutes, 24 hours,
// kept in PSRAM and saved to SPIFFS so it survives a reboot) and the nearest US place (embedded GeoNames list).
#pragma once
#include <Arduino.h>

class SensorManager;
namespace mesh { class MainBoard; }

namespace MSSensorLog {
  static const int CAP = 288;              // 24 h at one sample every 5 minutes
  static const uint32_t PERIOD_MS = 300000;
  enum : uint8_t { F_TEMP = 1, F_PRESS = 2, F_TEMP_CHIP = 4 };
  struct Sample { uint32_t ts; int16_t temp10; uint16_t press10; uint16_t batt_mv; uint8_t flags; uint8_t pad; };

  void begin(SensorManager* sensors, mesh::MainBoard* board);   // loads /mssens.bin
  void loop();                 // takes a sample when one is due (first one 20 s after start)
  void sampleNow();
  int  count();
  const Sample* at(int i);     // 0 = oldest
  uint32_t seq();              // changes with every new sample
}

namespace MSPlaces {
  // nearest place in the embedded list; false if the list is empty. *name is good until the next call
  bool nearest(double lat, double lon, const char** name, const char** state, float* km);
  int  count();
  // the table itself (sorted by latitude, 1/100 degree), for the map's town names
  const int16_t* lats();
  const int16_t* lons();
  const char* name(int i, char* out, size_t n);   // unpacked into out (the longest has 45 letters)
}
