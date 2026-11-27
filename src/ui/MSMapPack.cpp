#include "MSMapPack.h"
#include <Arduino.h>
#include <esp_partition.h>
#include <esp_heap_caps.h>
#include "esp32s3/rom/miniz.h"

static const uint32_t TILE_BYTES = 256 * 256 / 2;
static const uint32_t MAX_COMPRESSED = 40000;

static void* ps_alloc(size_t n) {
  void* p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  return p ? p : heap_caps_malloc(n, MALLOC_CAP_8BIT);
}

bool MSMapPack::open() {
  _ok = false;
  const esp_partition_t* part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, (esp_partition_subtype_t)0x40, "maps");
  if (!part) return false;
  _part = part;
  uint8_t h[256];
  if (esp_partition_read(part, 0, h, sizeof(h)) != ESP_OK) return false;
  if (memcmp(h, "MSMP", 4) != 0) return false;
  uint16_t version = h[4] | (h[5] << 8);
  if (version != 1 || h[10] != 1) return false;   // format 1 = I4 + raw deflate
  _zmin = h[8]; _zmax = h[9];
  memcpy(&_count, h + 12, 4);
  uint32_t index_off; memcpy(&index_off, h + 16, 4);
  int32_t lat, lon; memcpy(&lat, h + 24, 4); memcpy(&lon, h + 28, 4);
  _clat = lat / 1e6; _clon = lon / 1e6;
  _zdef = h[32];
  memcpy(_name, h + 36, 24); _name[24] = 0;
  memcpy(&_total, h + 60, 4);
  memcpy(_palette, h + 64, 64);
  if (_count <= 0 || _count > 200000 || _total > part->size) return false;

  if (_index) heap_caps_free(_index);
  _index = (uint32_t*) ps_alloc((size_t)_count * 12);
  if (!_inbuf) _inbuf = (uint8_t*) ps_alloc(MAX_COMPRESSED);
  if (!_inflater) _inflater = ps_alloc(sizeof(tinfl_decompressor));
  if (!_i4) _i4 = (uint8_t*) ps_alloc(TILE_BYTES);
  if (!_index || !_inbuf || !_inflater || !_i4) return false;
  for (int i = 0; i < 16; i++) {   // palette entries are blue, green, red, alpha
    uint8_t b = _palette[i * 4], g = _palette[i * 4 + 1], r = _palette[i * 4 + 2];
    _pal565[i] = ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
  }
  if (esp_partition_read(part, index_off, _index, (size_t)_count * 12) != ESP_OK) return false;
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

int MSMapPack::find(uint32_t key) const {
  int lo = 0, hi = _count - 1;
  while (lo <= hi) {
    int mid = (lo + hi) / 2;
    uint32_t k = _index[mid * 3];
    if (k == key) return mid;
    if (k < key) lo = mid + 1; else hi = mid - 1;
  }
  return -1;
}

int MSMapPack::get(int z, int x, int y, const lv_image_dsc_t** dsc) {
  if (!_ok || z < 0 || z > 14 || x < 0 || y < 0 || x >= (1 << z) || y >= (1 << z)) return -1;
  uint32_t key = ((uint32_t)z << 28) | ((uint32_t)x << 14) | (uint32_t)y;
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
  if (esp_partition_read((const esp_partition_t*)_part, off, _inbuf, len) != ESP_OK) return -1;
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
