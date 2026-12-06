// MeshSonar firmware identity, force-included into every source file (platformio.ini [ms_base] "-include").
//
// How an app tells a MeshSonar radio from a stock MeshCore radio WITHOUT patching MeshCore:
//  - MeshCore's companion code sends FIRMWARE_VERSION in the DEVICE_INFO reply (CMD_DEVICE_QUERY, 20 bytes incl. NUL) and in
//    the CLI "ver" reply. MyMesh.h only sets it when it is not defined yet (#ifndef FIRMWARE_VERSION), so the build defines it
//    here as "v1.19.0-ms<MeshSonar version>", e.g. "v1.19.0-ms0.4.0". Apps that read the MeshCore version with the usual
//    "(\d+)\.(\d+)" match still read 1.19; an app that knows MeshSonar looks for "-ms" and reads the MeshSonar version after it.
//  - The board comes from DEVICE_INFO's manufacturer field, which MeshCore's board class fills ("Heltec V4 TFT",
//    "Heltec V4.3 TFT", "Heltec V4 R8 TFT"); the exact MeshSonar board id is MS_FW_BOARD, reported over Wi-Fi (/api/app/v1/info,
//    mDNS TXT "board=") and in the uplink status message.
//  - The BLE name prefix (BLE_NAME_PREFIX, "MeshCore-") is deliberately NOT changed: stock apps look for it.
// Keep MS_CORE_VERSION equal to the MeshCore submodule tag (core/MeshCore, companion-v1.19.0).
#pragma once

#define MS_CORE_VERSION "v1.19.0"

#ifndef FIRMWARE_VERSION
#define FIRMWARE_VERSION MS_CORE_VERSION "-ms" MS_FW_VERSION
#endif

// MeshSonar board id (OTA marker, app API, uplink status). Set per board in platformio.ini; this is the V4 default.
#ifndef MS_FW_BOARD
#define MS_FW_BOARD "heltec_v4_touch"
#endif
#ifndef MS_MODEL_NAME
#define MS_MODEL_NAME "Heltec V4 + Expansion Kit (MeshSonar)"
#endif

// version of the local app API (/api/app/v1, docs/APP-INTEGRATION.md)
#define MS_APP_API_VERSION 1
