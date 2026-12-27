// MeshSonar Firmware (GPL-3.0). LilyGo T-Deck and T-Deck Plus, one build for both. Pins and their sources: platformio.ini
// [board_tdeck]. MeshCore's own variant (variants/lilygo_tdeck) is not used: it leaves the radio's antenna switch
// (DIO2) off and reads the battery about 0.4 V low.
#pragma once
#include <Arduino.h>
#include <helpers/ESP32Board.h>

class TDeckMSBoard : public ESP32Board {
public:
  // Above this the pin shows the USB voltage: the board cuts the battery off from it while USB is plugged in
  static const uint16_t USB_MV = 4400;

  void begin();
  uint16_t getBattMilliVolts() override;
  bool onUsb() { return getBattMilliVolts() > USB_MV; }
  const char* getManufacturerName() const override { return "LilyGo T-Deck"; }   // as MeshCore's own build: the apps know this name
};
