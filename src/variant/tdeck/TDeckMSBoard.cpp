#ifdef MS_BOARD_TDECK
#include "TDeckMSBoard.h"
#include <SPI.h>
#include <Wire.h>
#include <algorithm>

void TDeckMSBoard::begin() {
  // GPIO10 powers the keyboard, card, radio, screen light and speaker. First of all: switched on late, the inrush can
  // pull the whole board down.
  pinMode(PIN_PERF_POWERON, OUTPUT);
  digitalWrite(PIN_PERF_POWERON, HIGH);

  // Screen, card and radio share one set of SPI wires: all three deselected before the first transfer, and MISO held up
  static const uint8_t CS[] = { P_LORA_NSS, PIN_TFT_CS, PIN_SD_CS };
  for (uint8_t p : CS) { pinMode(p, OUTPUT); digitalWrite(p, HIGH); }
  pinMode(P_LORA_MISO, INPUT_PULLUP);
  pinMode(PIN_USER_BTN, INPUT_PULLUP);

  // A restart in the middle of a transfer can leave the keyboard or the touch chip holding the data line: nine clocks free it
  pinMode(PIN_BOARD_SDA, INPUT_PULLUP);
  pinMode(PIN_BOARD_SCL, OUTPUT);
  for (int i = 0; i < 9; i++) {
    digitalWrite(PIN_BOARD_SCL, LOW); delayMicroseconds(6);
    digitalWrite(PIN_BOARD_SCL, HIGH); delayMicroseconds(6);
  }

  ESP32Board::begin();       // clock, battery pin, Wire on SDA 18 / SCL 8
  Wire.setTimeOut(20);       // a chip that does not answer costs 20 ms, not a second
  SPI.begin(P_LORA_SCLK, P_LORA_MISO, P_LORA_MOSI, -1);

  // the keyboard has its own processor, which needs about half a second after power
  if (esp_reset_reason() == ESP_RST_POWERON) delay(500);

  if (esp_reset_reason() == ESP_RST_DEEPSLEEP) {
    rtc_gpio_hold_dis((gpio_num_t)P_LORA_NSS);
  }
}

uint16_t TDeckMSBoard::getBattMilliVolts() {
  analogReadResolution(12);
  uint16_t v[9];
  for (uint16_t& x : v) x = analogReadMilliVolts(PIN_VBAT_READ);
  std::nth_element(v, v + 4, v + 9);
  return (uint32_t)v[4] * 205 / 100;   // 100K / 100K divider; 2.05 lies between what other projects measured (2.04 to 2.11)
}
#endif
