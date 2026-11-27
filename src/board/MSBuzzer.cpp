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
