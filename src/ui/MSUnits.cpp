// Units on the radio: see MSUnits.h.
#include "MSUnits.h"
#include <Preferences.h>
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "MSNetStats.h"

namespace MSUnits {
static Pref s_pref = AUTO;

Pref pref() { return s_pref; }
void load() {
  Preferences p;
  if (p.begin("msui", true)) { uint8_t v = p.getUChar("units", AUTO); s_pref = v <= METRIC ? (Pref)v : AUTO; p.end(); }
}
void setPref(Pref v) {
  s_pref = v <= METRIC ? v : AUTO;
  Preferences p;
  if (p.begin("msui", false)) { p.putUChar("units", (uint8_t)s_pref); p.end(); }
}

bool regionIsMetric(const char* code) {
  if (!code || !code[0]) return false;
  char c[4] = { 0 };
  for (int i = 0; i < 3 && code[i]; i++) c[i] = (char)toupper((unsigned char)code[i]);
  if (c[0] == 'Y') return true;   // Canadian airports (every Canadian MeshSonar region but two)
  return !strcmp(c, "XCM") || !strcmp(c, "XPH");   // Chatham-Kent and Port Hope, ON
}

bool metric() {
  if (s_pref == US) return false;
  if (s_pref == METRIC) return true;
  return regionIsMetric(MSNetStats::data().code);
}

const char* prefName(Pref v) {
  switch (v) { case US: return "Miles and feet"; case METRIC: return "Kilometres and metres"; default: return "Automatic"; }
}
const char* shortPrefName() {
  if (s_pref == AUTO) return metric() ? "km (auto)" : "mi (auto)";
  return s_pref == METRIC ? "km" : "mi";
}

void dist(char* out, size_t n, double m) {
  if (m < 0) m = 0;
  if (metric()) {
    if (lround(m) < 1000) snprintf(out, n, "%ld m", lround(m));
    else if (m < 9950) snprintf(out, n, "%.1f km", m / 1000.0);
    else snprintf(out, n, "%ld km", lround(m / 1000.0));
    return;
  }
  double mi = m / 1609.344;
  if (mi < 0.1) snprintf(out, n, "%ld ft", lround(m * 3.28084 / 10.0) * 10);
  else if (mi < 9.95) snprintf(out, n, "%.1f mi", mi);
  else snprintf(out, n, "%ld mi", lround(mi));
}

void trip(char* out, size_t n, double m) {
  if (m < 0) m = 0;
  double v = metric() ? m / 1000.0 : m / 1609.344;
  const char* u = metric() ? "km" : "mi";
  if (v < 9.95) snprintf(out, n, "%.1f %s", v, u); else snprintf(out, n, "%ld %s", lround(v), u);
}

void speed(char* out, size_t n, double mps) {
  if (metric()) snprintf(out, n, "%ld km/h", lround(mps * 3.6));
  else snprintf(out, n, "%ld mph", lround(mps * 2.23694));
}

int shortValue(double m) { return (int)lround(metric() ? m : m * 3.28084); }
const char* shortUnit() { return metric() ? "m" : "ft"; }

float scaleStep(double m_per_px, int max_px, char* label, size_t n) {
  if (m_per_px <= 0) m_per_px = 1;
  if (metric()) {
    static const float steps[] = { 10, 20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000, 50000, 100000, 200000, 500000 };
    float best = steps[0];
    for (float s : steps) { if (s / m_per_px > max_px) break; best = s; }
    if (best < 1000) snprintf(label, n, "%d m", (int)best); else snprintf(label, n, "%d km", (int)(best / 1000));
    return best;
  }
  // feet up to 1000 ft, then miles (the radio's scale since 2.1.0)
  static const float ft[] = { 20, 50, 100, 200, 500, 1000 };
  static const float mi[] = { 0.25f, 0.5f, 1, 2, 5, 10, 20, 50, 100, 200 };
  float best = ft[0] * 0.3048f; bool miles = false; float shown = ft[0];
  for (float f : ft) { if (f * 0.3048f / m_per_px > max_px) break; best = f * 0.3048f; shown = f; }
  for (float v : mi) { if (v * 1609.344f / m_per_px > max_px) break; best = v * 1609.344f; shown = v; miles = true; }
  if (!miles) snprintf(label, n, "%d ft", (int)shown);
  else if (shown < 1) snprintf(label, n, "%.2g mi", shown);
  else snprintf(label, n, "%d mi", (int)shown);
  return best;
}
}  // namespace MSUnits
