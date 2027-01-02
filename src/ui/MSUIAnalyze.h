// MeshSonar Firmware (GPL-3.0). T-Deck: what Analyze and the tool pages open in each other.
#pragma once
#ifdef MS_TDECK_UI
#include <stdint.h>
namespace MSUI {
enum AView { AV_COVERAGE, AV_REPEATERS, AV_LINKS, AV_TRAFFIC, AV_RADIO, AV_MINE, AV_IDS, AV_COUNT };
void analyze_open(int view);
bool body_empty();
enum Tool2 { T2_LINK, T2_WAY, T2_FILES, T2_BACKUP, T2_VOICE, T2_COUNT };
void tool2_open(int mode);                 // MSUITools2.cpp
void linktest_open(const uint8_t* pub);    // the link test with this contact chosen
void tool2_loop(uint32_t now);             // link test, voice notes, backup steps
int waypoint_count();
void sos_go();                             // MSUISos.cpp: as a press on the SOS tile
}
#endif
