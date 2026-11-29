// Build-time stand-in for MeshCore's helpers/esp32/SerialBLEInterface.h (Bluedroid). scripts/ms_nimble.py puts this
// folder first on the include path of every file when MS_BLE_NIMBLE is defined, so MeshCore's unmodified
// examples/companion_radio/main.cpp, which declares "SerialBLEInterface bluetooth_interface;", gets the NimBLE interface
// (src/board/MSBleNimble.*) instead. The submodule is not edited; its Bluedroid SerialBLEInterface.cpp is left out of the build.
#pragma once
#include "MSBleNimble.h"
typedef MSBleNimble SerialBLEInterface;
