#ifdef MS_BOARD_TDECK
#include <Arduino.h>
#include "target.h"
#include <Preferences.h>
#include <SPI.h>
#include "../../board/MSGuard.h"
#include <helpers/sensors/MicroNMEALocationProvider.h>

TDeckMSBoard board;

// One SPI bus for screen, card and radio: the global SPI, started in board.begin(). A second SPI host on the same pins
// leaves the radio deaf. 8 MHz: another project found read errors on this board from 10 MHz up.
RADIO_CLASS radio = new Module(P_LORA_NSS, P_LORA_DIO_1, P_LORA_RESET, P_LORA_BUSY, SPI, SPISettings(8000000, MSBFIRST, SPI_MODE0));
WRAPPER_CLASS radio_driver(radio, board);

ESP32RTCClock fallback_clock;
AutoDiscoverRTCClock rtc_clock(fallback_clock);

// Looking for a GPS takes 5 seconds, and the plain T-Deck has none: after three starts in a row without an answer it is
// left out, until it answers again or the owner asks for it (GPS page, "Look for a GPS").
static const uint8_t GPS_TRIES = 3;
static bool s_gps_skipped = false;
bool tdeck_gps_skipped() { return s_gps_skipped; }
void tdeck_gps_look_again() { Preferences p; if (p.begin("msgps", false)) { p.remove("miss"); p.end(); } }

class TDeckGps : public MicroNMEALocationProvider {
public:
  using MicroNMEALocationProvider::MicroNMEALocationProvider;
  bool autoDetect() override {
    Preferences p;
    uint8_t miss = 0;
    if (p.begin("msgps", true)) { miss = p.getUChar("miss", 0); p.end(); }
    if (miss >= GPS_TRIES) { s_gps_skipped = true; return false; }
    bool found = MicroNMEALocationProvider::autoDetect();
    uint8_t now = found ? 0 : miss + 1;
    if (now != miss && p.begin("msgps", false)) { p.putUChar("miss", now); p.end(); }
    return found;
  }
};
NmeaGpsDriver gps_driver(Serial1);   // 38400 and 9600 baud receivers are both in use: GPS_BAUD_PROBE_LIST
TDeckGps nmea(gps_driver, &rtc_clock);
EnvironmentSensorManager sensors(nmea);

DISPLAY_CLASS display(nullptr);
MomentaryButton user_btn(PIN_USER_BTN, 1000, true);
UITask ui_task(&board, &display);

bool radio_init() {
  fallback_clock.begin();
  rtc_clock.begin(Wire);
  gpio_set_pull_mode((gpio_num_t)P_LORA_MISO, GPIO_PULLUP_ONLY);   // starting the bus took the pull-up away
  for (int i = 0; i < 3; i++) {
    if (radio.std_init(&SPI)) { MSGuard::run(); return true; }   // just before MeshCore opens the storage
    delay(200);
  }
  // Some T-Decks are sold without a radio. Say so and stay here: MeshCore would stop with "Loading..." on the screen.
  display.startFrame();
  display.setTextSize(2);
  display.setColor(UIColor::primary_txt);
  display.drawTextCentered(160, 80, "No LoRa radio found");
  display.setTextSize(1);
  display.drawTextCentered(160, 116, "This T-Deck does not answer as one with a LoRa radio.");
  display.drawTextCentered(160, 132, "Switch it off and on to try again.");
  display.endFrame();
  for (;;) { Serial.println("RADIO not found"); delay(5000); }
}

uint8_t msGuardKey() {   // the keyboard, before the touch task runs: one byte per read, 0 = nothing pressed
  return Wire.requestFrom(0x55, 1) == 1 ? Wire.read() : 0;
}

mesh::LocalIdentity radio_new_identity() {
  RadioNoiseListener rng(radio);
  return mesh::LocalIdentity(&rng);
}
#endif
