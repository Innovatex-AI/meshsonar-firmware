// The catalog of map packs (https://meshsonar.com/firmware/maps/index.txt), one pack per line:
//   slug|name|lat|lon|west|south|east|north|size|sha256|file
// No Arduino: host test test/test_map_cat. R is a struct with these fields (MSMapDl::Region).
#pragma once
#include <ctype.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

namespace MSMapCat {
static const uint32_t MIN_BYTES = 4096;

inline bool field(const char* a, const char* b, int k, char* out, size_t n) {
  for (int i = 0; i < k; i++) { while (a < b && *a != '|') a++; if (a >= b) return false; a++; }
  const char* e = a; while (e < b && *e != '|' && *e != '\r') e++;
  size_t len = (size_t)(e - a); if (len >= n) len = n - 1;
  memcpy(out, a, len); out[len] = 0;
  return true;
}
// a name that is safe as a file name and in an address
inline bool fileOk(const char* f) {
  if (!f[0] || f[0] == '.') return false;
  for (const char* c = f; *c; c++) if (!(isalnum((unsigned char)*c) || *c == '-' || *c == '_' || *c == '.')) return false;
  return true;
}
template <class R> bool parseLine(const char* a, const char* b, R& r) {
  char num[24];
  memset(&r, 0, sizeof(r));
  if (!field(a, b, 0, r.slug, sizeof(r.slug)) || !field(a, b, 1, r.name, sizeof(r.name))) return false;
  float* f[6] = { &r.lat, &r.lon, &r.w, &r.s, &r.e, &r.n };
  for (int k = 0; k < 6; k++) { if (!field(a, b, 2 + k, num, sizeof(num))) return false; *f[k] = strtof(num, nullptr); }
  if (!field(a, b, 8, num, sizeof(num))) return false;
  r.size = strtoul(num, nullptr, 10);
  return field(a, b, 9, r.sha, sizeof(r.sha)) && strlen(r.sha) == 64 && field(a, b, 10, r.file, sizeof(r.file)) && fileOk(r.file) && r.slug[0] && r.size >= MIN_BYTES;
}
template <class R> int parse(const char* buf, size_t len, R* out, int max) {
  int n = 0;
  for (const char *p = buf, *end = buf + len; p < end && n < max;) {
    const char* eol = (const char*)memchr(p, '\n', end - p);
    if (!eol) eol = end;
    if (parseLine(p, eol, out[n])) n++;
    p = eol + 1;
  }
  return n;
}
// "abq-20261108-slim.msmp": the slug, and whether b is another version of the same pack
inline void slugOf(const char* file, char* out, size_t n) { size_t i = 0; for (; file[i] && file[i] != '-' && file[i] != '.' && i + 1 < n; i++) out[i] = file[i]; out[i] = 0; }
inline bool newerOf(const char* file, const char* slug, const char* b) { char s[12]; slugOf(file, s, sizeof(s)); return strcmp(s, slug) == 0 && strcmp(file, b) != 0; }
// "abq-20261108-slim.msmp" and "abq-20261108-slim2.msmp" are the same map: the second is only stored smaller. No reason to get it again.
inline bool sameMap(const char* a, const char* b) {
  const char *x = strstr(a, "-slim"), *y = strstr(b, "-slim");
  if (!x || !y) return strcmp(a, b) == 0;
  return x - a == y - b && strncmp(a, b, x - a) == 0;
}
inline bool inBox(float w, float s, float e, float n, double lat, double lon) { return lat >= s && lat <= n && lon >= w && lon <= e; }
inline double km(double a, double b, double c, double d) { double y = (c - a) * 111.195, x = (d - b) * 111.195 * cos((a + c) * 0.00872664626); return sqrt(x * x + y * y); }
inline bool hasWord(const char* name, const char* q) {   // typed letters anywhere in the name, any case
  size_t n = strlen(q);
  for (; *name; name++) { size_t i = 0; while (i < n && name[i] && tolower((unsigned char)name[i]) == tolower((unsigned char)q[i])) i++; if (i == n) return true; }
  return n == 0;
}
}  // namespace MSMapCat
