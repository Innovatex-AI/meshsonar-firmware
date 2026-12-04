// Map place labels: pure selection logic (no LVGL, no Arduino) so the native tests can check it (test/test_places).
// The GeoNames table (MSPlacesData.h) is sorted by latitude, so a view only scans the band of rows inside its
// latitude range (binary search), never the whole table. Places are ranked once by how many other listed places lie
// within ~35 km (a metro's core town outranks a lone small town; the table has no population column), then labels
// are placed greedily, best rank first, skipping any whose box overlaps one already placed, up to a per-screen cap.
#pragma once
#include <stdint.h>

namespace MSPlaceLabels {

struct Box { int x1, y1, x2, y2; };

inline bool overlap(const Box& a, const Box& b, int gap = 4) {
  return a.x1 - gap <= b.x2 && b.x1 - gap <= a.x2 && a.y1 - gap <= b.y2 && b.y1 - gap <= a.y2;
}

// first row whose latitude (1/100 degree) is >= v
inline int lower_bound(const int16_t* lat, int n, int v) {
  int lo = 0, hi = n;
  while (lo < hi) { int mid = (lo + hi) / 2; if (lat[mid] < v) lo = mid + 1; else hi = mid; }
  return lo;
}

// rank[i] = places within radius (1/100 degree, latitude-scaled longitude) of row i, capped at 255. Uses the latitude
// order: only rows inside the band are compared.
inline void compute_rank(const int16_t* lat, const int16_t* lon, int n, int radius, uint8_t* rank) {
  for (int i = 0; i < n; i++) {
    int c = 0;
    // cos(lat) roughly 0.75 over the US: scale longitude differences so the radius is about round
    for (int j = lower_bound(lat, n, lat[i] - radius); j < n && lat[j] <= lat[i] + radius; j++) {
      if (j == i) continue;
      int dy = lat[j] - lat[i], dx = (lon[j] - lon[i]) * 3 / 4;
      if (dx * dx + dy * dy <= radius * radius) c++;
    }
    rank[i] = (uint8_t)(c > 255 ? 255 : c);
  }
}

// order[] holds candidate indexes into boxes[]; it is sorted here by rank (desc, ties by index) and the greedy pass
// writes the accepted candidates to out[]. Returns how many were accepted (<= max).
inline int pick(const Box* boxes, const uint8_t* cand_rank, int* order, int n, int max, int* out) {
  for (int i = 1; i < n; i++) {   // insertion sort: n is small (capped by the caller)
    int v = order[i], j = i - 1;
    while (j >= 0 && (cand_rank[order[j]] < cand_rank[v] || (cand_rank[order[j]] == cand_rank[v] && order[j] > v))) { order[j + 1] = order[j]; j--; }
    order[j + 1] = v;
  }
  int k = 0;
  for (int i = 0; i < n && k < max; i++) {
    const Box& b = boxes[order[i]];
    bool ok = true;
    for (int j = 0; j < k && ok; j++) if (overlap(b, boxes[out[j]])) ok = false;
    if (ok) out[k++] = order[i];
  }
  return k;
}

}  // namespace MSPlaceLabels
