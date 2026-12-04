// Pure decision logic for "Share position when moving" and SOS repeats (no Arduino), unit-tested in test/test_places.
#pragma once
#include <stdint.h>
#include <math.h>

namespace MSBeacon {

static const uint32_t MIN_INTERVAL_MS = 300000;   // never more often than every 5 minutes
static const uint16_t DIST_CHOICES_M[3] = { 500, 1000, 5000 };

// metres between two points (equirectangular: exact enough for a few km)
inline double dist_m(double lat1, double lon1, double lat2, double lon2) {
  double k = 111195.0, dy = (lat2 - lat1) * k, dx = (lon2 - lon1) * k * cos((lat1 + lat2) * 0.5 * M_PI / 180.0);
  return sqrt(dx * dx + dy * dy);
}

enum Verdict { NO_FIX, IN_HOME, TOO_SOON, NOT_FAR, SEND };
// have_last false = nothing sent yet (the first fix only sets the start point, it does not beacon)
inline Verdict should_send(bool fix, double lat, double lon, bool have_last, double last_lat, double last_lon,
                           uint32_t now, uint32_t last_ms, uint32_t dist_needed_m,
                           bool home_set, double home_lat, double home_lon, uint32_t home_r_m) {
  if (!fix) return NO_FIX;
  if (home_set && home_r_m > 0 && dist_m(lat, lon, home_lat, home_lon) < home_r_m) return IN_HOME;
  if (!have_last) return NOT_FAR;
  if (now - last_ms < MIN_INTERVAL_MS) return TOO_SOON;
  if (dist_m(lat, lon, last_lat, last_lon) < dist_needed_m) return NOT_FAR;
  return SEND;
}

// SOS: one message now, then every 2 minutes, 5 in all
static const uint32_t SOS_EVERY_MS = 120000;
static const int SOS_TIMES = 5;
inline bool sos_due(int sent, uint32_t now, uint32_t last_ms) {
  if (sent >= SOS_TIMES) return false;
  return sent == 0 || now - last_ms >= SOS_EVERY_MS;
}

}  // namespace MSBeacon
