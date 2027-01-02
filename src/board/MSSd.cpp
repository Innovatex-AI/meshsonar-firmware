#include "MSSd.h"
#include <Arduino.h>

#ifdef MS_HAS_SD
#include <SPI.h>
#include <SD.h>
#include <Preferences.h>
#include <esp_heap_caps.h>
#include "MSDisplay.h"

#ifndef PIN_SD_CS
  #define PIN_SD_CS 3
#endif

extern MSDisplay display;

#ifdef MS_TDECK_UI
// The SD library throws a read of several blocks away when the card answers the "stop" command in a way it does not expect, although every
// block came with a good checksum (seen with a 32 GB card: each read of a file failed). One block at a time needs no "stop".
#include <ff.h>
#include <diskio_impl.h>
#include <sd_diskio.h>
DSTATUS ff_sd_initialize(uint8_t pdrv);
DSTATUS ff_sd_status(uint8_t pdrv);
DRESULT ff_sd_read(uint8_t pdrv, uint8_t* buffer, DWORD sector, UINT count);
DRESULT ff_sd_write(uint8_t pdrv, const uint8_t* buffer, DWORD sector, UINT count);
DRESULT ff_sd_ioctl(uint8_t pdrv, uint8_t cmd, void* buff);
static DRESULT read_blocks(uint8_t d, uint8_t* b, uint32_t at, UINT n) {
  for (UINT i = 0; i < n; i++) { DRESULT r = ff_sd_read(d, b + i * 512, at + i, 1); if (r != RES_OK) return r; }
  return RES_OK;
}
static void own_reads(uint8_t d) {
  static const ff_diskio_impl_t IO = { ff_sd_initialize, ff_sd_status, read_blocks, ff_sd_write, ff_sd_ioctl };
  ff_diskio_register(d, &IO);
}
#endif

