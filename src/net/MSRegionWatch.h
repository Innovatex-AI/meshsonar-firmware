// Which MeshSonar region the radio is in while it moves. A border must not flip it back and forth: another region counts once every
// fix for 60 s lay in it, or once the radio went 2 km further inside it. No Arduino: host test test/test_region_watch.
#pragma once
#include <math.h>
#include <stdint.h>
#include <string.h>

struct MSRegionWatch {
  static constexpr uint32_t HOLD_MS = 60000;
  static constexpr double HOLD_M = 2000;
  char cur[4] = "", cand[4] = "";
  uint32_t since = 0; double la = 0, lo = 0;

  void set(const char* code) { strncpy(cur, code ? code : "", 3); cur[3] = 0; cand[0] = 0; }
  // one fix; code = the region table's answer, "" or nullptr = in no region (the one before stays). true: cur changed from a known region
  bool feed(const char* code, double lat, double lon, uint32_t now) {
    if (!code || !code[0]) { cand[0] = 0; return false; }
    if (!cur[0]) { set(code); return false; }
    if (strncmp(code, cur, 3) == 0) { cand[0] = 0; return false; }
    if (strncmp(code, cand, 3) != 0) { strncpy(cand, code, 3); cand[3] = 0; since = now; la = lat; lo = lon; return false; }
    double y = (lat - la) * 111195.0, x = (lon - lo) * 111195.0 * cos(lat * 0.0174532925);
    if (now - since < HOLD_MS && x * x + y * y < HOLD_M * HOLD_M) return false;
    set(code); return true;
  }
};
