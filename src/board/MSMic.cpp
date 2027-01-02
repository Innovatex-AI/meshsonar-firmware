// MeshSonar Firmware (GPL-3.0). See MSMic.h.
#ifdef MS_TDECK_UI
#include "MSBig.h"
#include "MSMic.h"
#include "MSBuzzer.h"
#include <Arduino.h>
#include <Wire.h>
#include <driver/i2s.h>
#include <esp_heap_caps.h>
namespace MSMic {
static const uint8_t ADDR = 0x40; static const int P_MCLK = 48, P_LRCK = 21, P_SCLK = 47, P_DIN = 14;
static int16_t* buf = nullptr; static uint32_t cap = 0;
static volatile uint32_t got = 0, loaded = 0, done = 0; static volatile bool rec = false, rec_end = false, ply = false, ply_end = false; static volatile int lvl = 0;

static bool wr(uint8_t r, uint8_t v) { Wire.beginTransmission(ADDR); Wire.write(r); Wire.write(v); return Wire.endTransmission() == 0; }
bool present() { Wire.beginTransmission(ADDR); return Wire.endTransmission() == 0; }
// 16 kHz from a 4.096 MHz clock (256 x), I2S, 16 bit, both microphones at +30 dB
static bool codec() {
  static const uint8_t S[][2] = { { 0x00, 0xFF }, { 0x00, 0x32 }, { 0x09, 0x30 }, { 0x0A, 0x30 }, { 0x23, 0x2A }, { 0x22, 0x0A }, { 0x21, 0x2A }, { 0x20, 0x0A },
    { 0x11, 0x60 }, { 0x12, 0x00 }, { 0x40, 0xC3 }, { 0x41, 0x70 }, { 0x42, 0x70 }, { 0x43, 0x1A }, { 0x44, 0x1A }, { 0x45, 0x00 }, { 0x46, 0x00 },
    { 0x47, 0x08 }, { 0x48, 0x08 }, { 0x49, 0xFF }, { 0x4A, 0xFF }, { 0x07, 0x20 }, { 0x02, 0xC1 }, { 0x04, 0x01 }, { 0x05, 0x00 }, { 0x06, 0x04 },
    { 0x4B, 0x0F }, { 0x4C, 0xFF }, { 0x00, 0x71 }, { 0x00, 0x41 } };
  for (auto& s : S) { if (!wr(s[0], s[1])) return false; if (s[0] == 0 && s[1] == 0xFF) delay(5); }
  return true;
}
static void codec_off() { wr(0x4B, 0xFF); wr(0x4C, 0xFF); wr(0x01, 0x7F); wr(0x06, 0x07); }

static void rec_task(void*) {
  MS_BIG(int16_t, b, [256 * 2]); int peak = 0; uint32_t n = 0, skip = RATE / 5;   // the first 0.2 s is the microphone settling
  while (!rec_end && got < cap) {
    size_t r = 0; if (i2s_read(I2S_NUM_1, b, sizeof(b), &r, pdMS_TO_TICKS(200)) != ESP_OK || !r) continue;
    int k = r / 4;
    for (int i = 0; i < k && got < cap; i++) { if (skip) { skip--; continue; } int16_t x = b[2 * i]; buf[got] = x; got = got + 1; int a = abs((int)x); if (a > peak) peak = a; if (++n % 1600 == 0) { lvl = min(100, peak / 160); peak = 0; } }
  }
  i2s_driver_uninstall(I2S_NUM_1); lvl = 0; rec = false; vTaskDelete(nullptr);
}
bool recStart(const char** why) {
  if (rec || ply) { *why = "Still busy, try again"; return false; }
  freeBuf();
  if (!present()) { *why = "This T-Deck's microphone does not answer"; return false; }
  size_t room = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM); uint32_t s = MAX_S;
  if (room < 600 * 1024) { *why = "Not enough free memory"; return false; }
  if (room - 400 * 1024 < (size_t)MAX_S * RATE * 2) s = (room - 400 * 1024) / (RATE * 2);
  cap = s * RATE; buf = (int16_t*) heap_caps_malloc(cap * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); if (!buf) { *why = "Not enough free memory"; return false; }
  i2s_config_t c = {}; c.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_RX); c.sample_rate = RATE; c.bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT; c.channel_format = I2S_CHANNEL_FMT_RIGHT_LEFT;
  c.communication_format = I2S_COMM_FORMAT_STAND_I2S; c.dma_buf_count = 4; c.dma_buf_len = 256; c.mclk_multiple = I2S_MCLK_MULTIPLE_256;
  i2s_pin_config_t p = {}; p.mck_io_num = P_MCLK; p.bck_io_num = P_SCLK; p.ws_io_num = P_LRCK; p.data_out_num = I2S_PIN_NO_CHANGE; p.data_in_num = P_DIN;
  if (i2s_driver_install(I2S_NUM_1, &c, 0, nullptr) != ESP_OK) { freeBuf(); *why = "The sound port did not start"; return false; }
  i2s_set_pin(I2S_NUM_1, &p); delay(5);              // the chip wants its clock before it is set up
  if (!codec()) { i2s_driver_uninstall(I2S_NUM_1); freeBuf(); *why = "The microphone did not start"; return false; }
  got = 0; rec_end = false; rec = true;
  if (xTaskCreatePinnedToCore(rec_task, "mic", 3072, nullptr, 3, nullptr, 0) != pdPASS) { rec = false; i2s_driver_uninstall(I2S_NUM_1); freeBuf(); *why = "Not enough free memory"; return false; }
  return true;
}
void recStop() { rec_end = true; }
bool recording() { return rec; }
const int16_t* data() { return buf; }
uint32_t samples() { return got; }
int level() { return lvl; }

