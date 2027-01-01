// MeshSonar Firmware (GPL-3.0). T-Deck: the map packs on the card (/meshsonar/maps/*.msmp) and the one in the radio, and which of them
// the map shows. By itself it picks the pack that covers where you are; the person can pick one and keep it.
#pragma once
#ifdef MS_TDECK_UI
#include <stdint.h>

namespace MSMapLib {
struct Pack { char file[40]; char slug[12]; char name[25]; uint32_t bytes; float lat, lon, w, s, e, n; };
void loop(uint32_t now);                  // UI loop: reads the folder one file at a time
bool scanning(); void rescan();
int  count(); const Pack* pack(int i);
int  bySlug(const char* slug);            // -1 = not on the card
uint32_t version();                       // changes with the list
bool remove(int i);                       // deletes the file
// the choice: automatic, or one file ("" = the pack in the radio)
bool automatic(); void setAutomatic(); void choose(const char* file); const char* chosen();
// the pack the map should show now: a number, or BUILT_IN. have_pos: lat and lon are where the radio really is
static const int BUILT_IN = -1;
int  want(bool have_pos, double lat, double lon, const char* region, const char* now_open, bool built_in_ok, double blat, double blon);
void path(int i, char* out, int n);
}
#endif
