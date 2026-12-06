// MeshSonar region table: see MSRegions.h.
#include "MSRegions.h"
#include "MSFsWriter.h"
#include <Arduino.h>
#include <SPIFFS.h>
#include <esp_heap_caps.h>
#include <string.h>

namespace MSRegions {

struct Row { char code[4]; float bb[4]; };   // west, south, east, north
static const int MAXR = 1024;
static const char* PATH = "/msregions.bin";
// two buffers: lookups read the active one while the fetch task fills the other (a new table comes at most daily)
static Row* buf[2] = { nullptr, nullptr };
static volatile int active = 0, n_act = 0;
static int n_col = 0;
static uint32_t saved_at = 0;
static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;

static bool alloc() {
  for (int i = 0; i < 2; i++) if (!buf[i]) buf[i] = (Row*) heap_caps_calloc(MAXR, sizeof(Row), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  return buf[0] && buf[1];
}

void begin() {
  if (!alloc()) return;
  File f = SPIFFS.open(PATH, FILE_READ);
  if (!f) return;
  uint8_t h[12];
  if (f.read(h, 12) == 12 && memcmp(h, "MSRG", 4) == 0) {
    uint32_t n, at; memcpy(&n, h + 4, 4); memcpy(&at, h + 8, 4);
    if (n <= (uint32_t)MAXR && f.read((uint8_t*)buf[0], n * sizeof(Row)) == (int)(n * sizeof(Row))) { active = 0; n_act = n; saved_at = at; }
  }
  f.close();
  Serial.printf("REGIONS %d saved\n", (int)n_act);
}

int count() { return n_act; }
uint32_t savedAt() { return saved_at; }

bool lookup(double lat, double lon, char code[4], float bbox[4]) {
  int a, n;
  portENTER_CRITICAL(&mux); a = active; n = n_act; portEXIT_CRITICAL(&mux);
  const Row* t = buf[a];
  if (!t || !n || (lat == 0 && lon == 0)) return false;
  int best = -1, near = -1; double ba = 1e18, na = 1e18;
  for (int i = 0; i < n; i++) {
    const float* b = t[i].bb;
    double area = (double)(b[2] - b[0]) * (b[3] - b[1]);
    if (lon >= b[0] && lon <= b[2] && lat >= b[1] && lat <= b[3]) { if (area < ba) { ba = area; best = i; } }
    else if (lon >= b[0] - MARGIN && lon <= b[2] + MARGIN && lat >= b[1] - MARGIN && lat <= b[3] + MARGIN) { if (area < na) { na = area; near = i; } }
  }
  int k = best >= 0 ? best : near;
  if (k < 0) return false;
  memcpy(code, t[k].code, 4);
  if (bbox) memcpy(bbox, t[k].bb, sizeof(t[k].bb));
  return true;
}

void collectBegin() { if (alloc()) n_col = 0; }

void collectAdd(const char* code, const float bb[4]) {
  if (!buf[0] || n_col >= MAXR || !code || strlen(code) != 3) return;
  Row& r = buf[1 - active][n_col];
  for (int i = 0; i < 3; i++) r.code[i] = (char)toupper(code[i]);
  r.code[3] = 0;
  memcpy(r.bb, bb, sizeof(r.bb));
  n_col++;
}

void collectCommit(uint32_t now) {
  if (!buf[0] || n_col < 1) return;
  int na = 1 - active;
  portENTER_CRITICAL(&mux); active = na; n_act = n_col; portEXIT_CRITICAL(&mux);
  saved_at = now;
  size_t sz = 12 + n_col * sizeof(Row);
  uint8_t* b = (uint8_t*) heap_caps_malloc(sz, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!b) return;
  memcpy(b, "MSRG", 4); uint32_t n = n_col; memcpy(b + 4, &n, 4); memcpy(b + 8, &now, 4);
  memcpy(b + 12, buf[na], n_col * sizeof(Row));
  MSFs::replace(PATH, b, sz);   // background writer (copies the bytes)
  heap_caps_free(b);
  Serial.printf("REGIONS %d rows saved\n", n_col);
}

}  // namespace MSRegions
