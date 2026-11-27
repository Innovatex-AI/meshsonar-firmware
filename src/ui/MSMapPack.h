// Offline map pack reader. The pack lives in the 'maps' flash partition (see partitions_meshsonar_16MB.csv) and is
// built by tools/mappack.py: 256x256 tiles, 4-bit palette, raw deflate, sorted index of (z,x,y) keys.
// Tiles are expanded once to RGB565 into a 9-tile PSRAM cache. With a microSD card (Kit V2, MS_HAS_SD) a pack stored as
// /maps/map.msmp on the card is used when the partition holds none. Header and index parsing: MSMapIndex (unit-tested).
#pragma once
#include <stdint.h>
#include <lvgl.h>

class MSMapPack {
public:
  bool open();
  void close() { _ok = false; for (int i = 0; i < SLOTS; i++) _slots[i].key = 0xFFFFFFFF; }
  bool isOpen() const { return _ok; }
  int  minZoom() const { return _zmin; }
  int  maxZoom() const { return _zmax; }
  int  defaultZoom() const { return _zdef; }
  double centerLat() const { return _clat; }
  double centerLon() const { return _clon; }
  const char* name() const { return _name; }
  int  tileCount() const { return _count; }
  uint32_t bytes() const { return _total; }
  bool fromCard() const { return _sd; }

  // 1 = tile present (dsc filled), 0 = tile present but empty land (draw background), -1 = not in pack
  // (tiles put with putI4 are found here too while they stay in the cache)
  int get(int z, int x, int y, const lv_image_dsc_t** dsc);
  // a tile from elsewhere (online basemap) in the pack's I4 format: expanded into the RGB565 cache.
  // Works without a pack: cache slots are then allocated on first use while PSRAM allows (false if none).
  bool putI4(int z, int x, int y, const uint8_t* i4);
  bool cached(int z, int x, int y) const;   // in the RGB565 cache right now
  int  slotCount() const;                   // cache slots allocated

private:
  bool _ok = false;
  const void* _part = nullptr;
  bool _sd = false;              // reading /maps/map.msmp on the microSD card
  bool readAt(uint32_t off, void* buf, uint32_t len);
  int _zmin = 0, _zmax = 0, _zdef = 12, _count = 0;
  uint32_t _total = 0;
  double _clat = 0, _clon = 0;
  char _name[25] = "";
  uint8_t _palette[64];
  uint32_t* _index = nullptr;    // 3 words per tile: key, offset, length
  uint8_t* _inbuf = nullptr;
  uint8_t* _i4 = nullptr;
  uint16_t _pal565[16];
  bool _pal_set = false;
  void* _inflater = nullptr;

  struct Slot { uint32_t key; uint32_t used; uint8_t* buf; lv_image_dsc_t dsc; };
  static const int SLOTS = 6;   // the screen shows at most 3 x 2 tiles of 256 px (320x240 either way up)
  Slot _slots[SLOTS];
  uint32_t _tick = 0;

  int find(uint32_t key) const;
  bool ensureSlot(int i);
  int  victim() const;
  static uint32_t keyOf(int z, int x, int y) { return ((uint32_t)z << 28) | ((uint32_t)x << 14) | (uint32_t)y; }
};
