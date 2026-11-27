#include "MSConsole.h"
#include "MSUI.h"
#include "MSTouch.h"
#include "MSImu.h"
#include "MSUplink.h"
#include "MSWifi.h"
#include "MSSd.h"
#include "MSTcp.h"
#include "UITask.h"
#include <Arduino.h>
#include <Wire.h>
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
  } else if (strcmp(cmd, "drag") == 0 && arg) {
    int x1, y1, x2, y2, ms = 400;
    sscanf(arg, "%d %d %d %d %d", &x1, &y1, &x2, &y2, &ms);
    MSUI::injectDrag(x1, y1, x2, y2, ms);
    Serial.println("OK drag");
  } else if (strcmp(cmd, "page") == 0 && arg) {
    Serial.println(MSUI::pageByName(arg) ? "OK" : "ERR page");
  } else if (strcmp(cmd, "touch") == 0 && arg) {
    MSUI::setTouchLog(strcmp(arg, "on") == 0);
    MSTouch* t = MSUI::touch();
    Serial.printf("OK touch %s addr=0x%02X ok=%d\n", arg, t->address(), t->isOk());
  } else if (strcmp(cmd, "i2c") == 0) {
    uint8_t f[16];
    int n = MSUI::touch()->scanBus(f, 16);
    Serial.printf("I2C touch bus: %d device(s):", n);
    for (int i = 0; i < n; i++) Serial.printf(" 0x%02X", f[i]);
    Serial.println();
    Serial.print("I2C sensor bus (Wire 4/3):");
    for (uint8_t a = 0x08; a < 0x78; a++) { Wire.beginTransmission(a); if (Wire.endTransmission() == 0) Serial.printf(" 0x%02X", a); }
    Serial.println();
  } else if (strcmp(cmd, "rd") == 0 && arg) {
    unsigned a = 0, r = 0, n = 1;
    sscanf(arg, "%x %x %u", &a, &r, &n);
    Wire.beginTransmission((uint8_t)a); Wire.write((uint8_t)r);
    int e = Wire.endTransmission(false);
    int got = Wire.requestFrom((int)a, (int)(n > 16 ? 16 : n));
    Serial.printf("RD 0x%02X reg 0x%02X err=%d:", a, r, e);
    for (int i = 0; i < got; i++) Serial.printf(" %02X", Wire.read());
    Serial.println();
  } else if (strcmp(cmd, "imu") == 0 && arg) {
    MSUI::setImuLog(strcmp(arg, "on") == 0);
    int x = 0, y = 0, z = 0; bool ok = MSUI::imu()->read(x, y, z);
    Serial.printf("OK imu ok=%d x=%d y=%d z=%d\n", ok, x, y, z);
  } else if (strcmp(cmd, "rot") == 0 && arg) {
    if (strcmp(arg, "auto") == 0) MSUI::setAutoRotate(); else MSUI::setRotation(atoi(arg), true);
    Serial.printf("OK rot=%d locked=%d\n", MSUI::rotation(), MSUI::rotationLocked());
  } else if (strcmp(cmd, "rmap") == 0 && arg) {
    unsigned a, b, c, d; sscanf(arg, "%u %u %u %u", &a, &b, &c, &d);
    uint8_t m[4] = { (uint8_t)a, (uint8_t)b, (uint8_t)c, (uint8_t)d };
    MSUI::setRotationMap(m);
    Serial.println("OK rmap");
  } else if (strcmp(cmd, "bklive") == 0 && arg) {
    MSUplink::setLiveWindow(atoi(arg));
    Serial.printf("OK live window %d s\n", atoi(arg));
  } else if (strcmp(cmd, "tapdbg") == 0 && arg) {
    MSUplink::setTapDebug(strcmp(arg, "on") == 0);
    Serial.printf("OK tapdbg %s cap=%d\n", arg, MSUplink::captureOn());
  } else if (strcmp(cmd, "bkmax") == 0 && arg) {
    MSUplink::setBacklogMax(atoi(arg));
    Serial.printf("OK backlog max age %d s (saved)\n", atoi(arg));
  } else if (strcmp(cmd, "wifi") == 0 && arg) {
    MSWifi::setEnabled(strcmp(arg, "on") == 0);
    Serial.printf("OK wifi %s\n", arg);
  } else if (strcmp(cmd, "up") == 0) {
    MSUplink::Stats st; MSUplink::getStats(st);
    Serial.printf("UP %s heard=%lu sent=%lu toupload=%lu backlog_sent=%lu logged=%lu log=%luKB\n", MSUplink::stateText(),
      (unsigned long)st.heard_total, (unsigned long)st.sent_total, (unsigned long)st.pending_old, (unsigned long)MSUplink::backlogSent(),
      (unsigned long)st.logged, (unsigned long)(st.log_bytes / 1024));
  } else if (strcmp(cmd, "owner") == 0) {   // MeshSonar account link: "owner", "owner <64 hex>", "owner clear"
    if (arg && strcmp(arg, "clear") == 0) { MSUplink::clearOwner(); Serial.println("OK owner cleared"); }
    else if (arg && *arg) {
      int rc = MSUplink::setOwner(arg, "console");
      Serial.println(rc == 0 ? "OK owner set" : rc == -2 ? "ERR that is this radio's own key" : "ERR owner must be 64 hex digits");
    }
    Serial.printf("OWNER self=%s owner=%s name=%s\n", MSUplink::selfKey(), MSUplink::linked() ? MSUplink::ownerKey() : "-", MSUplink::ownerName());
  } else if (strcmp(cmd, "token") == 0) {   // the claims the next broker login sends (no signature)
    char t[320]; MSUplink::tokenText(t, sizeof(t));
    Serial.printf("TOKEN %s\n", t);
  } else if (strcmp(cmd, "sd") == 0) {
    Serial.printf("SD %s: %s\n", MSSd::present() ? "slot" : "none", MSSd::stateText());
  } else if (strcmp(cmd, "tcp") == 0) {
    Serial.printf("TCP %s listening=%d client=%d port=%u\n", MSTcp::built() ? "built" : "not built", MSTcp::listening(), MSTcp::clientConnected(), MSTcp::port());
  } else if (strcmp(cmd, "cal") == 0) {
    MSUI::startCalibration();
    Serial.println("OK calibration started");
  } else if (strcmp(cmd, "stats") == 0) {
    static const char* reasons[] = { "unknown", "power-on", "external", "software", "panic", "int-wdt", "task-wdt", "wdt", "deep-sleep", "brownout", "sdio", "usb", "jtag" };
    int rr = (int)esp_reset_reason();
    Serial.printf("STATS reset=%s ", rr >= 0 && rr < 13 ? reasons[rr] : "?");
    Serial.printf("up=%lus heap=%u psram=%u psram_big=%u minheap=%u contacts=%d msgs=%d batt=%umV\n",
      (unsigned long)(millis() / 1000), (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
      (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM), (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM), (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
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
