#pragma once
// A region's driving rules (GET /api/cmh/wardrive-rules, the same ones the phone app follows). No Arduino: host tests.
#include <stdint.h>
#include <string.h>
#include <stdlib.h>

namespace MSDriveRules {

enum Forced : uint8_t { NONE = 0, LISTEN, DISCOVERY };   // LISTEN: nothing is sent here. DISCOVERY: checks only

struct Rules {
  uint16_t floods_per_hour = 120;   // for each driver; 0 = no automatic floods
  uint8_t fresh_days = 3;           // no automatic flood where the map has a result this recent
  uint8_t forced = NONE;
  char scope[31] = "";              // floods carry this region scope (no #); empty = the radio's own
  bool floodsOff() const { return floods_per_hour == 0 || forced != NONE; }
  // the shortest time between two automatic floods, never under 30 s
  uint32_t floodGapMs() const {
    if (floodsOff()) return 0;
    uint32_t s = (3600u + floods_per_hour - 1) / floods_per_hour;
    return (s < 30 ? 30 : s) * 1000UL;
  }
};

inline bool scopeOk(const char* s) {   // the server's own pattern: a-z 0-9 -, not first a dash, 30 at most
  size_t n = strlen(s);
  if (n < 1 || n > 30 || s[0] == '-') return false;
  for (size_t i = 0; i < n; i++) if (!((s[i] >= 'a' && s[i] <= 'z') || (s[i] >= '0' && s[i] <= '9') || s[i] == '-')) return false;
  return true;
}

// Fed the fields of each {slug, rules{...}} row; keeps the row of one region. A value it can't read keeps its default.
struct Reader {
  Rules found;
  void begin(const char* slug) { strncpy(want, slug, sizeof(want) - 1); want[sizeof(want) - 1] = 0; found = Rules(); clear(); }
  void field(const char* k, const char* v, bool str) {
    if (str && !strcmp(k, "slug")) mine = !strcmp(v, want);
    else if (str && !strcmp(k, "floodScope")) { if (scopeOk(v)) strcpy(row.scope, v); }
    else if (str && !strcmp(k, "forcedMode")) row.forced = !strcmp(v, "listen") ? LISTEN : !strcmp(v, "discovery") ? DISCOVERY : NONE;
    else if (!str && v[0] >= '0' && v[0] <= '9') {
      long n = atol(v);
      if (!strcmp(k, "floodBudgetPerHour")) row.floods_per_hour = n > 120 ? 120 : n;
      else if (!strcmp(k, "freshnessDays") && n >= 1 && n <= 60) row.fresh_days = n;
    }
  }
  void rowEnd() { if (mine) found = row; clear(); }
private:
  char want[16] = "";
  Rules row; bool mine = false;
  void clear() { row = Rules(); mine = false; }
};

}  // namespace MSDriveRules
