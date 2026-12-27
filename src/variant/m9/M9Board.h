// MeshSonar Firmware (GPL-3.0). Elecrow ThinkNode M9: power, battery and GPS switching for both hardware versions.
// Pins and order from Elecrow's hardware sheet (2026-12-04), MeshCore variants/thinknode_m9 (MIT) and wadamesh
// variants/thinknode_m9 (GPL-3.0).
#pragma once
#include <Arduino.h>
#include <helpers/ESP32Board.h>
#include <helpers/sensors/NmeaGpsDriver.h>

class M9Board : public ESP32Board {
  uint16_t _good_mv = 0;
public:
  void begin();
  void powerOff() override;
  void enterDeepSleep(uint32_t secs);          // hides ESP32Board's: that one uses RTC calls the M9's radio pins do not have
  // Half the battery voltage is on GPIO13, which Wi-Fi blocks while it sends: such readings are dropped and the last good
  // one is kept. 0 only when there never was one.
  uint16_t getBattMilliVolts() override;
  bool isExternalPowered() override;           // USB plugged in
  bool chargeDone();
  const char* getManufacturerName() const override { return "Elecrow ThinkNode M9"; }   // as MeshCore's own build
};

// The GPS enable pin has the opposite level on the two versions, so MeshCore's driver (one level, fixed when it is built)
// gets no pins, and this class switches them.
class M9GpsDriver : public NmeaGpsDriver {
public:
  enum Way : uint8_t { OLD, NEW, NEW_PULSE_HIGH, WAYS };
  M9GpsDriver();
  void begin() override;
  void stop() override;
  void reset() override;
  bool detect(uint32_t timeout_ms) override;   // tries the other ways when the first gives nothing
  Way way() const { return _way; }
  bool found() const { return _found; }
private:
  void power(bool on);
  Way _way = OLD; bool _found = false;
};
