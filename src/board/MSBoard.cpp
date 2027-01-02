// MeshSonar Firmware (GPL-3.0). See MSBoard.h.
#include "MSBoard.h"
#include "MSFsWriter.h"
#include "MSFsNames.h"
#include <Arduino.h>
#include <esp_system.h>
#include <esp_heap_caps.h>
#include <string.h>
#include <target.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <esp_timer.h>
#if ARDUINO_USB_MODE && ARDUINO_USB_CDC_ON_BOOT
#include <hal/usb_serial_jtag_ll.h>
#endif

#ifndef MS_FW_BOARD
#define MS_FW_BOARD "heltec_v4_touch"
#endif
#ifndef MS_MODEL_NAME
#define MS_MODEL_NAME "Heltec V4 + Expansion Kit (Touch)"
#endif

// Main loop stack: 10 KB, not Arduino's 8 KB. 2.3.1 testing saw 656 bytes left after a boot that opened the home page
// with the restart note (Andy's V4, 2026-12-13); a stack overflow there would restart the radio again.
#ifdef MS_TDECK_UI
size_t getArduinoLoopTaskStackSize(void) { return 12288; }   // 1,716 bytes were left of 10 KB after every page was opened
#else
size_t getArduinoLoopTaskStackSize(void) { return 10240; }
#endif

