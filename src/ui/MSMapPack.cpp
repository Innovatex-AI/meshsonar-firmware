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

// cache slots are allocated on first use, only while this much PSRAM stays free afterwards
static const size_t SLOT_RESERVE = 160 * 1024;
static bool small_board() { return heap_caps_get_total_size(MALLOC_CAP_SPIRAM) <= 4 * 1024 * 1024; }   // the V4: 2 MB
static int slots_for_board() { return small_board() ? 6 : 12; }
// what an online tile of 160 KB and its drawing need, beside the cache: the 2 MB radio keeps it free past its 4th slot
static const size_t SMALL_RESERVE = 270 * 1024;

static void* ps_alloc(size_t n) {
  void* p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  return p ? p : heap_caps_malloc(n, MALLOC_CAP_8BIT);
}

static const char* SD_PACK = "/maps/map.msmp";

static File card_file;
void MSMapPack::closeFile() { if (card_file) { MSSd::lock(); card_file.close(); MSSd::unlock(); } }
bool MSMapPack::openCard(const char* path) {
  close();
  snprintf(_path, sizeof(_path), "%s", path);
  bool ok = open();
  if (!ok) { closeFile(); _path[0] = 0; }
  return ok;
}
bool MSMapPack::openBuiltIn() { close(); _path[0] = 0; return open(); }
// reads from the flash 'maps' partition, or from /maps/map.msmp on the microSD card (V4-R8 + Kit V2)
bool MSMapPack::readAt(uint32_t off, void* buf, uint32_t len) {
  if (!_sd) return esp_partition_read((const esp_partition_t*)_part, off, buf, len) == ESP_OK;
  fs::FS* f = MSSd::fs();
  if (!f) return false;
  MSSd::lock();
  if (!card_file) card_file = f->open(_path[0] ? _path : SD_PACK, FILE_READ);   // stays open: opening it for each tile costs more than the tile
  bool good = card_file && card_file.seek(off) && card_file.read((uint8_t*)buf, len) == (int)len;
  if (!good && card_file) card_file.close();
  MSSd::unlock();
  return good;
  File file = f->open(SD_PACK, FILE_READ);
  bool ok = file && file.seek(off) && file.read((uint8_t*)buf, len) == (int)len;
  if (file) file.close();
  MSSd::unlock();
  return ok;
}

bool MSMapPack::open() {
  closeFile();
  _ok = false;
  uint8_t h[256];
  MSMapIndex::Header hd;
  const esp_partition_t* part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, (esp_partition_subtype_t)0x40, "maps");
  bool found = false;
  if (_path[0]) part = nullptr;   // the file openCard() asked for, nothing else
  const char* SD_PACK = _path[0] ? _path : ::SD_PACK;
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
  if (!_index || !_inbuf || !_inflater) return false;
  MSMapIndex::palette565(_palette, _pal565);
  if (!readAt(hd.index_off, _index, (size_t)_count * 12)) return false;
  _pal_set = true;
  _nslots = slots_for_board();
  for (int i = 0; i < SLOTS; i++) { _slots[i].key = 0xFFFFFFFF; _slots[i].used = 0; }
  if (!ensureSlot(0)) return false;   // at least one; the rest come as tiles are needed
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

// allocates a slot's 32 KB buffer while PSRAM allows (slot 0 always, when memory exists at all)
bool MSMapPack::ensureSlot(int i) {
  if (i >= _nslots) return false;
  Slot& s = _slots[i];
  if (s.buf) return true;
  if (small_board() && !_arena) {
    for (int n = 4; n >= 2 && !_arena; n--)
      if (heap_caps_get_free_size(MALLOC_CAP_SPIRAM) >= SLOT_RESERVE + n * TILE_BYTES) { _arena = (uint8_t*) heap_caps_malloc(n * TILE_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); if (_arena) _arena_n = n; }
  }
  if (i < _arena_n) { s.buf = _arena + i * TILE_BYTES; s.key = 0xFFFFFFFF; s.used = 0; return true; }
  if (i > 0 && heap_caps_get_free_size(MALLOC_CAP_SPIRAM) < (small_board() && i >= 4 ? SMALL_RESERVE : SLOT_RESERVE) + TILE_BYTES) return false;
  s.buf = (uint8_t*) ps_alloc(TILE_BYTES);
  if (!s.buf) return false;
  s.key = 0xFFFFFFFF; s.used = 0;
  return true;
}

void MSMapPack::freeCache() {
  for (int i = 0; i < SLOTS; i++) { if (_slots[i].buf && i >= _arena_n) heap_caps_free(_slots[i].buf); _slots[i] = { 0xFFFFFFFF, 0, nullptr }; }
  if (_arena) heap_caps_free(_arena);
  _arena = nullptr; _arena_n = 0;
}

int MSMapPack::slotCount() const { int n = 0; for (int i = 0; i < SLOTS; i++) if (_slots[i].buf) n++; return n; }

// an empty slot (allocated now if memory allows), else the least recently used one
int MSMapPack::victim() const {
  MSMapPack* self = const_cast<MSMapPack*>(this);
  for (int i = 0; i < _nslots; i++) if (_slots[i].buf && _slots[i].key == 0xFFFFFFFF) return i;
  for (int i = 0; i < _nslots; i++) if (!_slots[i].buf && self->ensureSlot(i)) return i;
  int v = -1;
  for (int i = 0; i < _nslots; i++) if (_slots[i].buf && (v < 0 || _slots[i].used < _slots[v].used)) v = i;
  return v;
}

bool MSMapPack::cached(int z, int x, int y) const {
  uint32_t key = keyOf(z, x, y);
  for (int i = 0; i < _nslots; i++) if (_slots[i].buf && _slots[i].key == key) return true;
  return false;
}

bool MSMapPack::putI4(int z, int x, int y, const uint8_t* i4) {
  if (z < 0 || z > 14 || x < 0 || y < 0 || x >= (1 << z) || y >= (1 << z)) return false;
  if (!_pal_set) { memcpy(_pal565, MSMvt::PALETTE565, sizeof(_pal565)); _pal_set = true; }
  if (!_ok) _nslots = slots_for_board();
  uint32_t key = keyOf(z, x, y);
  int v = -1;
  for (int i = 0; i < _nslots; i++) if (_slots[i].buf && _slots[i].key == key) v = i;
  if (v < 0) v = victim();
  if (v < 0) return false;
  Slot& s = _slots[v];
  memcpy(s.buf, i4, TILE_BYTES);
  s.key = key; s.used = ++_tick;
  return true;
}

int MSMapPack::get(int z, int x, int y, const uint8_t** i4) {
  if (z < 0 || z > 14 || x < 0 || y < 0 || x >= (1 << z) || y >= (1 << z)) return -1;
  uint32_t key = keyOf(z, x, y);
  _tick++;
  for (int i = 0; i < SLOTS; i++) {
    if (_slots[i].buf && _slots[i].key == key) { _slots[i].used = _tick; *i4 = _slots[i].buf; return 1; }
  }
  if (!_ok) return -1;
  int idx = find(key);
  if (idx < 0) return -1;
  if (z >= _hide) return -1;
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
  tinfl_status st = tinfl_decompress(d, _inbuf, &in_bytes, s.buf, s.buf, &out_bytes, TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
  if (st != TINFL_STATUS_DONE || out_bytes != TILE_BYTES) { s.key = 0xFFFFFFFF; return -1; }
  s.key = key; s.used = _tick;
  *i4 = s.buf;
  return 1;
}
