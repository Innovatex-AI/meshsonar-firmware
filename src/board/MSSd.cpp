#include "MSSd.h"
#include <Arduino.h>

#ifdef MS_HAS_SD
#include <SPI.h>
#include <SD.h>
#include "MSDisplay.h"

#ifndef PIN_SD_CS
  #define PIN_SD_CS 3
#endif

extern MSDisplay display;

namespace MSSd {
#ifdef MS_ONE_SPI_BUS
static SPIClass& sd_spi = SPI;   // screen, card and radio share the global SPI (board.begin() started it)
#else
static SPIClass sd_spi(FSPI);   // the display's bus (SPI2, see MSDisplay.cpp); never HSPI = SPI3, the LoRa radio's bus
#endif
static bool ok = false, tried = false;
static char state[48] = "No card";

#ifdef MS_ONE_SPI_BUS
// Asks for a card with the reset command every card answers. Without this an empty slot costs more than 3 seconds at every start:
// the SD library waits 300 ms per try, for every speed.
static bool card_answers() {
  bool yes = false;
  sd_spi.beginTransaction(SPISettings(400000, MSBFIRST, SPI_MODE0));
  for (int turn = 0; turn < 10 && !yes; turn++) {
    digitalWrite(PIN_SD_CS, HIGH);
    for (int i = 0; i < 20; i++) sd_spi.transfer(0xFF);   // a card needs 74 clocks to wake up
    digitalWrite(PIN_SD_CS, LOW);
    static const uint8_t RESET[] = { 0x40, 0, 0, 0, 0, 0x95 };
    for (uint8_t b : RESET) sd_spi.transfer(b);
    for (int i = 0; i < 16 && !yes; i++) yes = (sd_spi.transfer(0xFF) & 0xFE) == 0;   // 0x01 = idle, 0x00 = ready
    digitalWrite(PIN_SD_CS, HIGH);
    sd_spi.transfer(0xFF);
    if (!yes) delay(10);
  }
  sd_spi.endTransaction();
  return yes;
}
#endif

bool begin() {
  if (tried) return ok;
  tried = true;
  display.waitIdle();
#ifdef MS_ONE_SPI_BUS
  // slow and safe: other projects saw faults with fast cards on this shared bus. Raise only after measuring on a real one
  static const uint32_t HZ[] = { 4000000, 1000000, 400000 };
  if (card_answers()) for (uint32_t hz : HZ) { ok = SD.begin(PIN_SD_CS, sd_spi, hz, "/sd", 4, false); if (ok) break; SD.end(); digitalWrite(PIN_SD_CS, HIGH); }
#else
  sd_spi.begin(PIN_TFT_SCL, PIN_TFT_MISO, PIN_TFT_SDA, PIN_SD_CS);
  ok = SD.begin(PIN_SD_CS, sd_spi, 20000000, "/sd", 4, false);
#endif
  if (!ok || SD.cardType() == CARD_NONE) { ok = false; strcpy(state, "No card"); Serial.println("SD no card"); return false; }
  snprintf(state, sizeof(state), "Card: %.1f GB, %lu MB used", SD.totalBytes() / 1e9, (unsigned long)(SD.usedBytes() / 1048576));
  Serial.printf("SD %s\n", state);
  return true;
}
bool present() { return true; }
bool mounted() { return ok; }
fs::FS* fs() { return ok ? &SD : nullptr; }
uint64_t totalBytes() { return ok ? SD.totalBytes() : 0; }
uint64_t usedBytes() { return ok ? SD.usedBytes() : 0; }
const char* stateText() { return state; }
void lock() { display.waitIdle(); }
void unlock() { }
}  // namespace MSSd

#else

namespace MSSd {
bool begin() { return false; }
bool present() { return false; }
bool mounted() { return false; }
fs::FS* fs() { return nullptr; }
uint64_t totalBytes() { return 0; }
uint64_t usedBytes() { return 0; }
const char* stateText() { return "No card slot"; }
void lock() { }
void unlock() { }
}  // namespace MSSd

#endif
