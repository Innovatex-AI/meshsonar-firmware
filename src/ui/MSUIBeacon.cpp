// "Share position when moving" (Settings > Privacy).
//
// Moving beacon, Off by default: every 5 s the UI loop checks MSBeacon::should_send (fresh GPS fix, outside the Drive
// home zone, 5 min since the last one, moved the chosen distance) and, only while "Position in my adverts" is Shared,
// sends the normal self advert zero-hop (nearby radios only: no flood traffic across the mesh every few minutes).

#include "MSUIPriv.h"
#include "MSCmd.h"
#include "MSBeacon.h"
#include "MSDrive.h"
#include <Preferences.h>

namespace MSUI {

// ------------------------------------------------------------------ stored choices (NVS "msbeacon", written on taps only)
static uint8_t bc_dist = 0;                 // 0 off, 1..3 = MSBeacon::DIST_CHOICES_M[i-1]
static bool loaded = false;

static void bc_load() {
  if (loaded) return;
  loaded = true;
  Preferences p;
  if (!p.begin("msbeacon", true)) return;
  bc_dist = p.getUChar("dist", 0) % 4;
  p.end();
}
static void bc_save() {
  Preferences p;
  if (!p.begin("msbeacon", false)) return;
  p.putUChar("dist", bc_dist);
  p.end();
}

// ------------------------------------------------------------------ moving beacon
static bool bc_have_last = false; static double bc_lat = 0, bc_lon = 0; static uint32_t bc_ms = 0, bc_check = 0;
static int bc_sent = 0; static MSBeacon::Verdict bc_last_v = MSBeacon::NO_FIX;

const char* beacon_value() {
  bc_load();
  static const char* V[4] = { "Off", "Every 500 m", "Every 1 km", "Every 5 km" };
  return V[bc_dist % 4];
}
void beacon_cycle() {
  bc_load();
  bc_dist = (bc_dist + 1) % 4;
  bc_have_last = false;   // start counting from where the radio is now
  bc_save();
  if (bc_dist && !T->prefs()->advert_loc_policy)
    toast("Share position when moving", "Turn on Position in my adverts too, or nothing is sent", -1);
}

static void beacon_loop(uint32_t now) {
  if (!bc_dist || now - bc_check < 5000) return;
  bc_check = now;
  LocationProvider* lp = T->sensors() ? T->sensors()->getLocationProvider() : nullptr;
  bool fix = lp && lp->isValid();
  double la = fix ? lp->getLatitude() / 1e6 : 0, lo = fix ? lp->getLongitude() / 1e6 : 0;
  MSDrive::Settings ds = MSDrive::settings();
  bool home = ds.home_radius_m > 0 && (ds.home_lat_e6 || ds.home_lon_e6);
  MSBeacon::Verdict v = MSBeacon::should_send(fix, la, lo, bc_have_last, bc_lat, bc_lon, now, bc_ms,
                                              MSBeacon::DIST_CHOICES_M[(bc_dist - 1) % 3], home,
                                              ds.home_lat_e6 / 1e6, ds.home_lon_e6 / 1e6, ds.home_radius_m);
  bc_last_v = v;
  if (fix && !bc_have_last && v != MSBeacon::IN_HOME) { bc_have_last = true; bc_lat = la; bc_lon = lo; bc_ms = now; return; }
  if (v != MSBeacon::SEND || !T->prefs()->advert_loc_policy) return;   // Privacy: position not shared = never
  MSCmd::advert(false);
  bc_sent++; bc_lat = la; bc_lon = lo; bc_ms = now;
}

void beacon_tick(uint32_t now) { bc_load(); beacon_loop(now); }

bool beacon_console(const char* cmd, const char* arg) {
  (void)arg;
  if (strcmp(cmd, "beacon") != 0) return false;
  static const char* VN[5] = { "no fix", "in home zone", "too soon", "not far enough", "send" };
  Serial.printf("BEACON dist=%s shared=%d start=%d sent=%d last=%s\n", beacon_value(),
                T->prefs()->advert_loc_policy, bc_have_last, bc_sent, VN[bc_last_v]);
  return true;
}

}  // namespace MSUI
