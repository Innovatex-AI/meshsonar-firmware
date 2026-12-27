// One name out of the packed place names (MSPlacesData.h, made by tools/places_gen.py). Pure: test/test_places unpacks all.
// A byte of 128 or more stands for the pair MS_PLACE_PAIR[2 * (byte - 128)], whose halves may be pairs again; 0 ends a name.
#pragma once
#include <stddef.h>
#include "MSPlacesData.h"

namespace MSPlaceNames {

static const int BLOCK = 16;   // MS_PLACE_BLOCK has the start of every 16th name

// name i into out (cut to n - 1 bytes); returns out
inline const char* get(int i, char* out, size_t n) {
  if (!n) return out;
  out[0] = 0;
  if (i < 0 || i >= MS_PLACES_COUNT) return out;
  const uint8_t* p = MS_PLACE_NAMES + MS_PLACE_BLOCK[i / BLOCK];
  for (int skip = i % BLOCK; skip > 0; p++) if (*p == 0) skip--;
  size_t o = 0;
  uint8_t st[24]; int d = 0;   // right halves still to come
  for (; *p; p++) {
    st[d++] = *p;
    while (d > 0) {
      uint8_t b = st[--d];
      while (b >= 128) {
        const uint8_t* q = MS_PLACE_PAIR + 2 * (b - 128);
        if (d < (int)sizeof(st)) st[d++] = q[1];
        b = q[0];
      }
      if (o + 1 < n) out[o++] = (char)b;
    }
  }
  out[o] = 0;
  return out;
}

}  // namespace MSPlaceNames
