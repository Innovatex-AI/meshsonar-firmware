#include "MSNodeFacts.h"
#include "MSJson.h"
#include <stdio.h>
#include <string.h>

namespace MSNodeFacts {

uint32_t isoUtc(const char* s) {
  int Y, M, D, h, m, sec;
  if (sscanf(s, "%d-%d-%dT%d:%d:%d", &Y, &M, &D, &h, &m, &sec) != 6 || Y < 2020 || Y > 2100 || M < 1 || M > 12) return 0;
  Y -= M <= 2;   // days from civil (Howard Hinnant)
  int era = Y / 400; unsigned yoe = (unsigned)(Y - era * 400);
  unsigned doy = (153 * (M + (M > 2 ? -3 : 9)) + 2) / 5 + D - 1, doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return (uint32_t)((era * 146097L + (long)doe - 719468L) * 86400L + h * 3600L + m * 60L + sec);
}

static uint32_t time_of(const char* o, const char* e, const char* key) {
  char t[32];
  return MSJson::getStr(o, e, key, t, sizeof(t)) ? isoUtc(t) : 0;
}

bool parse(const char* body, const char* end, Facts& f) {
  f = {}; f.relayed24h = f.relayed7d = f.neighbours = -1; f.share24h = -1;
  const char* d = MSJson::get(body, end, "data");
  const char* o = d ? MSJson::get(d, end, "facts") : nullptr;
  if (!o || *o != '{') return false;
  f.heard = time_of(o, end, "lastHeardAt");
  f.relayed24h = (int32_t) MSJson::getNum(o, end, "relayed24h", -1);
  f.relayed7d = (int32_t) MSJson::getNum(o, end, "relayed7d", -1);
  MSJson::getStr(o, end, "lastHeardBy", f.by, sizeof(f.by));
  f.neighbours = (int32_t) MSJson::getNum(o, end, "neighbours", -1);
  f.neighbours_quiet = f.neighbours > 0 ? (int32_t) MSJson::getNum(o, end, "neighboursNotSeen2d", 0) : 0;
  if (f.neighbours_quiet < 0) f.neighbours_quiet = 0;
  if (f.neighbours_quiet > f.neighbours && f.neighbours > 0) f.neighbours_quiet = f.neighbours;
  if (f.neighbours > 0) f.neighbours -= f.neighbours_quiet;
  f.share24h = (float) MSJson::getNum(o, end, "regionShare24h", -1);
  f.rank = (int32_t) MSJson::getNum(o, end, "regionRank", 0);
  f.rank_of = (int32_t) MSJson::getNum(o, end, "regionRankOf", 0);
  f.batt_mv = (int32_t) MSJson::getNum(o, end, "batteryMv", 0);
  if (f.batt_mv < 0) f.batt_mv = 0;
  f.batt_at = time_of(o, end, "batteryAt");
  return true;
}

void ago(char* out, size_t n, uint32_t now, uint32_t then) {
  uint32_t d = now > then ? now - then : 0;
  if (d < 60) snprintf(out, n, "just now");
  else if (d < 3600) snprintf(out, n, "%u min ago", (unsigned)(d / 60));
  else if (d < 2 * 86400) snprintf(out, n, "%u h ago", (unsigned)(d / 3600));
  else snprintf(out, n, "%u days ago", (unsigned)(d / 86400));
}

void number(char* out, size_t n, int32_t v) {
  if (v >= 1000000) snprintf(out, n, "%d,%03d,%03d", (int)(v / 1000000), (int)(v / 1000 % 1000), (int)(v % 1000));
  else if (v >= 1000) snprintf(out, n, "%d,%03d", (int)(v / 1000), (int)(v % 1000));
  else snprintf(out, n, "%d", (int)v);
}

static const char* ordinal(int v) {
  if (v % 100 >= 11 && v % 100 <= 13) return "th";
  return v % 10 == 1 ? "st" : v % 10 == 2 ? "nd" : v % 10 == 3 ? "rd" : "th";
}

// a value that is not known has no line; only the battery says so, because most repeaters have no reading
void text(char* out, size_t n, const Facts& f, uint32_t now) {
  char a[24], b[16];
  int o;
  if (f.heard) {
    ago(a, sizeof(a), now, f.heard); o = snprintf(out, n, "Last heard %s", a);
    if (f.by[0]) o += snprintf(out + o, n - o, " by %s", f.by);
  } else o = snprintf(out, n, "Not heard yet");
  if (f.relayed24h >= 0) {
    number(b, sizeof(b), f.relayed24h); o += snprintf(out + o, n - o, "\nPassed on %s packet%s in 24 hours", b, f.relayed24h == 1 ? "" : "s");
    // a line of its own: after the comma of "5,764" a full line would break in the middle of the number
    if (f.relayed7d >= 0) { number(b, sizeof(b), f.relayed7d); o += snprintf(out + o, n - o, "\nPassed on %s packet%s in 7 days", b, f.relayed7d == 1 ? "" : "s"); }
  }
  if (f.neighbours == 0) o += snprintf(out + o, n - o, "\nNeighbors: none seen in %d days", f.neighbours_quiet ? 2 : 7);
  else if (f.neighbours > 0) o += snprintf(out + o, n - o, "\nNeighbors: %d", (int)f.neighbours);
  if (f.share24h >= 0) {
    float p = f.share24h * 100;
    if (p > 0 && p < 0.05f) o += snprintf(out + o, n - o, "\nShare of region traffic: under 0.1%%");
    else o += snprintf(out + o, n - o, p == 0 || p >= 9.95f ? "\nShare of region traffic: %.0f%%" : "\nShare of region traffic: %.1f%%", p);
    if (f.rank > 0 && f.rank_of >= f.rank) o += snprintf(out + o, n - o, ", %d%s of %d", (int)f.rank, ordinal(f.rank), (int)f.rank_of);
  }
  if (!f.batt_mv) snprintf(out + o, n - o, "\nBattery: no reading");
  else {
    o += snprintf(out + o, n - o, "\nBattery %d.%02d V", (int)((f.batt_mv + 5) / 1000), (int)((f.batt_mv + 5) % 1000 / 10));
    if (f.batt_at) { ago(a, sizeof(a), now, f.batt_at); snprintf(out + o, n - o, ", %s", a); }
  }
}

}
