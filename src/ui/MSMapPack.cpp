#include "MSMapPack.h"
#include <Arduino.h>
#include <esp_partition.h>
#include <esp_heap_caps.h>
#include "esp32s3/rom/miniz.h"
#include "MSMvt.h"
#include "MSMapIndex.h"
#include "MSSd.h"
#include <FS.h>

static const uint32_t TILE_BYTES = 256 * 256 / 2;
static const uint32_t MAX_COMPRESSED = 40000;

// without a pack, online tiles get cache slots only while this much PSRAM stays free afterwards
static const size_t SLOT_RESERVE = 200 * 1024;

static void* ps_alloc(size_t n) {
  void* p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  return p ? p : heap_caps_malloc(n, MALLOC_CAP_8BIT);
}

static const char* SD_PACK = "/maps/map.msmp";

// reads from the flash 'maps' partition, or from /maps/map.msmp on the microSD card (V4-R8 + Kit V2)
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
  _pal_set = true;
  for (int i = 0; i < SLOTS; i++) {
    _slots[i].key = 0xFFFFFFFF; _slots[i].used = 0;
    if (!_slots[i].buf) _slots[i].buf = (uint8_t*) ps_alloc(256 * 256 * 2);
    if (!_slots[i].buf) return false;
    ensureSlot(i);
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

// fills in the image descriptor of a slot whose buffer exists; allocates the buffer (no pack) while PSRAM allows
bool MSMapPack::ensureSlot(int i) {
  Slot& s = _slots[i];
  if (!s.buf) {
    if (heap_caps_get_free_size(MALLOC_CAP_SPIRAM) < SLOT_RESERVE + 256 * 256 * 2) return false;
    s.buf = (uint8_t*) heap_caps_malloc(256 * 256 * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s.buf) return false;
    s.key = 0xFFFFFFFF; s.used = 0;
  }
  if (s.dsc.data != s.buf) {
    memset(&s.dsc, 0, sizeof(lv_image_dsc_t));
    s.dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    s.dsc.header.cf = LV_COLOR_FORMAT_RGB565;   // expanded once here so LVGL never converts per frame
    s.dsc.header.w = 256;
    s.dsc.header.h = 256;
    s.dsc.header.stride = 512;
    s.dsc.data_size = 256 * 256 * 2;
    s.dsc.data = s.buf;
  }
  return true;
}

int MSMapPack::slotCount() const { int n = 0; for (int i = 0; i < SLOTS; i++) if (_slots[i].buf) n++; return n; }

int MSMapPack::victim() const {
  int v = -1;
  for (int i = 0; i < SLOTS; i++) if (_slots[i].buf && (v < 0 || _slots[i].used < _slots[v].used)) v = i;
  return v;
}

bool MSMapPack::cached(int z, int x, int y) const {
  uint32_t key = keyOf(z, x, y);
  for (int i = 0; i < SLOTS; i++) if (_slots[i].buf && _slots[i].key == key) return true;
  return false;
}

bool MSMapPack::putI4(int z, int x, int y, const uint8_t* i4) {
  if (z < 0 || z > 14 || x < 0 || y < 0 || x >= (1 << z) || y >= (1 << z)) return false;
  if (!_pal_set) { memcpy(_pal565, MSMvt::PALETTE565, sizeof(_pal565)); _pal_set = true; }
  uint32_t key = keyOf(z, x, y);
  int v = -1;
  for (int i = 0; i < SLOTS; i++) if (_slots[i].buf && _slots[i].key == key) v = i;
  if (v < 0) for (int i = 0; i < SLOTS && v < 0; i++) if (!_slots[i].buf && ensureSlot(i)) v = i;   // grow first
  if (v < 0) v = victim();
  if (v < 0) return false;
  Slot& s = _slots[v];
  uint16_t* px = (uint16_t*) s.buf;
  for (uint32_t i = 0; i < TILE_BYTES; i++) {
    uint8_t b = i4[i];
    px[2 * i] = _pal565[b >> 4];
    px[2 * i + 1] = _pal565[b & 0x0F];
  }
  s.key = key; s.used = ++_tick;
  lv_image_cache_drop(&s.dsc);
  return true;
}

int MSMapPack::get(int z, int x, int y, const lv_image_dsc_t** dsc) {
  if (z < 0 || z > 14 || x < 0 || y < 0 || x >= (1 << z) || y >= (1 << z)) return -1;
  uint32_t key = keyOf(z, x, y);
  _tick++;
  for (int i = 0; i < SLOTS; i++) {
    if (_slots[i].buf && _slots[i].key == key) { _slots[i].used = _tick; *dsc = &_slots[i].dsc; return 1; }
  }
  if (!_ok) return -1;
  int idx = find(key);
  if (idx < 0) return -1;
  uint32_t off = _index[idx * 3 + 1], len = _index[idx * 3 + 2];
  if (len == 0) return 0;
  if (len > MAX_COMPRESSED) return -1;

  int vi = victim();
  if (vi < 0) return -1;
  Slot& s = _slots[vi];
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