static void play_task(void*) {
  i2s_config_t c = {}; c.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_TX); c.sample_rate = RATE; c.bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT; c.channel_format = I2S_CHANNEL_FMT_RIGHT_LEFT;
  c.communication_format = I2S_COMM_FORMAT_STAND_I2S; c.dma_buf_count = 4; c.dma_buf_len = 256; c.tx_desc_auto_clear = true;
  i2s_pin_config_t p = {}; p.mck_io_num = I2S_PIN_NO_CHANGE; p.bck_io_num = PIN_I2S_BCK; p.ws_io_num = PIN_I2S_WS; p.data_out_num = PIN_I2S_DATA; p.data_in_num = I2S_PIN_NO_CHANGE;
  for (int i = 0; i < 40 && MSBuzzer::busy(); i++) vTaskDelay(pdMS_TO_TICKS(50));     // a sound ends first, the port is shared
  if (i2s_driver_install(I2S_NUM_0, &c, 0, nullptr) == ESP_OK) {
    i2s_set_pin(I2S_NUM_0, &p); MS_BIG(int16_t, o, [128 * 2]);
    while (!ply_end && done < cap) {
      uint32_t k = loaded - done; if (!k) { vTaskDelay(pdMS_TO_TICKS(10)); continue; } if (k > 128) k = 128;
      for (uint32_t i = 0; i < k; i++) { int x = buf[done + i] * 2; if (x > 32767) x = 32767; if (x < -32768) x = -32768; o[2 * i] = o[2 * i + 1] = x; }
      size_t w; i2s_write(I2S_NUM_0, o, k * 4, &w, pdMS_TO_TICKS(200)); done = done + k;
    }
    vTaskDelay(pdMS_TO_TICKS(70)); i2s_driver_uninstall(I2S_NUM_0);
  }
  ply = false; vTaskDelete(nullptr);
}
bool playStart(size_t n) {
  if (rec || ply || !n) return false; freeBuf();
  if (heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) < n * 2 + 200 * 1024) return false;
  buf = (int16_t*) heap_caps_malloc(n * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); if (!buf) return false;
  cap = n; loaded = done = 0; ply_end = false; ply = true;
  if (xTaskCreatePinnedToCore(play_task, "voice", 3072, nullptr, 3, nullptr, 0) != pdPASS) { ply = false; freeBuf(); return false; }
  return true;
}
int16_t* playBuf() { return buf; }
void playLoaded(uint32_t n) { loaded = n; }
void playStop() { ply_end = true; }
bool playing() { return ply; }
uint32_t played() { return done; }
void freeBuf() { if (rec || ply) return; if (buf) { codec_off(); heap_caps_free(buf); } buf = nullptr; cap = 0; got = 0; }
}
#endif
