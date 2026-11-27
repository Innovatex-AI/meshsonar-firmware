// MVT -> I4 tile renderer. Polygons are filled with the edge-flag algorithm into a 1-bit mask (no edge list, so a
// feature of any size fits in fixed memory), lines are drawn with a square brush. Style rules mirror
// tools/mappack.py render() so an online tile looks like a pack tile next to it.
#include "MSMvt.h"
#include <string.h>
#include <math.h>

namespace MSMvt {

const uint16_t PALETTE565[16] = { 0x08C4, 0x0947, 0x1144, 0x1126, 0x1967, 0x21E9, 0x328C, 0x4B70,
                                  0x2187, 0x530D, 0x11EB, 0x9DB8, 0xEF9E, 0x08A4, 0x1105, 0x4AED };

void (*yield_fn)() = nullptr;

static const int MASK_BYTES = 256 * 256 / 8;
static const int MAX_VALUES = 4096;
size_t scratchBytes() { return MASK_BYTES + MAX_VALUES; }

// ------------------------------------------------------------------ protobuf reader
struct PB {
  const uint8_t* p; const uint8_t* e; bool err;
  PB(const uint8_t* a, const uint8_t* b) : p(a), e(b), err(false) {}
  bool more() const { return p < e && !err; }
  uint64_t varint() {
    uint64_t v = 0; int s = 0;
    while (p < e) {
      uint8_t b = *p++;
      v |= (uint64_t)(b & 0x7F) << s;
      if (!(b & 0x80)) return v;
      s += 7;
      if (s > 63) break;
    }
    err = true; p = e; return 0;
  }
  bool field(uint32_t& tag, uint32_t& wt) {
    if (p >= e || err) return false;
    uint64_t k = varint();
    tag = (uint32_t)(k >> 3); wt = (uint32_t)(k & 7);
    return !err;
  }
  PB sub() {
    uint64_t n = varint();
    if (err || n > (uint64_t)(e - p)) { err = true; p = e; return PB(e, e); }
    PB s(p, p + n); p += n; return s;
  }
  void skip(uint32_t wt) {
    switch (wt) {
      case 0: varint(); break;
      case 1: if (e - p < 8) { err = true; p = e; } else p += 8; break;
      case 2: { uint64_t n = varint(); if (err || n > (uint64_t)(e - p)) { err = true; p = e; } else p += n; } break;
      case 5: if (e - p < 4) { err = true; p = e; } else p += 4; break;
      default: err = true; p = e;
    }
  }
};

// ------------------------------------------------------------------ kinds we style
enum {
  K_NONE = 0,
  K_GREEN_FIRST = 1, K_GREEN_LAST = 17,
  K_BUILT_FIRST = 18, K_BUILT_LAST = 29,
  K_GRASSLAND = 30, K_RIVER, K_COUNTRY, K_REGION, K_COUNTY, K_LOCALITY,
  K_HIGHWAY, K_MAJOR, K_MINOR, K_PATH, K_RAIL,
};
static const char* const KIND_NAMES[] = {
  "",
  "park", "forest", "wood", "nature_reserve", "grass", "meadow", "golf_course", "cemetery", "garden", "recreation_ground",
  "scrub", "farmland", "orchard", "playground", "pitch", "village_green", "allotments",
  "residential", "commercial", "industrial", "retail", "school", "university", "college", "hospital", "railway",
  "military", "aerodrome", "airfield",
  "grassland", "river", "country", "region", "county", "locality",
  "highway", "major_road", "minor_road", "path", "rail",
};
static const int N_KINDS = sizeof(KIND_NAMES) / sizeof(KIND_NAMES[0]);
static const uint8_t K_FOREST = 2, K_WOOD = 3, K_SCRUB = 11;

static uint8_t classify(const uint8_t* s, size_t n) {
  for (int i = 1; i < N_KINDS; i++) {
    size_t l = strlen(KIND_NAMES[i]);
    if (l == n && memcmp(KIND_NAMES[i], s, n) == 0) return (uint8_t)i;
  }
  return K_NONE;
}

// ------------------------------------------------------------------ raster
struct Raster {
  uint8_t* i4; uint8_t* mask;
  int ymin, ymax, xmin, xmax;   // dirty mask area
  uint8_t color; int width;

  void px(int x, int y) {
    if ((unsigned)x > 255 || (unsigned)y > 255) return;
    uint8_t& b = i4[(y << 7) | (x >> 1)];
    if (x & 1) b = (b & 0xF0) | color; else b = (b & 0x0F) | (color << 4);
  }

