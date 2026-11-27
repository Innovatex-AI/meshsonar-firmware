// On-device renderer for MeshSonar basemap tiles (Mapbox Vector Tile protobuf, Protomaps layers) into the same
// 256x256 4-bit palette tile that tools/mappack.py builds for the offline pack: same palette, same layers, same
// draw order and line widths. Place names are not drawn (no text rasteriser on the device); markers carry names.
#pragma once
#include <stdint.h>
#include <stddef.h>

namespace MSMvt {
  static const size_t TILE_I4_BYTES = 256 * 256 / 2;   // left pixel in the high nibble (LVGL I4 order)
  size_t scratchBytes();                                 // working memory render() needs (PSRAM is fine)
  // data/len: the raw .mvt bytes; z: tile zoom (styles depend on it). i4 receives the tile. false = not a valid tile.
  bool render(const uint8_t* data, size_t len, int z, uint8_t* i4, uint8_t* scratch);
  // the MeshSonar dark map palette in RGB565 (index 0 = land), shared with the offline pack
  extern const uint16_t PALETTE565[16];
  extern void (*yield_fn)();   // called between layer passes (a long render lets other tasks run)
}