namespace MSBoard {

static Caps s_caps = {
  MS_FW_BOARD, MS_MODEL_NAME,
#ifdef MS_HAS_SD
  true,
#else
  false,
#endif
#ifdef MS_PIN_BUZZER
  true,
#else
  false,
#endif
  false,
#ifdef MS_TOUCH_SHARES_LCD_RESET
  true,
#else
  false,
#endif
  0 };
static Fem s_fem = FEM_NONE;

// ---- restart record, kept in RTC slow memory: survives a crash or watchdog reset, cleared by power-off
struct Crumb { uint32_t magic; uint32_t up_s; uint32_t int_free; char where[24]; };
static RTC_NOINIT_ATTR Crumb s_crumb;
static Crumb s_prev;           // copy of the record as it was at boot
static char s_note[96] = "";
static const uint32_t CRUMB_MAGIC = 0x4D53424Bu;   // "MSBK"

// ---- loop hang monitor (diagnostic, 2026-12-13): a small core 0 task notices when the main loop has not passed for
// 12 s, records the last MS_PROF step and the code addresses found on the loop task's stack in RTC memory (kept
// across the watchdog reset), and prints them. Console "stall" prints the record of the previous boot.
volatile const char* g_step = "";
struct Stall { uint32_t magic; uint32_t up_s; uint32_t int_free; char step[20]; uint8_t n; uint32_t pc[28]; };
static RTC_NOINIT_ATTR Stall s_stall;
static Stall s_stall_prev;
static const uint32_t STALL_MAGIC = 0x4D535354u;
static volatile uint32_t s_loop_at = 0;
static inline bool is_code(uint32_t v) { return (v >= 0x42000000u && v < 0x42800000u) || (v >= 0x40370000u && v < 0x403E0000u); }
static TaskHandle_t s_lt = nullptr; static bool s_fired = false;
// runs every second on the esp_timer task (no task of its own: internal RAM is scarce)
static void hang_check(void*) {
  if (!s_lt) s_lt = xTaskGetHandle("loopTask");
  uint32_t at = s_loop_at; if (!at || !s_lt) return;
  uint32_t idle = millis() - at;
  if (idle < 12000) { s_fired = false; return; }
  if (s_fired) return;
  s_fired = true;
  Stall st; memset(&st, 0, sizeof(st)); st.magic = STALL_MAGIC; st.up_s = millis() / 1000;
  st.int_free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  const char* sp = (const char*)g_step; strncpy(st.step, sp ? sp : "", sizeof(st.step) - 1);
  uint32_t* top = *(uint32_t**)s_lt;                     // pxTopOfStack: first field of the TCB
  uint32_t* end = (uint32_t*)pxTaskGetStackStart(s_lt) + getArduinoLoopTaskStackSize() / 4;
  for (uint32_t* w = top; w < end && st.n < 28; w++) {
    uint32_t raw = *w; if ((raw >> 30) == 0) continue;   // return addresses carry the call size in the top 2 bits
    uint32_t v = (raw & 0x3FFFFFFFu) | 0x40000000u;
    if (is_code(v)) st.pc[st.n++] = v;
  }
  s_stall = st;
  Serial.printf("STALL loop idle %lu ms, step=%s, internal RAM %lu, stack:", (unsigned long)idle, st.step, (unsigned long)st.int_free);
  for (int i = 0; i < st.n; i++) Serial.printf(" 0x%08lx", (unsigned long)st.pc[i]);
  Serial.println();
}
void stacksPrint() {
  static const char* names[] = { "loopTask", "mstouch", "msmqttw", "msfs", "msjrnl", "mqtt_task", "nimble_host", "wifi", "tiT", "esp_timer", "arduino_events", "sys_evt" };
  Serial.print("STACKS free bytes (lowest since start):");
  for (const char* n : names) { TaskHandle_t h = xTaskGetHandle(n); if (h) Serial.printf(" %s=%u", n, (unsigned)uxTaskGetStackHighWaterMark(h)); }
  Serial.println();
}
void stallPrint() {
  if (s_stall_prev.magic != STALL_MAGIC) { Serial.println("STALL none recorded before this restart"); return; }
  Serial.printf("STALL previous boot: up %lu s, step=%s, internal RAM %lu, stack:", (unsigned long)s_stall_prev.up_s, s_stall_prev.step, (unsigned long)s_stall_prev.int_free);
  for (int i = 0; i < s_stall_prev.n && i < 28; i++) Serial.printf(" 0x%08lx", (unsigned long)s_stall_prev.pc[i]);
  Serial.println();
}
static void hang_begin() {
  s_stall_prev = s_stall; memset(&s_stall, 0, sizeof(s_stall));
  static esp_timer_handle_t t = nullptr;
  esp_timer_create_args_t a = {}; a.callback = hang_check; a.name = "mshang";
  if (!t && esp_timer_create(&a, &t) == ESP_OK) esp_timer_start_periodic(t, 1000000);
}

void begin() {
  hang_begin();
  s_caps.psram_bytes = (uint32_t) heap_caps_get_total_size(MALLOC_CAP_SPIRAM);
#if defined(HELTEC_LORA_V4)          // V4.2 (GC1109) or V4.3 (KCT8103L), detected by MeshCore at boot
  LoRaFEMType t = board.loRaFEMControl.getFEMType();
  s_fem = t == GC1109_PA ? FEM_GC1109 : t == KCT8103L_PA ? FEM_KCT8103L : FEM_OTHER;
  s_caps.has_fem_lna_ctl = board.loRaFEMControl.isLnaCanControl();
#elif defined(HELTEC_V4_R8)          // the V4-R8 variant has the KCT8103L only
  s_fem = FEM_KCT8103L;
  s_caps.has_fem_lna_ctl = board.loRaFEMControl.isLnaCanControl();
#endif
  s_prev = s_crumb;
  if (s_prev.magic == CRUMB_MAGIC && lastWasCrash()) {
    s_prev.where[sizeof(s_prev.where) - 1] = 0;
    unsigned h = s_prev.up_s / 3600, m = (s_prev.up_s / 60) % 60;
    snprintf(s_note, sizeof(s_note), "%s, up %u h %u min, internal RAM %u KB", s_prev.where[0] ? s_prev.where : "?", h, m,
             (unsigned)(s_prev.int_free / 1024));
  }
  memset(&s_crumb, 0, sizeof(s_crumb));
  s_crumb.magic = CRUMB_MAGIC;
  breadcrumb("boot");
}

const Caps& caps() { return s_caps; }
Fem fem() { return s_fem; }
const char* femName() {
  switch (s_fem) {
    case FEM_GC1109: return "GC1109 (V4.2)";
    case FEM_KCT8103L: return "KCT8103L (V4.3)";
    case FEM_OTHER: return "unknown";
    default: return "none";
  }
}

// Heltec's measured table for the V4 (GC1109), 868 MHz column, conducted at the antenna port, mass-production board
// (Heltec, meshtastic/firmware#8070, quoted in meshcore-dev/MeshCore#1708). dBm x10 for chip settings 1..22.
// A calibrated test on three boards (MeshCore#1708) found about +1.1 dB from 18 to 22 for 605 -> 741 mA.
static const int16_t GC1109_TABLE[22] = {
  122, 131, 140, 149, 158, 169, 180, 191, 202, 213,   // 1..10 (1, 5 and 10 measured; between them linear)
  221, 230, 238, 246, 256, 266, 272, 279, 282, 286,   // 11..20 (14, 16, 18, 20 measured)
  288, 290 };                                          // 21..22
int16_t antennaDbm10(int chip_dbm) {
  if (s_fem != FEM_GC1109) return INT16_MIN;
  if (chip_dbm < 1) chip_dbm = 1;
  if (chip_dbm > 22) chip_dbm = 22;
  return GC1109_TABLE[chip_dbm - 1];
}
const char* txAdvice(int chip_dbm) {
  if (s_fem != FEM_GC1109) return nullptr;
  if (chip_dbm > 18) return "Above 18 adds about 1 dB at the antenna for about 140 mA more while sending.";
  return nullptr;
}

const char* resetReason() {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON: return "power-on";
    case ESP_RST_EXT: return "reset pin";
    case ESP_RST_SW: return "restart";
    case ESP_RST_PANIC: return "crash (panic)";
    case ESP_RST_INT_WDT: return "interrupt watchdog";
    case ESP_RST_TASK_WDT: return "task watchdog";
    case ESP_RST_WDT: return "watchdog";
    case ESP_RST_DEEPSLEEP: return "wake from sleep";
    case ESP_RST_BROWNOUT: return "low voltage (brownout)";
    case ESP_RST_SDIO: return "SDIO";
    default: return "unknown (USB or flash tool)";
  }
}
bool lastWasCrash() {
  esp_reset_reason_t r = esp_reset_reason();
  return r == ESP_RST_PANIC || r == ESP_RST_INT_WDT || r == ESP_RST_TASK_WDT || r == ESP_RST_WDT || r == ESP_RST_BROWNOUT;
}
const char* lastCrashNote() { return s_note; }

