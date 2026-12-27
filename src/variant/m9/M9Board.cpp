// MeshSonar Firmware (GPL-3.0). See M9Board.h.
#ifdef MS_BOARD_M9
#include "target.h"
#include "MSKeysM9.h"
#include <SPI.h>
#include <Wire.h>
#include <driver/gpio.h>
#include <driver/rtc_io.h>

static const int PIN_POWER = 18;       // LOW = on: screen, card, sensors, battery divider
static const int PIN_CHARGED = 8;      // LOW = battery full
static const int PIN_USB = 1;          // LOW = plugged in
static const int PIN_GPS_ON = 11, PIN_GPS_HELD = 5, PIN_GPS_WAKE = 10;

void M9Board::begin() {
  // pins held by enterDeepSleep() stay held through every reset except the slider
  rtc_gpio_hold_dis((gpio_num_t)PIN_TFT_LEDA_CTL);
  rtc_gpio_hold_dis((gpio_num_t)PIN_POWER);
  gpio_deep_sleep_hold_dis();
  gpio_hold_dis((gpio_num_t)P_LORA_NSS);

  // Screen, radio and card share one bus: no chip may see the clock before its select line is up
  for (int pin : { PIN_TFT_CS, P_LORA_NSS, PIN_SD_CS }) { digitalWrite(pin, HIGH); pinMode(pin, OUTPUT); digitalWrite(pin, HIGH); }
  digitalWrite(PIN_POWER, LOW); pinMode(PIN_POWER, OUTPUT); digitalWrite(PIN_POWER, LOW);
  delay(20);
  ESP32Board::begin();                 // CPU speed, battery pin, sensor bus
  SPI.begin(P_LORA_SCLK, P_LORA_MISO, P_LORA_MOSI, -1);

  pinMode(PIN_USB, INPUT);
  pinMode(PIN_CHARGED, INPUT_PULLUP);
  analogSetPinAttenuation(PIN_VBAT_READ, ADC_11db);
  getBattMilliVolts();                 // one good value before Wi-Fi starts

  MSKeysM9::begin();                   // the keyboard's address says which version this is; the GPS needs to know
}

uint16_t M9Board::getBattMilliVolts() {
  analogReadResolution(12);
  uint32_t sum = 0; int n = 0;
  for (int i = 0; i < 8; i++) {
    uint32_t mv = analogReadMilliVolts(PIN_VBAT_READ);
    if (mv >= 1250) { sum += mv; n++; }   // under 2.5 V at the battery cannot be: Wi-Fi had the converter
  }
  if (n) _good_mv = 2 * (sum / n);
  return _good_mv;
}
bool M9Board::isExternalPowered() { return digitalRead(PIN_USB) == LOW; }
bool M9Board::chargeDone() { return isExternalPowered() && digitalRead(PIN_CHARGED) == LOW; }

void M9Board::powerOff() { enterDeepSleep(0); }
// No key or button is known to wake it: after powerOff() the slider at the side turns it off and on.
void M9Board::enterDeepSleep(uint32_t secs) {
  display.turnOff();
  radio_driver.powerOff();
  digitalWrite(P_LORA_NSS, HIGH);
  gpio_hold_en((gpio_num_t)P_LORA_NSS);
  if (sensors.getLocationProvider()) sensors.getLocationProvider()->stop();
  Serial.flush();
  delay(100);
  esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
  if (secs > 0) esp_sleep_enable_timer_wakeup(secs * 1000000ULL);
  pinMode(PIN_TFT_LEDA_CTL, OUTPUT); digitalWrite(PIN_TFT_LEDA_CTL, HIGH);   // light off (LOW = on)
  digitalWrite(PIN_POWER, HIGH);
  rtc_gpio_hold_en((gpio_num_t)PIN_TFT_LEDA_CTL);
  rtc_gpio_hold_en((gpio_num_t)PIN_POWER);
  gpio_deep_sleep_hold_en();
  esp_deep_sleep_start();
}

// ------------------------------------------------------------------ GPS
M9GpsDriver::M9GpsDriver() : NmeaGpsDriver(Serial1, PIN_GPS_TX, PIN_GPS_RX, -1, -1) { }

void M9GpsDriver::power(bool on) {
  bool high = _way != OLD;             // the older board's enable pin is LOW = on, the newer one's HIGH = on
  digitalWrite(PIN_GPS_ON, on == high ? HIGH : LOW); pinMode(PIN_GPS_ON, OUTPUT);
  digitalWrite(PIN_GPS_HELD, on ? LOW : HIGH); pinMode(PIN_GPS_HELD, OUTPUT);
  if (!on || _way == OLD) { pinMode(PIN_GPS_WAKE, INPUT); return; }
  pinMode(PIN_GPS_WAKE, OUTPUT);
  if (_way == NEW) {                   // Elecrow's sheet and Meshtastic: HIGH at rest, a short LOW wakes it
    digitalWrite(PIN_GPS_WAKE, HIGH); delay(50);
    digitalWrite(PIN_GPS_WAKE, LOW); delay(5);
    digitalWrite(PIN_GPS_WAKE, HIGH); delay(50);
  } else {                             // wadamesh: a short HIGH, then let go
    digitalWrite(PIN_GPS_WAKE, LOW); delay(50);
    digitalWrite(PIN_GPS_WAKE, HIGH); delay(5);
    digitalWrite(PIN_GPS_WAKE, LOW); delay(50);
    pinMode(PIN_GPS_WAKE, INPUT);
  }
}
void M9GpsDriver::begin() {
  if (isActive()) return;
  if (!_found) _way = MSKeysM9::address() == 0x6D ? NEW : OLD;
  Serial1.setRxBufferSize(4096);       // at 115200 a slow pass of the main loop would lose lines
  NmeaGpsDriver::begin();
  power(true);
}
void M9GpsDriver::stop() {
  if (isActive()) power(false);
  NmeaGpsDriver::stop();
}
void M9GpsDriver::reset() {
  if (!isActive()) return;
  digitalWrite(PIN_GPS_HELD, HIGH); delay(10); digitalWrite(PIN_GPS_HELD, LOW);
}
bool M9GpsDriver::detect(uint32_t timeout_ms) {
  if (NmeaGpsDriver::detect(timeout_ms)) { _found = _found || timeout_ms > 0; return true; }
  if (_found || timeout_ms < 1000) return false;
  const Way first = _way;
  for (int w = 0; w < WAYS; w++) {
    if (w == first) continue;
    power(false); _way = (Way)w; delay(20); power(true);
    if (NmeaGpsDriver::detect(2500)) { _found = true; return true; }
  }
  power(false); _way = first; power(true);
  return false;
}
#endif
