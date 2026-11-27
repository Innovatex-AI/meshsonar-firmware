#include "MSMapIndex.h"
#include <string.h>

namespace MSMapIndex {

static uint32_t u32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }

bool parseHeader(const uint8_t* h, uint32_t source_size, Header& o) {
  if (memcmp(h, "MSMP", 4) != 0) return false;
  uint16_t version = h[4] | (h[5] << 8);
  if (version != 1 || h[10] != 1) return false;   // format 1 = I4 + raw deflate
  o.zmin = h[8]; o.zmax = h[9];
  o.count = (int)u32(h + 12);
  o.index_off = u32(h + 16);
  o.data_off = u32(h + 20);
  o.lat = (int32_t)u32(h + 24) / 1e6;
  o.lon = (int32_t)u32(h + 28) / 1e6;
  o.zdef = h[32];
  memcpy(o.name, h + 36, 24); o.name[24] = 0;
  o.total = u32(h + 60);
  memcpy(o.palette, h + 64, 64);
  if (o.count <= 0 || o.count > MAX_TILES || o.total > source_size) return false;
  return true;
}

int find(const uint32_t* index, int count, uint32_t key) {
  int lo = 0, hi = count - 1;
  while (lo <= hi) {
    int mid = (lo + hi) / 2;
    uint32_t k = index[mid * 3];
    if (k == key) return mid;
    if (k < key) lo = mid + 1; else hi = mid - 1;
  }
  return -1;
}

void palette565(const uint8_t* pal, uint16_t* out) {
  for (int i = 0; i < 16; i++) {   // palette entries are blue, green, red, alpha
    uint8_t b = pal[i * 4], g = pal[i * 4 + 1], r = pal[i * 4 + 2];
    out[i] = ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
  }
}

}  // namespace MSMapIndex
