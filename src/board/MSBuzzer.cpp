#include "MSBuzzer.h"
#include <Arduino.h>
#include <esp_timer.h>

namespace MSBuzzer {

#ifdef MS_PIN_BUZZER
// LEDC channel 4 runs on timer 2; the TFT backlight (LovyanGFX Light_PWM) uses channel 7 on timer 3.
static const uint8_t CH = 4;
static const uint8_t BITS = 10;
static const uint16_t DUTY[4] = { 0, 24, 120, 512 };   // 512 of 1024 = 50 % square wave, the loudest

static Step pat[16];
static volatile uint8_t pat_n = 0, pat_i = 0;
static uint8_t vol = 2;
static esp_timer_handle_t tmr = nullptr;
static bool started = false;
static volatile bool playing = false;

static void out(uint16_t hz) {
  if (hz == 0) { ledcWrite(CH, 0); return; }
  ledcChangeFrequency(CH, hz, BITS);
  ledcWrite(CH, DUTY[vol & 3]);
}

static void step_cb(void*) {
  if (pat_i >= pat_n) { ledcWrite(CH, 0); playing = false; return; }
  const Step s = pat[pat_i++];
  out(s.hz);
  esp_timer_start_once(tmr, (uint64_t)(s.ms ? s.ms : 1) * 1000ULL);
}

bool available() { return true; }
int pin() { return MS_PIN_BUZZER; }

void begin() {
  if (started) return;
  ledcSetup(CH, 2000, BITS);
  ledcAttachPin(MS_PIN_BUZZER, CH);
  ledcWrite(CH, 0);
  esp_timer_create_args_t a = {};
  a.callback = step_cb; a.name = "buzz"; a.dispatch_method = ESP_TIMER_TASK;
  if (esp_timer_create(&a, &tmr) == ESP_OK) started = true;
}

void play(const Step* steps, uint8_t n, uint8_t volume) {
  if (!started) begin();
  if (!started || n == 0) return;
  esp_timer_stop(tmr);
  if (n > 16) n = 16;
  memcpy(pat, steps, n * sizeof(Step));
  pat_n = n; pat_i = 0; vol = volume > 3 ? 3 : volume;
  playing = true;
  step_cb(nullptr);
}

void tone(uint16_t hz, uint16_t ms, uint8_t volume) { Step s = { hz, ms }; play(&s, 1, volume); }

void stop() {
  if (!started) return;
  esp_timer_stop(tmr);
  pat_n = pat_i = 0;
  ledcWrite(CH, 0);
  playing = false;
}

bool busy() { return playing; }

#elif defined(MS_I2S_SPEAKER)
// T-Deck: the same patterns as sine tones over I2S. The driver (about 4 KB of internal memory) and its task exist only
// while something sounds.
}  // namespace MSBuzzer
#include <driver/i2s.h>
#include <math.h>
namespace MSBuzzer {
static const int RATE = 16000;
static const float LEVEL[4] = { 0, 1500, 6000, 18000 };
static Step pat[16];
static uint8_t pat_n = 0, vol = 2;
static uint32_t gen = 0;                 // a new pattern (or stop) ends the one that is playing
static bool running = false;
static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;

static void play_task(void*) {
  i2s_config_t c = {};
  c.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_TX);
  c.sample_rate = RATE; c.bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT;
  c.channel_format = I2S_CHANNEL_FMT_RIGHT_LEFT; c.communication_format = I2S_COMM_FORMAT_STAND_I2S;
  c.dma_buf_count = 4; c.dma_buf_len = 256; c.tx_desc_auto_clear = true;
  i2s_pin_config_t p = {};
  p.mck_io_num = I2S_PIN_NO_CHANGE; p.bck_io_num = PIN_I2S_BCK; p.ws_io_num = PIN_I2S_WS; p.data_out_num = PIN_I2S_DATA; p.data_in_num = I2S_PIN_NO_CHANGE;
  bool ok = i2s_driver_install(I2S_NUM_0, &c, 0, nullptr) == ESP_OK;
  if (ok) i2s_set_pin(I2S_NUM_0, &p);
  int16_t buf[128 * 2];
  for (;;) {
    Step s[16]; uint8_t n, v; uint32_t g;
    portENTER_CRITICAL(&mux); n = pat_n; v = vol; g = gen; memcpy(s, pat, sizeof(s)); portEXIT_CRITICAL(&mux);
    for (int i = 0; ok && i < n && g == gen; i++) {
      int left = RATE * s[i].ms / 1000, total = left; float ph = 0, d = 2 * (float)M_PI * s[i].hz / RATE;
      while (left > 0 && g == gen) {
        int k = left < 128 ? left : 128;
        for (int j = 0; j < k; j++) {
          int at = total - left + j, end = total - at;                                  // 4 ms in and out, or each tone clicks
          float env = at < 64 ? at / 64.0f : end < 64 ? end / 64.0f : 1.0f;
          int16_t x = s[i].hz ? (int16_t)(sinf(ph) * LEVEL[v & 3] * env) : 0;
          ph += d; if (ph > 2 * (float)M_PI) ph -= 2 * (float)M_PI;
          buf[2 * j] = buf[2 * j + 1] = x;
        }
        size_t w; i2s_write(I2S_NUM_0, buf, k * 4, &w, pdMS_TO_TICKS(200));
        left -= k;
      }
    }
    vTaskDelay(pdMS_TO_TICKS(70));                                                       // what is still in the buffers
    portENTER_CRITICAL(&mux); bool done = g == gen; if (done) running = false; portEXIT_CRITICAL(&mux);
    if (done) break;
  }
  if (ok) i2s_driver_uninstall(I2S_NUM_0);
  vTaskDelete(nullptr);
}

bool available() { return true; }
int pin() { return PIN_I2S_DATA; }
void begin() { }
void play(const Step* steps, uint8_t n, uint8_t volume) {
  if (n == 0) return;
  if (n > 16) n = 16;
  portENTER_CRITICAL(&mux);
  memcpy(pat, steps, n * sizeof(Step)); pat_n = n; vol = volume > 3 ? 3 : volume; gen++;
  bool start = !running; running = true;
  portEXIT_CRITICAL(&mux);
  if (start && xTaskCreatePinnedToCore(play_task, "sound", 3584, nullptr, 3, nullptr, 0) != pdPASS) running = false;
}
void tone(uint16_t hz, uint16_t ms, uint8_t volume) { Step s = { hz, ms }; play(&s, 1, volume); }
void stop() { portENTER_CRITICAL(&mux); if (running) { pat_n = 0; gen++; } portEXIT_CRITICAL(&mux); }
bool busy() { return running; }

#else
bool available() { return false; }
int pin() { return -1; }
void begin() { }
void play(const Step*, uint8_t, uint8_t) { }
void tone(uint16_t, uint16_t, uint8_t) { }
void stop() { }
bool busy() { return false; }
#endif

}  // namespace MSBuzzer
