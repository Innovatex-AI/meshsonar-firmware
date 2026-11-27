#include "MSConsole.h"
#include "MSUI.h"
#include "MSTouch.h"
#include "UITask.h"
#include <Arduino.h>
#include <esp_heap_caps.h>
#include <esp_system.h>

extern MyMesh the_mesh;

namespace MSConsole {

static UITask* T = nullptr;
static char line[96];
static int len = 0;

void begin(UITask* t) {
  T = t;
  Serial.printf("MSFW %s ready\n", MS_FW_VERSION);
}

static void run(char* cmd) {
  char* arg = strchr(cmd, ' ');
  if (arg) { *arg++ = 0; while (*arg == ' ') arg++; }
  if (strcmp(cmd, "shot") == 0) {
    MSUI::screenshot();
  } else if (strcmp(cmd, "tap") == 0 && arg) {
    int x = 0, y = 0, ms = 120;
    sscanf(arg, "%d %d %d", &x, &y, &ms);
    MSUI::injectTap(x, y, ms);
    Serial.printf("OK tap %d %d\n", x, y);
  } else if (strcmp(cmd, "page") == 0 && arg) {
    Serial.println(MSUI::pageByName(arg) ? "OK" : "ERR page");
  } else if (strcmp(cmd, "touch") == 0 && arg) {
    MSUI::setTouchLog(strcmp(arg, "on") == 0);
    MSTouch* t = MSUI::touch();
    Serial.printf("OK touch %s addr=0x%02X ok=%d\n", arg, t->address(), t->isOk());
  } else if (strcmp(cmd, "tmap") == 0 && arg) {
    int s = 1, fx = 0, fy = 1;
    sscanf(arg, "%d %d %d", &s, &fx, &fy);
    MSUI::touch()->setMapping(s, fx, fy);
    Serial.printf("OK tmap %d %d %d\n", s, fx, fy);
  } else if (strcmp(cmd, "i2c") == 0) {
    uint8_t f[16];
    int n = MSUI::touch()->scanBus(f, 16);
    Serial.printf("I2C touch bus: %d device(s):", n);
    for (int i = 0; i < n; i++) Serial.printf(" 0x%02X", f[i]);
    Serial.println();
  } else if (strcmp(cmd, "stats") == 0) {
    static const char* reasons[] = { "unknown", "power-on", "external", "software", "panic", "int-wdt", "task-wdt", "wdt", "deep-sleep", "brownout", "sdio", "usb", "jtag" };
    int rr = (int)esp_reset_reason();
    Serial.printf("STATS reset=%s ", rr >= 0 && rr < 13 ? reasons[rr] : "?");
    Serial.printf("up=%lus heap=%u psram=%u minheap=%u contacts=%d msgs=%d batt=%umV\n",
      (unsigned long)(millis() / 1000), (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
      (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM), (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
      the_mesh.getNumContacts(), T->messageCount(), (unsigned)T->board()->getBattMilliVolts());
  } else {
    Serial.println("ERR unknown command");
  }
}

void loop() {
  while (Serial.available()) {
    int c = Serial.read();
    if (c == '\r') continue;
    if (c == '\n') { line[len] = 0; if (len) run(line); len = 0; }
    else if (len < (int)sizeof(line) - 1) line[len++] = (char)c;
  }
}

}  // namespace MSConsole
