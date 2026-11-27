// MSMP map pack header and tile index (pure functions, unit-tested natively). Format written by tools/mappack.py:
//   header 256 bytes, little-endian: "MSMP", u16 version (1), u16 tile size (256), u8 zmin, u8 zmax, u8 format (1 = I4 +
//   raw deflate), u8 0, u32 tile count, u32 index offset, u32 data offset, i32 lat*1e6, i32 lon*1e6, u8 default zoom,
//   name[24] at 36, u32 total bytes at 60, 16 palette entries (blue, green, red, alpha) at 64.
//   index: count x (u32 key, u32 offset, u32 length) sorted by key; key = z<<28 | x<<14 | y; length 0 = empty land.
#pragma once
#include <stdint.h>

namespace MSMapIndex {
  struct Header {
    int zmin, zmax, zdef, count;
    uint32_t index_off, data_off, total;
    double lat, lon;
    char name[25];
    uint8_t palette[64];
  };

  static const int MAX_TILES = 200000;

  // false for a wrong magic, version, format, count, or a pack larger than the space it is stored in
  bool parseHeader(const uint8_t h[256], uint32_t source_size, Header& out);
  inline uint32_t key(int z, int x, int y) { return ((uint32_t)z << 28) | ((uint32_t)x << 14) | (uint32_t)y; }
  inline bool validTile(int z, int x, int y) { return z >= 0 && z <= 14 && x >= 0 && y >= 0 && x < (1 << z) && y < (1 << z); }
  // index = count * 3 words; returns the entry number or -1
  int  find(const uint32_t* index, int count, uint32_t key);
  // index bytes must lie inside the pack
  inline bool indexFits(const Header& h) { return h.index_off >= 256 && (uint64_t)h.index_off + (uint64_t)h.count * 12 <= h.total; }
  void palette565(const uint8_t pal[64], uint16_t out[16]);
}
