// MeshSonar Firmware (GPL-3.0). See MSKeysM9.h. The chip's registers from wadamesh variants/thinknode_m9 (GPL-3.0).
#ifdef MS_BOARD_M9
#include "MSKeysM9.h"
#include "MSKeysM9Core.h"
#include "MSUI.h"
#include "MSKeyboard.h"
#include "MSGuard.h"
#include <Arduino.h>
#include <Wire.h>
#include <soc/usb_serial_jtag_reg.h>

namespace MSKeysM9 {
static const int SDA_PIN = 20, SCL_PIN = 21;
static volatile uint8_t addr = 0, last_code = 0;
static volatile uint32_t n_keys = 0;
static QueueHandle_t q = nullptr;
static volatile int light_want = -1;   // written by the key task: one task owns the bus

static bool read_reg(uint8_t a, uint8_t reg, uint8_t& out) {
  Wire1.beginTransmission(a); Wire1.write(reg);
  if (Wire1.endTransmission(true) != 0 || Wire1.requestFrom((int)a, 1) != 1) return false;   // with a stop in between: the chip needs it
  out = Wire1.read();
  return true;
}
static bool find() {
  uint8_t v;
  for (uint8_t a : { 0x6C, 0x6D }) if (read_reg(a, 0x00, v)) {
    read_reg(a, 0x01, v);          // a key pressed before the start is still waiting in the chip
    addr = a;
    Serial.printf("KEYS chip at %02X (%s hardware)\n", a, a == 0x6D ? "newer" : "older");
    return true;
  }
  return false;
}
static void task(void*) {
  Guard g; uint8_t fails = 0;
  for (;;) {
    if (!addr) { if (!find()) vTaskDelay(pdMS_TO_TICKS(1000)); fails = 0; continue; }
    if (light_want >= 0) { int v = light_want; light_want = -1; Wire1.beginTransmission(addr); Wire1.write(0x02); Wire1.write((uint8_t)v); Wire1.endTransmission(); }
    uint8_t c;
    if (!read_reg(addr, 0x01, c)) { if (++fails >= 8) addr = 0; }
    else {
      fails = 0;
      if (pressed(g, c, millis())) {
        last_code = c; n_keys = n_keys + 1;
        if (uint8_t k = key(c)) xQueueSend(q, &k, 0);
      }
    }
    vTaskDelay(pdMS_TO_TICKS(15));
  }
}
void begin() {
  // GPIO20 is also the chip's own USB line, and that block holds it from the start
  CLEAR_PERI_REG_MASK(USB_SERIAL_JTAG_CONF0_REG, USB_SERIAL_JTAG_USB_PAD_ENABLE);
  Wire1.begin(SDA_PIN, SCL_PIN, 100000);
  Wire1.setTimeOut(20);
  for (int i = 0; i < 15 && !find(); i++) delay(100);
  if (!addr) Serial.println("KEYS no answer yet");
  q = xQueueCreate(32, 1);
  xTaskCreatePinnedToCore(task, "mskeys", 3072, nullptr, 2, nullptr, 0);
}
uint8_t address() { return addr; }
uint8_t lastCode() { return last_code; }
uint32_t count() { return n_keys; }
void keyLight(uint8_t v) { light_want = v; }
}

// the data guard's questions, before the UI runs (MSGuard.h)
uint8_t msGuardKey() { uint8_t k; return MSKeysM9::q && xQueueReceive(MSKeysM9::q, &k, 0) == pdTRUE ? k : 0; }

// the names the rest of the firmware uses for a keyboard (src/ui/MSKeyboard.h)
namespace MSKbd {
using namespace MSKeysM9;
void poll(uint32_t) { uint8_t k; for (int i = 0; i < 8 && q && xQueueReceive(q, &k, 0) == pdTRUE; i++) MSUI::keyInput(k); }
bool present() { return addr != 0; }
const char* busName() { return addr ? "built in" : "none"; }
uint32_t keyCount() { return n_keys; }
uint8_t lastKey() { return last_code; }
void rescan() { }
}
#endif
