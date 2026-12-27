// MeshSonar Firmware (GPL-3.0). See target.h. Start order of the LR1110 from MeshCore variants/thinknode_m9 (MIT) and
// wadamesh variants/thinknode_m9 (GPL-3.0), which runs on real M9s.
#ifdef MS_BOARD_M9
#include "target.h"
#include "MSKeysM9.h"
#include <SPI.h>
#include <helpers/sensors/MicroNMEALocationProvider.h>
#include "MSGuard.h"
#include "../../ui/MSUIHwCheck.h"

M9Board board;
RADIO_CLASS radio = new Module(P_LORA_NSS, P_LORA_DIO_1, P_LORA_RESET, P_LORA_BUSY, SPI);   // started once, in board.begin()
WRAPPER_CLASS radio_driver(radio, board);

ESP32RTCClock fallback_clock;
AutoDiscoverRTCClock rtc_clock(fallback_clock);
M9GpsDriver gps_driver;
MicroNMEALocationProvider nmea(gps_driver, &rtc_clock);
EnvironmentSensorManager sensors = EnvironmentSensorManager(nmea);
DISPLAY_CLASS display;
UITask ui_task(&board, &display);

static int chip_fw = 0;
int radio_chip_firmware() { return chip_fw; }

void board_facts(char* out, size_t n, int which) {
  if (which == 0) {
    uint8_t a = MSKeysM9::address();
    if (!a) snprintf(out, n, "Not found");
    else snprintf(out, n, "%s board (%02X) · %lu keys, last %02X", a == 0x6D ? "Newer" : "Older", a, (unsigned long)MSKeysM9::count(), MSKeysM9::lastCode());
  } else if (which == 1) {
    static const char* const WAY[] = { "older", "newer", "newer, pulse" };
    if (!gps_driver.found()) snprintf(out, n, "Not found");
    else snprintf(out, n, "Found · %s wiring · %s", WAY[gps_driver.way()], gps_driver.isActive() ? "on" : "off");
  } else if (chip_fw) snprintf(out, n, "LR1110 %d.%d", chip_fw >> 8, chip_fw & 255);
  else snprintf(out, n, "LR1110");
}

void msHwRows(MSHwRow add) {   // Settings > Device > Hardware check
  char b[80];
  board_facts(b, sizeof(b), 2); add("Radio chip", b);
  uint8_t a = MSKeysM9::address();
  if (a) { snprintf(b, sizeof(b), "%s, keyboard at %02X, last code %02X", a == 0x6D ? "newer" : "older", a, MSKeysM9::lastCode()); add("Version", b); }
  else add("Version", "keyboard not found");
  board_facts(b, sizeof(b), 1); add("GPS switch", b);
  add("USB", !board.isExternalPowered() ? "not plugged in" : board.chargeDone() ? "plugged in, charged" : "plugged in, charging");
}

// The switch between antenna, receiver and the two transmitters hangs on the chip's DIO5 and DIO6. Without this table the
// radio starts and hears nothing.
static const uint32_t SWITCH_PINS[Module::RFSWITCH_MAX_PINS] = { RADIOLIB_LR11X0_DIO5, RADIOLIB_LR11X0_DIO6, RADIOLIB_NC, RADIOLIB_NC, RADIOLIB_NC };
static const Module::RfSwitchMode_t SWITCH_TABLE[] = {
  { LR11x0::MODE_STBY,  { LOW,  LOW  } }, { LR11x0::MODE_RX,    { HIGH, LOW  } },
  { LR11x0::MODE_TX,    { HIGH, HIGH } }, { LR11x0::MODE_TX_HP, { LOW,  HIGH } },
  { LR11x0::MODE_TX_HF, { LOW,  LOW  } }, { LR11x0::MODE_GNSS,  { LOW,  LOW  } },
  { LR11x0::MODE_WIFI,  { LOW,  LOW  } }, END_OF_MODE_TABLE,
};

// The PCF8563 sets a bit when it lost power. Its time is then old or random: start again from MeshCore's own first date
// until the phone or the GPS sets it.
static void clock_begin() {
  fallback_clock.begin();
  bool lost = false, there = false;
  Wire.beginTransmission(0x51); Wire.write((uint8_t)0x02);
  if (Wire.endTransmission() == 0 && Wire.requestFrom(0x51, 1) == 1) { there = true; lost = Wire.read() & 0x80; }
  if (there) { Wire.beginTransmission(0x51); Wire.write((uint8_t)0x00); Wire.write((uint8_t)0x00); Wire.endTransmission(); }   // running, not stopped
  rtc_clock.begin(Wire);
  if (lost) rtc_clock.setCurrentTime(RTC_TIME_MIN);
}

static int radio_begin() {
  return radio.begin(LORA_FREQ, LORA_BW, LORA_SF, LORA_CR, RADIOLIB_LR11X0_LORA_SYNC_WORD_PRIVATE, LORA_TX_POWER, 16, LR11X0_DIO3_TCXO_VOLTAGE);
}
bool radio_init() {
  clock_begin();
  int e = radio_begin();
  if (e != RADIOLIB_ERR_NONE) { delay(150); e = radio_begin(); }   // the first try switches the chip's clock on; it may need longer than that try waits
  LR11x0VersionInfo_t v;
  if (radio.getVersionInfo(&v) == RADIOLIB_ERR_NONE) {
    chip_fw = v.fwMajor << 8 | v.fwMinor;
    Serial.printf("LR1110 hardware %02X, firmware %u.%u\n", v.hardware, v.fwMajor, v.fwMinor);
  }
  if (e != RADIOLIB_ERR_NONE) { Serial.printf("ERROR: radio init failed: %d\n", e); return false; }
  radio.setCRC(2);
  radio.explicitHeader();
  radio.setRfSwitchTable(SWITCH_PINS, SWITCH_TABLE);
  radio.calibrate(RADIOLIB_LR11X0_CALIBRATE_ALL);
  radio.calibrateImageRejection(LORA_FREQ - 4.0f, LORA_FREQ + 4.0f);
  radio.setRxBoostedGainMode(RX_BOOSTED_GAIN);
  MSGuard::run();   // looks at what another firmware left before MeshCore opens the storage
  return true;
}

void M9LR1110Wrapper::doResetAGC() {
  CustomLR1110& r = *(CustomLR1110*)_radio;
  r.sleep(true, 0);
  r.standby(RADIOLIB_LR11X0_STANDBY_RC, true);
  r.setTCXO(LR11X0_DIO3_TCXO_VOLTAGE);
  r.setRegulatorDCDC();
  r.calibrate(RADIOLIB_LR11X0_CALIBRATE_ALL);
  r.calibrateImageRejection(r.getFreqMHz() - 4.0f, r.getFreqMHz() + 4.0f);
  r.setRxBoostedGainMode(getRxBoostedGainMode());
}

mesh::LocalIdentity radio_new_identity() {
  RadioNoiseListener rng(radio);
  return mesh::LocalIdentity(&rng);
}
#endif
