// MeshSonar Firmware (GPL-3.0). What MeshCore's companion expects from a board, for the LilyGo T-Deck (see TDeckMSBoard.h).
#pragma once

#define RADIOLIB_STATIC_ONLY 1
#include <RadioLib.h>
#include <helpers/radiolib/RadioLibWrappers.h>
#include <helpers/radiolib/CustomSX1262Wrapper.h>
#include <TDeckMSBoard.h>
#include <helpers/AutoDiscoverRTCClock.h>
#include <helpers/SensorManager.h>
#include <helpers/sensors/EnvironmentSensorManager.h>
#include <helpers/ui/MomentaryButton.h>
#include <UITask.h>

extern TDeckMSBoard board;
extern WRAPPER_CLASS radio_driver;
extern AutoDiscoverRTCClock rtc_clock;
extern EnvironmentSensorManager sensors;
extern DISPLAY_CLASS display;
extern MomentaryButton user_btn;
extern UITask ui_task;

bool radio_init();
mesh::LocalIdentity radio_new_identity();

// GPS: a plain T-Deck has none. Looking for one takes 5 seconds at every start, so "none found" is remembered until
// the owner asks to look again (GPS page).
bool tdeck_gps_skipped();
void tdeck_gps_look_again();   // looks at the next start
