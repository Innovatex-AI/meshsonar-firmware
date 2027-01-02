// Offline map pack reader. The pack lives in the 'maps' flash partition (see partitions_meshsonar_16MB.csv) and is
// built by tools/mappack.py: 256x256 tiles, 4-bit palette, raw deflate, sorted index of (z,x,y) keys.
// Tiles stay in the pack's 4-bit form (32 KB each) in a PSRAM cache: 12 on boards with 8 MB PSRAM, 6 with 2 MB; the
// map screen draws the visible part straight into one screen-sized RGB565 buffer (MSUIMap compose_tiles). With a microSD card (Kit V2, MS_HAS_SD) a pack stored as
// /maps/map.msmp on the card is used when the partition holds none. Header and index parsing: MSMapIndex (unit-tested).
#pragma once
#include <stdint.h>
#include <lvgl.h>

class MSMapPack {
public:
  bool open();
  bool openCard(const char* path);          // a pack file on the card, read straight from it (MSMapLib); false = no such pack
  bool openBuiltIn();                       // the pack in the radio's own map space
  const char* cardPath() const { return _sd ? _path : ""; }
  void dropTiles() { for (int i = 0; i < SLOTS; i++) _slots[i].key = 0xFFFFFFFF; }
  void onlineFrom(int z) { _hide = z; }     // tiles of this zoom and closer come from MeshSonar, not from the pack (99 = all from the pack)
  void close() {
    closeFile();
    _ok = false; for (int i = 0; i < SLOTS; i++) _slots[i].key = 0xFFFFFFFF; }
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

  // 1 = tile present (*i4: 256x256, 4 bits a pixel, left pixel in the high nibble, 128 bytes a row), 0 = tile present
  // but empty land (draw background), -1 = not in pack. Tiles put with putI4 are found here too while cached.
  // The pointer stays valid until the next get() or putI4().
  int get(int z, int x, int y, const uint8_t** i4);
  // a tile from elsewhere (online basemap) in the pack's I4 format, copied into the cache.
  // Works without a pack: cache slots are then allocated on first use while PSRAM allows (false if none).
  bool putI4(int z, int x, int y, const uint8_t* i4);
  bool cached(int z, int x, int y) const;   // in the cache right now
  // the pack itself holds a drawn tile here (pack tiles carry place names; online tiles do not)
  bool packHas(int z, int x, int y) const { return _ok && z >= 0 && z <= 14 &&
    z < _hide &&
    find(keyOf(z, x, y)) >= 0; }
  // gives the tile cache back (a radio with 2 MB PSRAM, when no map is shown); it fills again when a map opens
  void freeCache();
  int  slotCount() const;                   // cache slots allocated
  const uint16_t* pal565() const { return _pal565; }   // RGB565 colour of each 4-bit index

private:
  bool _ok = false;
  const void* _part = nullptr;
  bool _sd = false;              // reading /maps/map.msmp on the microSD card
  bool readAt(uint32_t off, void* buf, uint32_t len);
  char _path[64] = ""; int _hide = 99;
  void closeFile();
  int _zmin = 0, _zmax = 0, _zdef = 12, _count = 0;
  uint32_t _total = 0;
  double _clat = 0, _clon = 0;
  char _name[25] = "";
  uint8_t _palette[64];
  uint32_t* _index = nullptr;    // 3 words per tile: key, offset, length
  uint8_t* _inbuf = nullptr;
  uint16_t _pal565[16];
  bool _pal_set = false;
  void* _inflater = nullptr;

  struct Slot { uint32_t key; uint32_t used; uint8_t* buf; };   // buf: 32 KB of I4
  static const int SLOTS = 12;   // the screen shows at most 3 x 2 tiles of 256 px; the rest keeps panning smooth
  Slot _slots[SLOTS] = {};
  int _nslots = 6;               // slots this board may use (set from the PSRAM size on open/first use)
  uint32_t _tick = 0;
  uint8_t* _arena = nullptr; int _arena_n = 0;   // the first slots in one piece, so giving them back leaves one large block

  int find(uint32_t key) const;
  bool ensureSlot(int i);
  int  victim() const;
  static uint32_t keyOf(int z, int x, int y) { return ((uint32_t)z << 28) | ((uint32_t)x << 14) | (uint32_t)y; }
};
