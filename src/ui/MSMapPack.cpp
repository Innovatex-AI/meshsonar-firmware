#include "MSMapPack.h"
#include <Arduino.h>
#include <esp_partition.h>
#include <esp_heap_caps.h>
#include "esp32s3/rom/miniz.h"
#include "MSMapIndex.h"
#include "MSSd.h"
#include <FS.h>

static const uint32_t TILE_BYTES = 256 * 256 / 2;
static const uint32_t MAX_COMPRESSED = 40000;

static void* ps_alloc(size_t n) {
  void* p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  return p ? p : heap_caps_malloc(n, MALLOC_CAP_8BIT);
}

static const char* SD_PACK = "/maps/map.msmp";

bool MSMapPack::readAt(uint32_t off, void* buf, uint32_t len) {
  if (!_sd) return esp_partition_read((const esp_partition_t*)_part, off, buf, len) == ESP_OK;
  fs::FS* f = MSSd::fs();
  if (!f) return false;
  MSSd::lock();
  File file = f->open(SD_PACK, FILE_READ);
  bool ok = file && file.seek(off) && file.read((uint8_t*)buf, len) == (int)len;
  if (file) file.close();
  MSSd::unlock();
  return ok;
}

bool MSMapPack::open() {
  _ok = false;
  uint8_t h[256];
  MSMapIndex::Header hd;
  const esp_partition_t* part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, (esp_partition_subtype_t)0x40, "maps");
  bool found = false;
  if (part) {
    _part = part; _sd = false;
    found = readAt(0, h, sizeof(h)) && MSMapIndex::parseHeader(h, part->size, hd);
  }
  if (!found && MSSd::mounted()) {   // no pack in flash: try the card
    fs::FS* f = MSSd::fs();
    MSSd::lock();
    File file = f->open(SD_PACK, FILE_READ);
    uint32_t size = file ? file.size() : 0;
    if (file) file.close();
    MSSd::unlock();
    _sd = true;
    found = size >= 256 && readAt(0, h, sizeof(h)) && MSMapIndex::parseHeader(h, size, hd);
    if (!found) _sd = false;
  }
  if (!found || !MSMapIndex::indexFits(hd)) return false;
  _zmin = hd.zmin; _zmax = hd.zmax; _zdef = hd.zdef; _count = hd.count; _total = hd.total;
  _clat = hd.lat; _clon = hd.lon;
  memcpy(_name, hd.name, sizeof(_name));
  memcpy(_palette, hd.palette, 64);

  if (_index) heap_caps_free(_index);
  _index = (uint32_t*) ps_alloc((size_t)_count * 12);
  if (!_inbuf) _inbuf = (uint8_t*) ps_alloc(MAX_COMPRESSED);
  if (!_inflater) _inflater = ps_alloc(sizeof(tinfl_decompressor));
  if (!_i4) _i4 = (uint8_t*) ps_alloc(TILE_BYTES);
  if (!_index || !_inbuf || !_inflater || !_i4) return false;
  MSMapIndex::palette565(_palette, _pal565);
  if (!readAt(hd.index_off, _index, (size_t)_count * 12)) return false;
  for (int i = 0; i < SLOTS; i++) {
    _slots[i].key = 0xFFFFFFFF; _slots[i].used = 0;
    if (!_slots[i].buf) _slots[i].buf = (uint8_t*) ps_alloc(256 * 256 * 2);
    if (!_slots[i].buf) return false;
    memset(&_slots[i].dsc, 0, sizeof(lv_image_dsc_t));
    _slots[i].dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    _slots[i].dsc.header.cf = LV_COLOR_FORMAT_RGB565;   // expanded once here so LVGL never converts per frame
    _slots[i].dsc.header.w = 256;
    _slots[i].dsc.header.h = 256;
    _slots[i].dsc.header.stride = 512;
    _slots[i].dsc.data_size = 256 * 256 * 2;
    _slots[i].dsc.data = _slots[i].buf;
  }
  _ok = true;
  return true;
}

int MSMapPack::find(uint32_t key) const { return MSMapIndex::find(_index, _count, key); }
int MSMapPack::get(int z, int x, int y, const lv_image_dsc_t** dsc) {
  if (!_ok || !MSMapIndex::validTile(z, x, y)) return -1;
  uint32_t key = MSMapIndex::key(z, x, y);
  _tick++;
  for (int i = 0; i < SLOTS; i++) {
    if (_slots[i].key == key) { _slots[i].used = _tick; *dsc = &_slots[i].dsc; return 1; }
  }
  int idx = find(key);
  if (idx < 0) return -1;
  uint32_t off = _index[idx * 3 + 1], len = _index[idx * 3 + 2];
  if (len == 0) return 0;
  if (len > MAX_COMPRESSED) return -1;

  int victim = 0;
  for (int i = 1; i < SLOTS; i++) if (_slots[i].used < _slots[victim].used) victim = i;
  Slot& s = _slots[victim];
  if (!readAt(off, _inbuf, len)) return -1;
  tinfl_decompressor* d = (tinfl_decompressor*)_inflater;
  tinfl_init(d);
  size_t in_bytes = len, out_bytes = TILE_BYTES;
  tinfl_status st = tinfl_decompress(d, _inbuf, &in_bytes, _i4, _i4, &out_bytes, TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
  if (st != TINFL_STATUS_DONE || out_bytes != TILE_BYTES) { s.key = 0xFFFFFFFF; return -1; }
  uint16_t* px = (uint16_t*) s.buf;
  for (uint32_t i = 0; i < TILE_BYTES; i++) {   // left pixel in the high nibble
    uint8_t v = _i4[i];
    px[2 * i] = _pal565[v >> 4];
    px[2 * i + 1] = _pal565[v & 0x0F];
  }
  s.key = key; s.used = _tick;
  lv_image_cache_drop(&s.dsc);
  *dsc = &s.dsc;
  return 1;
}