namespace MSSd {
#ifdef MS_ONE_SPI_BUS
static SPIClass& sd_spi = SPI;   // screen, card and radio share the global SPI (board.begin() started it)
#else
static SPIClass sd_spi(FSPI);   // the display's bus (SPI2, see MSDisplay.cpp); never HSPI = SPI3, the LoRa radio's bus
#endif
static bool ok = false, tried = false, unread = false;
static uint32_t hz_now = 0;
static char state[48] = "No card";
// the card's answers carry a checksum and the library asks again after a fault; slower when the card does not mount
// 16 MHz: 2 MB written and compared on a real T-Deck Plus at 4, 10, 16 and 20 MHz without a fault
static uint32_t RATES[] = { 16000000, 4000000, 1000000, 400000 };
static bool mount(uint32_t hz, bool make) {
#ifdef MS_TDECK_UI
  uint8_t drv = 0xFF; ff_diskio_get_drive(&drv);   // the number the library takes next
#endif
  ok = SD.begin(PIN_SD_CS, sd_spi, hz, "/sd", 5, make) && SD.cardType() != CARD_NONE;
  if (!ok) { SD.end(); digitalWrite(PIN_SD_CS, HIGH); } else hz_now = hz;
#ifdef MS_TDECK_UI
  if (ok && drv != 0xFF) own_reads(drv);
#endif
  return ok;
}
static void say() {
  if (!ok) { strcpy(state, unread ? "The card needs formatting" : "No card"); Serial.printf("SD %s\n", unread ? "card without a FAT file system" : "no card"); return; }
  snprintf(state, sizeof(state), "Card: %.1f GB, %lu MB used", SD.totalBytes() / 1e9, (unsigned long)(SD.usedBytes() / 1048576));
  Serial.printf("SD %s, %lu Hz\n", state, (unsigned long)hz_now);
}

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
  { Preferences p; if (p.begin("mssd", true)) { uint32_t h = p.getUInt("hz", 0); if (h) RATES[0] = h; p.end(); } }
  if (card_answers()) { for (uint32_t h : RATES) if (mount(h, false)) break; unread = !ok; }
#else
  sd_spi.begin(PIN_TFT_SCL, PIN_TFT_MISO, PIN_TFT_SDA, PIN_SD_CS);
  mount(20000000, false);
#endif
  say();
  return ok;
}
bool unreadable() { return unread; }
uint32_t speed() { return hz_now; }
bool format() {
  if (!unread) return false;
  display.waitIdle();
  Serial.println("SD format"); uint32_t t = millis();
  if (mount(4000000, true)) unread = false;
  say(); Serial.printf("SD format %s, %lu ms\n", ok ? "OK" : "failed", (unsigned long)(millis() - t));
  return ok;
}
// every block is compared, so a speed that the card or the wiring does not take shows here
static void test(uint32_t kb) {
  const size_t N = 16384; uint8_t* b = (uint8_t*)heap_caps_malloc(2 * N, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); if (!b) return;
  uint32_t n = kb * 1024 / N, bad = 0, cut = 0, tw = 0, tr = 0, mw = 0, mr = 0, x = esp_random(), x0 = x;
  auto fill = [&](uint8_t* p) { for (size_t i = 0; i < N; i += 4) { x = x * 1664525u + 1013904223u; memcpy(p + i, &x, 4); } };
  display.waitIdle();
  File f = SD.open("/speed.tmp", FILE_WRITE); bool w = (bool)f;
  for (uint32_t i = 0; i < n && w; i++) { fill(b); uint32_t t = micros(); w = f.write(b, N) == N; t = micros() - t; tw += t; if (t > mw) mw = t; }
  if (f) { uint32_t t = micros(); f.close(); tw += micros() - t; }
  f = SD.open("/speed.tmp", FILE_READ); x = x0;
  for (uint32_t i = 0; i < n && w && f; i++) { fill(b); uint32_t t = micros(); size_t g = f.read(b + N, N); t = micros() - t; tr += t; if (t > mr) mr = t; if (g != N) { cut = i + 1; break; } if (memcmp(b, b + N, N)) bad++; }
  if (f) f.close(); SD.remove("/speed.tmp"); heap_caps_free(b);
  if (!w || !tw || !tr) { Serial.println("ERR sd test: cannot write"); return; }
  if (cut) { Serial.printf("ERR sd test %lu Hz: a read failed at block %lu of %lu\n", (unsigned long)hz_now, (unsigned long)cut, (unsigned long)n); return; }
  Serial.printf("OK sd test %lu Hz: %lu KB, write %lu KB/s (longest 16 KB %lu ms), read %lu KB/s (%lu ms), %lu bad blocks\n", (unsigned long)hz_now, (unsigned long)(n * 16),
                (unsigned long)(n * 16000000ull / tw), (unsigned long)(mw / 1000), (unsigned long)(n * 16000000ull / tr), (unsigned long)(mr / 1000), (unsigned long)bad);
}
void console(const char* arg) {
  if (arg && !strncmp(arg, "test", 4) && ok) { int kb = atoi(arg + 4); test(kb > 0 ? kb : 1024); return; }
  if (arg && !strncmp(arg, "hz ", 3) && ok) {
    uint32_t h = strtoul(arg + 3, nullptr, 10); if (h < 400000 || h > 40000000) { Serial.println("ERR sd hz 400000..40000000"); return; }
    uint32_t was = hz_now; display.waitIdle(); SD.end();
    if (!mount(h, false)) { mount(was, false); Serial.println("ERR sd: no answer at that speed"); say(); return; }
    Preferences p; if (p.begin("mssd", false)) { p.putUInt("hz", h); p.end(); }
  }
  Serial.printf("SD slot: %s, %lu Hz%s\n", state, (unsigned long)hz_now, unread ? ", no FAT file system" : "");
}
bool present() { return true; }
bool mounted() { return ok; }
fs::FS* fs() { return ok ? &SD : nullptr; }
uint64_t totalBytes() { return ok ? SD.totalBytes() : 0; }
uint64_t usedBytes() { return ok ? SD.usedBytes() : 0; }
const char* stateText() {
  if (ok) { lock(); snprintf(state, sizeof(state), "Card: %.1f GB, %lu MB used", SD.totalBytes() / 1e9, (unsigned long)(SD.usedBytes() / 1048576)); }
  return state;
}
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
bool unreadable() { return false; }
bool format() { return false; }
uint32_t speed() { return 0; }
void console(const char*) { }
void lock() { }
void unlock() { }
}  // namespace MSSd

#endif
