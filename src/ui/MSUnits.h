// Distance and speed units on the radio (Settings > Display > Distances, firmware 2.3): the same three choices and the
// same steps as the site's Display menu and the app (settings glossary, meshsonar-infra docs/settings-glossary.md).
//   Automatic: kilometres for a Canadian MeshSonar region (IATA codes Y.., plus XCM and XPH), else miles. The radio has no
//              locale, and its region is what it is already set up around.
//   US:        feet (rounded to 10 ft) under 0.1 mi, then miles with one decimal under 10, whole miles above.
//   Metric:    whole metres under 1000 m, then km with one decimal under 9.95 km, whole km above.
// No LVGL here: the drive engine (src/drive) uses it for its status lines too.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace MSUnits {
  enum Pref : uint8_t { AUTO = 0, US = 1, METRIC = 2 };
  Pref pref();
  void setPref(Pref p);              // saves (NVS "msui" "units")
  void load();                       // reads the saved choice (boot)
  bool metric();                     // what is in force now (Automatic resolved)
  const char* prefName(Pref p);      // "Automatic", "Miles and feet", "Kilometres and metres"
  const char* shortPrefName();       // tile line: "mi" or "km", with "auto" when Automatic
  bool regionIsMetric(const char* code);   // a MeshSonar region code (any case)

  void dist(char* out, size_t n, double m);     // "350 ft", "2.4 mi", "18 mi" / "120 m", "3.9 km", "29 km"
  void trip(char* out, size_t n, double m);     // a driven distance, never feet: "0.4 mi", "18 mi" / "0.6 km", "29 km"
  void speed(char* out, size_t n, double mps);  // "34 mph" / "55 km/h"
  int  shortValue(double m);                    // a short length in feet or metres ("move 120 ft more")
  const char* shortUnit();                      // "ft" or "m"
  // map scale bar: the longest round step that fits max_px at m_per_px; fills the label, returns the length in metres
  float scaleStep(double m_per_px, int max_px, char* label, size_t n);
}