  // polygon edge into the flag mask: each scanline centre the edge crosses flips the pixel where the span starts
  void edge(float x0, float y0, float x1, float y1) {
    if (y0 == y1) return;
    if (y0 > y1) { float t = y0; y0 = y1; y1 = t; t = x0; x0 = x1; x1 = t; }
    int ys = (int)ceilf(y0 - 0.5f), ye = (int)ceilf(y1 - 0.5f) - 1;
    if (ys < 0) ys = 0;
    if (ye > 255) ye = 255;
    if (ys > ye) return;
    float dxdy = (x1 - x0) / (y1 - y0);
    for (int y = ys; y <= ye; y++) {
      float x = x0 + ((y + 0.5f) - y0) * dxdy;
      int ix = (int)ceilf(x - 0.5f);
      if (ix > 255) continue;          // span starts right of the tile: nothing to fill on this row
      if (ix < 0) ix = 0;
      mask[(y << 5) | (ix >> 3)] ^= (uint8_t)(1 << (ix & 7));
      if (y < ymin) ymin = y;
      if (y > ymax) ymax = y;
      if (ix < xmin) xmin = ix;
      if (ix > xmax) xmax = ix;
    }
  }

  // fill where the parity is odd, clearing the mask as it goes (it is all zero again afterwards)
  void fill() {
    if (ymin > ymax) return;
    for (int y = ymin; y <= ymax; y++) {
      uint8_t* row = mask + (y << 5);
      int par = 0;
      for (int x = xmin; x <= xmax; x++) {
        uint8_t bit = (uint8_t)(1 << (x & 7));
        if (row[x >> 3] & bit) { par ^= 1; row[x >> 3] &= (uint8_t)~bit; }
        if (par) px(x, y);
      }
      if (par) for (int x = xmax + 1; x < 256; x++) px(x, y);
    }
    ymin = 256; ymax = -1; xmin = 256; xmax = -1;
  }

