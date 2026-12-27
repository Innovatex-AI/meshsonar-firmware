// MeshSonar Firmware (GPL-3.0). MeshCore's board objects for the Elecrow ThinkNode M9 (both hardware versions). MeshCore's
// own variants/thinknode_m9 knows only the older GPS wiring, so this folder takes its place.
#pragma once
#define RADIOLIB_STATIC_ONLY 1
#include <RadioLib.h>
#include <esp_random.h>
#include "M9Board.h"
#include <helpers/AutoDiscoverRTCClock.h>
#include <helpers/SensorManager.h>
#include <helpers/radiolib/CustomLR1110Wrapper.h>
#include <helpers/radiolib/RadioLibWrappers.h>
#include <helpers/sensors/EnvironmentSensorManager.h>
#include <UITask.h>

// the channel scan reads the settings back (src/ui/MSRfTools.cpp); RadioLib keeps them protected on this chip
class M9LR1110 : public CustomLR1110 {
public:
  M9LR1110(Module* m) : CustomLR1110(m) { }
  using LRxxxx::freqMHz; using LRxxxx::bandwidthKhz; using LRxxxx::spreadingFactor; using LRxxxx::codingRate;
};

// MeshCore's LR1110 wrapper with one change. Its receiver reset puts the chip to sleep, which also switches off the clock
// the chip feeds (DIO3); on the M9 the clock and the DC-DC supply are set again before calibrating (as wadamesh does).
class M9LR1110Wrapper : public CustomLR1110Wrapper {
public:
  M9LR1110Wrapper(CustomLR1110& radio, mesh::MainBoard& board) : CustomLR1110Wrapper(radio, board) { }
  uint32_t getRngSeed() { return esp_random() & 0x7FFFFFFFu; }
  void doResetAGC() override;
};

extern M9Board board;
extern RADIO_CLASS radio;
extern WRAPPER_CLASS radio_driver;
extern AutoDiscoverRTCClock rtc_clock;
extern EnvironmentSensorManager sensors;
extern DISPLAY_CLASS display;
extern UITask ui_task;
extern M9GpsDriver gps_driver;

bool radio_init();
mesh::LocalIdentity radio_new_identity();
void board_facts(char* out, size_t n, int which);   // Device info: 0 keyboard, 1 GPS, 2 radio chip
int radio_chip_firmware();   // the LR1110's own firmware, 0x0401 = 4.1; 0 = not read. It is never updated from here