void breadcrumb(const char* where) {
  strncpy(s_crumb.where, where ? where : "", sizeof(s_crumb.where) - 1);
  s_crumb.where[sizeof(s_crumb.where) - 1] = 0;
  s_crumb.up_s = millis() / 1000;
  s_crumb.int_free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
}

// ---- USB serial keep-alive (Arduino-ESP32 2.0.17 HWCDC)
// The driver's interrupt handler re-arms "TX FIFO empty" only while it believes a host is connected, and its own write
// timeout sets that belief false when a computer stops reading half way (an abandoned screenshot). Data left in the
// TX ring then never drains and USB goes silent until a reset, while the radio itself keeps running (seen on Andy's V4,
// 2026-12-03, several times). Re-arming the interrupt once a second restarts the drain; with nothing queued it fires
// once and switches itself off again.
static uint32_t s_usb_at = 0, s_usb_stuck = 0; static int s_usb_free_prev = -1;
static void usb_keepalive(uint32_t now) {
#if ARDUINO_USB_MODE && ARDUINO_USB_CDC_ON_BOOT
  if (now - s_usb_at < 1000) return;
  s_usb_at = now;
  int free_now = Serial.availableForWrite();
  if (free_now < 256 && free_now == s_usb_free_prev) s_usb_stuck++;   // data waiting and nothing moved for a second
  s_usb_free_prev = free_now;
  usb_serial_jtag_ll_ena_intr_mask(USB_SERIAL_JTAG_INTR_SERIAL_IN_EMPTY);
#else
  (void)now;
#endif
}
uint32_t usbStuckSeconds() { return s_usb_stuck; }

