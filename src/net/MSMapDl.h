// Offline map packs over Wi-Fi (Settings > Device > Updates > Offline map). docs/map-packs.md.
//
// The list of MeshSonar's US region packs is https://meshsonar.com/firmware/maps/index.txt (tools/regionpacks.py), one
// region per line: slug|name|lat|lon|west|south|east|north|size|sha256|file. The radio suggests a region (its MeshSonar
// region if that has a pack, else the one its GPS or set position is in, else the nearest), the owner taps Download, and
// the pack is streamed into the 'maps' flash partition: the first 4 KB (the header) is written last, only after the
// SHA-256 matched, so a broken download never leaves a pack that looks valid. While it writes, MSWeb::busy() is true
// (the map closes the pack); when it ends, MSWeb::takePackChanged() makes the map open the new one.
// One background HTTPS job at a time (MSNetGate); the task exists only while it works.
#pragma once
#include <Arduino.h>

namespace MSMapDl {
  struct Region {
    char slug[12];
    char name[28];
    float lat, lon, w, s, e, n;
    uint32_t size;
    char sha[65];
    char file[40];
  };
  enum State { IDLE = 0, LISTING, DOWNLOADING };

  bool fetchList();                 // starts loading the list (Wi-Fi needed); false with lastResult() set if it cannot start
  bool listReady();                 // the list is loaded
  int  count();
  const Region* at(int i);
  // the region to offer: the radio's MeshSonar region (MSMapNet) if listed, else by position (has_pos); -1 if none.
  // why: "your MeshSonar region", "you are in it", "nearest, 40 km" ...
  int  suggest(bool has_pos, double lat, double lon, char* why, size_t n);
  float distanceKm(int i, double lat, double lon);   // to the region's box (0 inside it)
  bool install(int i);              // starts the download into the maps partition
  State state();
  bool busy();                      // writing the maps partition (the map must not read it)
  bool working();                   // listing or downloading
  int  progress();                  // 0..100 while downloading
  const char* stateText();
  const char* lastResult();
  bool takeChanged();               // once after a download ended (good or not): the pack must be reopened
  // the pack in the partition now: false if none (or busy)
  bool current(char* name, size_t n, uint32_t& bytes);
  void consoleStatus();             // serial "mapdl"
}
