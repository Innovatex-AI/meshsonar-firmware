#if defined(MS_DATA_GUARD) || !defined(ARDUINO)   // !ARDUINO: the host tests. In a V4 build this file would change the link order
#include "MSGuardCore.h"
#include <stdlib.h>
#include <string.h>
#include <ed_25519.h>

namespace MSGuardCore {

bool isBlank(const uint8_t* p, size_t n) {
  for (size_t i = 0; i < n; i++) if (p[i] != 0xFF) return false;
  return true;
}

static bool pair_ok(const uint8_t* pub, const uint8_t* prv) {
  uint8_t got[32], any = 0;
  for (int i = 0; i < 64; i++) any |= prv[i];
  if (!any) return false;
  ed25519_derive_pub(got, prv);
  return memcmp(got, pub, 32) == 0;
}

bool identityFrom(const uint8_t* p, size_t n, uint8_t out[ID_LEN]) {
  static const struct { uint8_t pub, prv; } AT[] = { { 0, 32 }, { 64, 0 }, { 75, 11 } };
  for (const auto& a : AT) {
    if ((size_t)a.pub + 32 > n || (size_t)a.prv + 64 > n) continue;
    if (!pair_ok(p + a.pub, p + a.prv)) continue;
    uint8_t t[ID_LEN];
    memcpy(t, p + a.pub, 32); memcpy(t + 32, p + a.prv, 64);
    memcpy(out, t, ID_LEN);
    return true;
  }
  return false;
}

size_t trimContacts(uint8_t* recs, size_t n, size_t max) {
  if (n <= max) return n;
  // rank = favorite bit, then time of the last change; the limit is the max-th highest rank
  struct R { uint64_t rank; uint32_t at; };
  R* r = (R*) malloc(n * sizeof(R));
  if (!r) return 0;
  for (size_t i = 0; i < n; i++) {
    const uint8_t* c = recs + i * CONTACT_LEN;
    uint32_t t; memcpy(&t, c + 140, 4);
    r[i] = { ((uint64_t)(c[65] & 1) << 32) | t, (uint32_t)i };
  }
  qsort(r, n, sizeof(R), [](const void* a, const void* b) {
    const R* x = (const R*)a; const R* y = (const R*)b;
    if (x->rank != y->rank) return x->rank > y->rank ? -1 : 1;
    return x->at < y->at ? -1 : 1;
  });
  qsort(r, max, sizeof(R), [](const void* a, const void* b) { return ((const R*)a)->at < ((const R*)b)->at ? -1 : 1; });
  for (size_t i = 0; i < max; i++) memmove(recs + i * CONTACT_LEN, recs + r[i].at * CONTACT_LEN, CONTACT_LEN);   // r[i].at >= i
  free(r);
  return max;
}

}  // namespace MSGuardCore
#endif