// ---- loop timing
static uint32_t s_last = 0, s_max = 0, s_slow = 0, s_crumb_at = 0;
void tick() {
  uint32_t now = millis();
  s_loop_at = now ? now : 1;
  usb_keepalive(now);
  if (s_last) {
    uint32_t d = now - s_last;
    if (d > s_max) s_max = d;
    if (d > 100) s_slow++;
  }
  s_last = now;
  if (now - s_crumb_at > 5000) {   // refresh uptime and RAM in the record every 5 s
    s_crumb_at = now;
    s_crumb.up_s = now / 1000;
    s_crumb.int_free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  }
}
static uint32_t sec_max[SEC_N], sec_slow[SEC_N];
void secAdd(Sec s, uint32_t ms) { if (ms > sec_max[s]) sec_max[s] = ms; if (ms > 100) sec_slow[s]++; }
static const int SUB_N = 40;
static struct { const char* name; uint32_t max, slow, total, n; } subs[SUB_N]; static int sub_n = 0;
void subAdd(const char* name, uint32_t ms) {
  int i = 0;
  for (; i < sub_n; i++) if (subs[i].name == name || strcmp(subs[i].name, name) == 0) break;
  if (i == sub_n) { if (sub_n == SUB_N) return; subs[sub_n].name = name; sub_n++; }
  if (ms > subs[i].max) subs[i].max = ms;
  if (ms > 100) subs[i].slow++;
  subs[i].total += ms; subs[i].n++;
}
void secReset() { memset(sec_max, 0, sizeof(sec_max)); memset(sec_slow, 0, sizeof(sec_slow)); for (int i = 0; i < sub_n; i++) { subs[i].max = subs[i].slow = subs[i].total = subs[i].n = 0; } }
void secPrint() {
  static const char* N[SEC_N] = { "mesh", "cmd", "uplink", "tcp", "drive", "save", "ui", "ui.refresh", "ui.draw", "ui.map" };
  Serial.print("PROF");
  for (int i = 0; i < SEC_N; i++) Serial.printf(" %s=%lu/%lu", N[i], (unsigned long)sec_max[i], (unsigned long)sec_slow[i]);
  Serial.println("   (slowest ms / passes over 100 ms)");
  for (int i = 0; i < sub_n; i++)
    if (subs[i].n) Serial.printf("PROFSUB %-16s max=%lu slow=%lu avg_us=%lu n=%lu\n", subs[i].name, (unsigned long)subs[i].max,
                                 (unsigned long)subs[i].slow, (unsigned long)(subs[i].total * 1000ULL / subs[i].n), (unsigned long)subs[i].n);
  Serial.printf("PROF flash writer: slowest job %lu ms, waiting %lu, dropped %lu (off the main loop)\n",
                (unsigned long)MSFs::slowestMs(), (unsigned long)MSFs::pending(), (unsigned long)MSFs::dropped());
  uint32_t rdy, steps, slow; MSFs::idleStats(&rdy, &steps, &slow);
  MSFsNames::report(Serial);
  Serial.printf("PROF flash cleaning: %lu KB ready, %lu blocks cleaned, slowest %lu ms\n", (unsigned long)(rdy / 1024), (unsigned long)steps, (unsigned long)slow);
}
uint32_t loopMaxMs() { return s_max; }
uint32_t loopSlowCount() { return s_slow; }
void loopResetStats() { s_max = 0; s_slow = 0; s_last = 0; }

}  // namespace MSBoard
