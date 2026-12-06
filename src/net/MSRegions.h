// MeshSonar region table kept on the radio, so a record's region is decided when it is heard, with no network
// (plan/research/C-store-forward-handoff.md 3.2). Rows (code + box) are collected while MSNetStats streams
// /v1/regions over Wi-Fi, saved to SPIFFS /msregions.bin and loaded at boot. Lookup: the smallest box holding the
// point; else the smallest box within the one 0.2 degree margin; else none.
#pragma once
#include <stdint.h>

namespace MSRegions {
  static const float MARGIN = 0.2f;
  void begin();                                         // load the saved table (setup)
  int  count();
  uint32_t savedAt();                                   // UTC seconds of the saved table, 0 = none
  bool lookup(double lat, double lon, char code[4], float bbox[4] = nullptr);
  // collecting a new table (MSNetStats fetch task): begin, add every row, then commit (swaps it in and saves it)
  void collectBegin();
  void collectAdd(const char* code, const float bbox[4]);
  void collectCommit(uint32_t now_utc);
}
