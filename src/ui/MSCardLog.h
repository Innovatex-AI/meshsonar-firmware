// MeshSonar Firmware (GPL-3.0). T-Deck: what the radio keeps on the memory card by itself, each with its own switch (Tools > Files):
//   packets   /meshsonar/packets/2027-01-31.csv   every packet heard: time, type, route, hops, SNR, RSSI, bytes
//   messages  /meshsonar/messages/2027-01.csv     every chat message in and out (plain text; never a node's command line)
//   drives    /meshsonar/drives/drive-....csv + .gpx   when a drive ends; the home zone stays out, as in every export
// Nothing is sent anywhere. Rows wait in PSRAM and go to the card together, every few seconds, from the screens' loop.
#pragma once
#ifdef MS_TDECK_UI
#include <stdint.h>
struct MSMessage;
namespace MSCardLog {
enum What : uint8_t { PACKETS = 1, MESSAGES = 2, DRIVES = 4 };
bool on(What w);
void set(What w, bool on);
void message(const MSMessage& m);
void loop(uint32_t now);
void console();                 // serial "cardlog"
}
#endif