  // Liang-Barsky clip to the tile plus the brush, then a square brush along Bresenham
  void line(float x0, float y0, float x1, float y1) {
    float lo = -(float)width - 1, hi = 256.0f + width;
    float t0 = 0, t1 = 1, dx = x1 - x0, dy = y1 - y0;
    float p[4] = { -dx, dx, -dy, dy }, q[4] = { x0 - lo, hi - x0, y0 - lo, hi - y0 };
    for (int i = 0; i < 4; i++) {
      if (p[i] == 0) { if (q[i] < 0) return; continue; }
      float r = q[i] / p[i];
      if (p[i] < 0) { if (r > t1) return; if (r > t0) t0 = r; }
      else { if (r < t0) return; if (r < t1) t1 = r; }
    }
    int ax = (int)floorf(x0 + t0 * dx), ay = (int)floorf(y0 + t0 * dy);
    int bx = (int)floorf(x0 + t1 * dx), by = (int)floorf(y0 + t1 * dy);
    int sx = ax < bx ? 1 : -1, sy = ay < by ? 1 : -1;
    int ddx = bx > ax ? bx - ax : ax - bx, ddy = by > ay ? by - ay : ay - by;
    int err = ddx - ddy;
    int h0 = -(width - 1) / 2, h1 = width / 2;
    for (int guard = 0; guard < 1200; guard++) {
      if (width == 1) px(ax, ay);
      else for (int oy = h0; oy <= h1; oy++) for (int ox = h0; ox <= h1; ox++) px(ax + ox, ay + oy);
      if (ax == bx && ay == by) break;
      int e2 = 2 * err;
      if (e2 > -ddy) { err -= ddy; ax += sx; }
      if (e2 < ddx) { err += ddx; ay += sy; }
    }
  }
};

// ------------------------------------------------------------------ layers
struct Layer {
  const uint8_t* b; const uint8_t* e;   // layer message bytes
  float scale;                          // tile pixels per extent unit
  int kind_key;                         // index of the "kind" key, -1 = none
  uint32_t nvals;
};

enum { L_LANDUSE, L_LANDCOVER, L_WATER, L_BUILDINGS, L_BOUNDARIES, L_ROADS, L_COUNT };
static const char* const LAYER_NAMES[L_COUNT] = { "landuse", "landcover", "water", "buildings", "boundaries", "roads" };

// fills the value -> kind table for this layer (scratch) and finds the extent and the kind key
static void prepare(Layer& L, uint8_t* vclass) {
  L.kind_key = -1; L.nvals = 0;
  uint32_t extent = 4096, nkeys = 0;
  PB pb(L.b, L.e);
  uint32_t tag, wt;
  while (pb.field(tag, wt)) {
    if (tag == 3 && wt == 2) {   // keys
      PB s = pb.sub();
      if ((s.e - s.p) == 4 && memcmp(s.p, "kind", 4) == 0 && L.kind_key < 0) L.kind_key = (int)nkeys;
      nkeys++;
    } else if (tag == 4 && wt == 2) {   // values
      PB v = pb.sub();
      uint8_t cls = K_NONE;
      uint32_t t2, w2;
      while (v.field(t2, w2)) {
        if (t2 == 1 && w2 == 2) { PB s = v.sub(); cls = classify(s.p, s.e - s.p); }
        else v.skip(w2);
      }
      if (L.nvals < (uint32_t)MAX_VALUES) vclass[L.nvals] = cls;
      L.nvals++;
    } else if (tag == 5 && wt == 0) extent = (uint32_t)pb.varint();
    else pb.skip(wt);
  }
  if (extent == 0) extent = 4096;
  L.scale = 256.0f / (float)extent;
  if (L.nvals > (uint32_t)MAX_VALUES) L.nvals = MAX_VALUES;
}

struct Feature { int type; uint8_t kind; PB geom; Feature() : type(0), kind(0), geom(nullptr, nullptr) {} };

// calls f(feature) for every feature of the layer
template <typename F> static void each_feature(const Layer& L, const uint8_t* vclass, F f) {
  PB pb(L.b, L.e);
  uint32_t tag, wt;
  while (pb.field(tag, wt)) {
    if (tag != 2 || wt != 2) { pb.skip(wt); continue; }
    PB fp = pb.sub();
    Feature ft;
    uint32_t t2, w2;
    while (fp.field(t2, w2)) {
      if (t2 == 2 && w2 == 2) {   // tags: packed key/value index pairs
        PB tg = fp.sub();
        while (tg.more()) {
          uint32_t k = (uint32_t)tg.varint(), v = (uint32_t)tg.varint();
          if ((int)k == L.kind_key && v < L.nvals) ft.kind = vclass[v];
        }
      } else if (t2 == 3 && w2 == 0) ft.type = (int)fp.varint();
      else if (t2 == 4 && w2 == 2) ft.geom = fp.sub();
      else fp.skip(w2);
    }
    if (ft.geom.p) f(ft);
  }
}

static inline int32_t zz(uint32_t v) { return (int32_t)((v >> 1) ^ (~(v & 1) + 1)); }

// walks the geometry: polygon rings go to edge(), lines (and rings, when as_lines) to line()
static void draw_geom(Raster& R, const Layer& L, PB g, bool polygon) {
  int32_t cx = 0, cy = 0;
  float sx = 0, sy = 0, lx = 0, ly = 0;
  bool open = false;
  while (g.more()) {
    uint32_t ci = (uint32_t)g.varint();
    uint32_t cmd = ci & 7, cnt = ci >> 3;
    if (cmd == 1 || cmd == 2) {
      for (uint32_t i = 0; i < cnt && g.more(); i++) {
        cx += zz((uint32_t)g.varint()); cy += zz((uint32_t)g.varint());
        float x = cx * L.scale, y = cy * L.scale;
        if (cmd == 1) {
          if (polygon && open) R.edge(lx, ly, sx, sy);   // a ring that was not closed explicitly
          sx = lx = x; sy = ly = y; open = true;
        } else {
          if (polygon) R.edge(lx, ly, x, y); else R.line(lx, ly, x, y);
          lx = x; ly = y;
        }
      }
    } else if (cmd == 7) {
      if (open) { if (polygon) R.edge(lx, ly, sx, sy); else R.line(lx, ly, sx, sy); }
      lx = sx; ly = sy; open = false;
    } else break;
  }
  if (polygon && open) R.edge(lx, ly, sx, sy);
  if (polygon) R.fill();
}

static int road_width(uint8_t k, int z, uint8_t& color) {
  switch (k) {
    case K_HIGHWAY: color = 7; return z < 9 ? 1 : z < 12 ? 2 : z < 14 ? 3 : 4;
    case K_MAJOR: color = 6; return z >= 9 ? (z < 12 ? 1 : z < 14 ? 2 : 3) : 0;
    case K_MINOR: color = 5; return z >= 12 ? (z < 14 ? 1 : 2) : 0;
    case K_PATH: color = 4; return z >= 14 ? 1 : 0;
    case K_RAIL: color = 8; return z >= 11 ? 1 : 0;
  }
  return 0;
}

bool render(const uint8_t* data, size_t len, int z, uint8_t* i4, uint8_t* scratch) {
  memset(i4, 0, TILE_I4_BYTES);   // index 0 = land
  uint8_t* mask = scratch;
  uint8_t* vclass = scratch + MASK_BYTES;
  memset(mask, 0, MASK_BYTES);
  if (len == 0) return true;

  Layer layers[L_COUNT]; bool have[L_COUNT] = {};
  PB pb(data, data + len);
  uint32_t tag, wt;
  int nlayers = 0;
  while (pb.field(tag, wt)) {
    if (tag != 3 || wt != 2) { pb.skip(wt); continue; }
    PB lp = pb.sub();
    nlayers++;
    PB scan = lp;
    uint32_t t2, w2;
    while (scan.field(t2, w2)) {
      if (t2 == 1 && w2 == 2) {
        PB nm = scan.sub();
        for (int i = 0; i < L_COUNT; i++)
          if ((size_t)(nm.e - nm.p) == strlen(LAYER_NAMES[i]) && memcmp(nm.p, LAYER_NAMES[i], nm.e - nm.p) == 0) {
            layers[i].b = lp.p; layers[i].e = lp.e; have[i] = true;
          }
        break;
      }
      scan.skip(w2);
    }
  }
  if (pb.err || nlayers == 0) return false;

  Raster R; R.i4 = i4; R.mask = mask; R.ymin = 256; R.ymax = -1; R.xmin = 256; R.xmax = -1; R.width = 1;
  auto polys = [&](int li, uint8_t color, bool (*pred)(uint8_t kind, int z)) {
    if (!have[li]) return;
    Layer& L = layers[li];
    if (yield_fn) yield_fn();
    prepare(L, vclass);
    R.color = color;
    each_feature(L, vclass, [&](Feature& f) { if (f.type == 3 && pred(f.kind, z)) draw_geom(R, L, f.geom, true); });
  };
  // land use first, then water over it (mappack.py order)
  polys(L_LANDUSE, 14, [](uint8_t k, int z) { return k >= K_BUILT_FIRST && k <= K_BUILT_LAST && z >= 11; });
  polys(L_LANDUSE, 2, [](uint8_t k, int) { return k >= K_GREEN_FIRST && k <= K_GREEN_LAST; });
  polys(L_LANDCOVER, 2, [](uint8_t k, int) { return k == K_FOREST || k == K_WOOD || k == K_GRASSLAND || k == K_SCRUB; });
  polys(L_WATER, 1, [](uint8_t, int) { return true; });
  if (have[L_WATER] && z >= 11) {
    Layer& L = layers[L_WATER];
    prepare(L, vclass);
    R.color = 10;
    each_feature(L, vclass, [&](Feature& f) { if (f.type == 2) { R.width = f.kind == K_RIVER ? 2 : 1; draw_geom(R, L, f.geom, false); } });
  }
  if (z >= 14) polys(L_BUILDINGS, 3, [](uint8_t, int) { return true; });
  if (have[L_BOUNDARIES]) {
    Layer& L = layers[L_BOUNDARIES];
    prepare(L, vclass);
    R.color = 9; R.width = 1;
    each_feature(L, vclass, [&](Feature& f) {
      bool on = f.kind == K_COUNTRY || f.kind == K_REGION || f.kind == K_COUNTY || (z >= 12 && f.kind == K_LOCALITY);
      if (on && f.type >= 2) draw_geom(R, L, f.geom, false);
    });
  }
  if (have[L_ROADS]) {
    Layer& L = layers[L_ROADS];
    prepare(L, vclass);
    static const uint8_t order[5] = { K_PATH, K_RAIL, K_MINOR, K_MAJOR, K_HIGHWAY };
    for (int o = 0; o < 5; o++) {
      if (yield_fn) yield_fn();
      uint8_t color = 0;
      int w = road_width(order[o], z, color);
      if (!w) continue;
      R.color = color; R.width = w;
      each_feature(L, vclass, [&](Feature& f) { if (f.kind == order[o] && f.type >= 2) draw_geom(R, L, f.geom, false); });
    }
  }
  return true;
}

}  // namespace MSMvt
