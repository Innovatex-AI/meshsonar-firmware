// MeshSonar Firmware (GPL-3.0). See MSFsNames.h.
#include "MSFsNames.h"
#include <Arduino.h>
#include <dirent.h>

// Names are kept as hashes. A removed file may stay in the list and two names may share a hash: both only mean that SPIFFS
// is asked as before. A file that exists is never missing from it: every new name passes through the two calls below.
static const int ROOM = 256;
static uint32_t s_names[ROOM];
static int s_count = 0;
static volatile bool s_ready = false, s_full = false;
static uint32_t s_skipped = 0, s_asked = 0, s_asked_us = 0;

static uint32_t hash_of(const char* n) {
  if (*n == '/') n++;
  uint32_t h = 2166136261u;
  for (; *n; n++) h = (h ^ (uint8_t)*n) * 16777619u;
  return h;
}
static bool known(uint32_t h) { for (int i = 0; i < s_count; i++) if (s_names[i] == h) return true; return false; }
static void add(const char* n) {
  uint32_t h = hash_of(n);
  if (known(h)) return;
  if (s_count >= ROOM) { s_full = true; return; }
  s_names[s_count++] = h;
}

// All three run under the lock of the file system (platformio.ini, --wrap).
extern "C" {
  static const int32_t NOT_FOUND = -10002;   // SPIFFS_ERR_NOT_FOUND
  int32_t __real_spiffs_object_find_object_index_header_by_name(void* fs, const uint8_t* name, uint16_t* pix);
  int32_t __wrap_spiffs_object_find_object_index_header_by_name(void* fs, const uint8_t* name, uint16_t* pix) {
    if (s_ready && !s_full && !known(hash_of((const char*)name))) { s_skipped++; return NOT_FOUND; }
    uint32_t t0 = micros();
    int32_t r = __real_spiffs_object_find_object_index_header_by_name(fs, name, pix);
    s_asked++; s_asked_us += micros() - t0;
    return r;
  }
  int32_t __real_spiffs_object_create(void* fs, uint16_t id, const uint8_t* name, const uint8_t* meta, uint8_t type, uint16_t* pix);
  int32_t __wrap_spiffs_object_create(void* fs, uint16_t id, const uint8_t* name, const uint8_t* meta, uint8_t type, uint16_t* pix) {
    if (name) add((const char*)name);
    return __real_spiffs_object_create(fs, id, name, meta, type, pix);
  }
  int32_t __real_spiffs_object_update_index_hdr(void* fs, void* fd, uint16_t id, uint16_t hdr, uint8_t* data, const uint8_t* name, const uint8_t* meta, uint32_t size, uint16_t* pix);
  int32_t __wrap_spiffs_object_update_index_hdr(void* fs, void* fd, uint16_t id, uint16_t hdr, uint8_t* data, const uint8_t* name, const uint8_t* meta, uint32_t size, uint16_t* pix) {
    if (name) add((const char*)name);        // a rename
    return __real_spiffs_object_update_index_hdr(fs, fd, id, hdr, data, name, meta, size, pix);
  }
}

namespace MSFsNames {

void begin() {
  if (s_ready) return;
  DIR* d = opendir("/spiffs");
  if (!d) return;
  while (struct dirent* e = readdir(d)) add(e->d_name);
  closedir(d);
  s_ready = true;
}

void report(Print& out) {
  out.printf("PROF files: %d names, %lu lookups skipped, %lu made in %lu ms\n", s_count, (unsigned long)s_skipped,
             (unsigned long)s_asked, (unsigned long)(s_asked_us / 1000));
}

}
