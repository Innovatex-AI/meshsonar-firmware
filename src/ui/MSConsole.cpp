#include "MSCardLog.h"
#include "MSBrokers.h"
#include "MSBoard.h"
#include "MSConsole.h"
#include "../net/MSNetStats.h"
#include "MSCmd.h"
#include "MSUI.h"
#include "MSTouch.h"
#include "MSImu.h"
#include "MSUplink.h"
#include "MSWifi.h"
#include "MSOta.h"
#include "MSMapDl.h"
#include "MSSd.h"
#include "MSTcp.h"
#include "MSInbox.h"
#include "MSMsgSync.h"
#include "UITask.h"
#include "MSUIPriv.h"
#include "MSBuzzer.h"
#include "MSKeyboard.h"
#include "MSAppApi.h"
#include "MSDrive.h"
#include "MSBackup.h"
#ifdef BLE_PIN_CODE
#include "MSBleNimble.h"
extern MSBleNimble bluetooth_interface;
#endif
#include <Arduino.h>
#include <Wire.h>
#include <esp_heap_caps.h>
#include <esp_system.h>
#include "MSUIHwCheck.h"

extern MyMesh the_mesh;

static int ms_channel_count() {   // channels with a name set
  int n = 0; ChannelDetails ch;
  for (int i = 0; i < MAX_GROUP_CHANNELS; i++) if (the_mesh.getChannel(i, ch) && ch.name[0]) n++;
  return n;
}

namespace MSConsole {

static UITask* T = nullptr;
static const int CON_LINE_MAX = 400;   // long enough for a pasted meshcore:// advert link
static char* line = nullptr;       // PSRAM
static int len = 0;

void begin(UITask* t) {
  T = t;
  line = (char*) heap_caps_malloc(CON_LINE_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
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
    const MSTouchCal& c = t->cal();
    Serial.printf("OK touch %s addr=0x%02X ok=%d checksum=%d stuck=%d stuck_events=%lu cal=%d a=%.4f b=%.4f c=%.1f d=%.4f e=%.4f f=%.1f\n",
                  arg, t->address(), t->isOk(), t->checksumSeen(), t->stuck(), (unsigned long)t->stuckEvents(), c.valid,
                  c.a, c.b, c.c, c.d, c.e, c.f);
  } else if (strcmp(cmd, "addcontact") == 0 && arg) {
    // addcontact <64 hex key> <type 1 chat|2 repeater|3 room|4 sensor> <name>: add a known node without waiting for its
    // advert (no path: the first message goes by flood and the reply brings the path back)
    char hex[65] = ""; int n = 0; const char* p = arg;
    while (*p && *p != ' ' && n < 64) hex[n++] = *p++;
    while (*p == ' ') p++;
    int type = atoi(p); while (*p && *p != ' ') p++; while (*p == ' ') p++;
    uint8_t pub[32]; bool ok = n == 64 && type >= 1 && type <= 4 && *p;
    for (int i = 0; ok && i < 32; i++) { char b[3] = { hex[2 * i], hex[2 * i + 1], 0 }; char* e; pub[i] = (uint8_t) strtoul(b, &e, 16); ok = e == b + 2; }
    if (!ok) Serial.println("ERR addcontact <64 hex key> <type 1-4> <name>");
    else { MSCmd::addContactByKey(pub, (uint8_t) type, p); Serial.printf("OK addcontact %s type %d\n", p, type); }
  } else if (strcmp(cmd, "login") == 0 && arg) {
    // login <key prefix hex> <password>: log in to a repeater or room from a computer (typed by the owner). The password
    // goes to MeshCore like one typed on the contact page and is never printed.
    char hex[17] = ""; int n = 0; const char* p = arg;
    while (*p && *p != ' ' && n < 16) hex[n++] = *p++;
    hex[n] = 0; while (*p == ' ') p++;
    uint8_t pre[8]; int pl = 0;
    for (int i = 0; i + 1 < n && pl < 8; i += 2) { char b[3] = { hex[i], hex[i + 1], 0 }; pre[pl++] = (uint8_t) strtoul(b, nullptr, 16); }
    ContactInfo* c = pl >= 2 ? the_mesh.lookupContactByPubKey(pre, pl) : nullptr;
    if (!c) Serial.println("ERR login <key prefix hex> <password>: no such contact");
    else { MSCmd::login(c->id.pub_key, p); Serial.printf("OK login sent to %s (password %u characters)\n", c->name, (unsigned)strlen(p)); }
  } else if (strcmp(cmd, "mem") == 0) {   // internal RAM: free, largest block, and every task's stack size left
    Serial.printf("MEM internal free=%u largest=%u min=%u | psram free=%u largest=%u\n",
                  (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
                  (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
                  (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM), (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
#if configUSE_TRACE_FACILITY
    static TaskStatus_t ts[32]; UBaseType_t n = uxTaskGetSystemState(ts, 32, nullptr);
    for (UBaseType_t i = 0; i < n; i++)
      Serial.printf("TASK %-16s prio=%u stack_left=%u base=%p\n", ts[i].pcTaskName, (unsigned)ts[i].uxCurrentPriority, (unsigned)ts[i].usStackHighWaterMark, ts[i].pxStackBase);
#endif
    heap_caps_print_heap_info(MALLOC_CAP_INTERNAL);
  } else if (strcmp(cmd, "tstream") == 0 && arg) {
    MSUI::setTouchStream(strcmp(arg, "on") == 0);
    Serial.printf("OK tstream %s irq=%lu pin=%d\n", arg, (unsigned long)MSTouch::irqCount(), digitalRead(PIN_TOUCH_INT));
  } else if (strcmp(cmd, "bright") == 0 && arg) {   // bright <0-255>: backlight level (not saved)
    MSUI::display()->setBrightness((uint8_t)constrain(atoi(arg), 0, 255));
    Serial.printf("OK bright %d\n", MSUI::display()->getBrightness());
  } else if (strcmp(cmd, "blfreq") == 0 && arg) {   // blfreq <Hz>: backlight PWM frequency (LEDC channel 7, 9 bit; not saved)
    uint32_t got = ledcChangeFrequency(7, (uint32_t)atol(arg), 9);
    MSUI::display()->setBrightness(MSUI::display()->getBrightness());
    Serial.printf("OK blfreq %lu Hz\n", (unsigned long)got);
  } else if (strcmp(cmd, "tsens") == 0) {   // tsens [0|1|2]: touch sensitivity low / medium / high (saved)
    MSTouch* t = MSUI::touch();
    if (arg && *arg >= '0' && *arg <= '2') t->setSensitivity(*arg - '0');
    Serial.printf("TSENS %d %s jumps_held=%lu\n", t->sensitivity(), MSTouch::sensitivityName(t->sensitivity()), (unsigned long)t->jumps());
  } else if (strcmp(cmd, "tstat") == 0) {   // touch sampling: reads, queued changes, worst gap between reads, queue use
    MSTouch::Stats st = MSUI::touch()->stats();
    Serial.printf("TSTAT task=%s period=%lu samples=%lu events=%lu max_queued=%lu coalesced=%lu dropped=%lu max_gap=%lums stuck_events=%lu\n",
                  st.period_ms ? "on" : "off", (unsigned long)st.period_ms, (unsigned long)st.samples, (unsigned long)st.events,
                  (unsigned long)st.max_queued, (unsigned long)st.coalesced, (unsigned long)st.dropped, (unsigned long)st.max_gap_ms,
                  (unsigned long)MSUI::touch()->stuckEvents());
#ifdef MS_TOUCH_SHARES_LCD_RESET
  } else if (strcmp(cmd, "ttest") == 0) {   // the touch test, results over USB too
    MSUI::taptest_open(); Serial.println("OK ttest");
  } else if (strcmp(cmd, "tram") == 0) {    // the touch controller's memory as the last test read it
    MSUI::taptest_ram();
  } else if (strcmp(cmd, "tfix") == 0) {    // try a correction until the next restart
    MSUI::taptest_fix(arg);
  } else if (strcmp(cmd, "reach") == 0) {   // reach [0|1]: a press beside a button counts for it (MSTapReach.h)
    MSUI::reach_console(arg);
  } else if (strcmp(cmd, "twake") == 0) {   // twake [0|1]: start the touch controller anew after the screen slept
    MSUI::touchWake(arg ? atoi(arg) : -1);
#endif
#ifdef MS_HW_CHECK
  } else if (strcmp(cmd, "hwcheck") == 0) {   // hwcheck [open]: what every part of the radio answers
    if (arg && strcmp(arg, "open") == 0) MSUI::hwcheck_open(); else MSUI::hwcheck_print();
#endif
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
  } else if (strcmp(cmd, "wifi") == 0 && arg && strncmp(arg, "join ", 5) == 0) {
    // wifi join <ssid> <password>  (or wifi join "ssid with spaces" <password>): typed by the owner on a computer,
    // easier than the on-screen keyboard. The password is saved like one typed on the screen and never printed.
    char ssid[33] = ""; const char* p = arg + 5;
    while (*p == ' ') p++;
    int n = 0;
    if (*p == '"') { p++; while (*p && *p != '"' && n < 32) ssid[n++] = *p++; if (*p == '"') p++; }
    else while (*p && *p != ' ' && n < 32) ssid[n++] = *p++;
    ssid[n] = 0;
    while (*p == ' ') p++;
    if (!ssid[0]) Serial.println("ERR wifi join <ssid> <password>");
    else { MSWifi::setEnabled(true); MSWifi::connectTo(ssid, p); Serial.printf("OK wifi joining %s (password %u characters)\n", ssid, (unsigned)strlen(p)); }
  } else if (strcmp(cmd, "wifi") == 0 && arg && strncmp(arg, "forget ", 7) == 0) {   // wifi forget <ssid>
    MSWifi::forget(arg + 7);
    Serial.printf("OK wifi forgot '%s'\n", arg + 7);
  } else if (strcmp(cmd, "wifi") == 0 && arg && strcmp(arg, "list") == 0) {
    for (int i = 0; i < MSWifi::savedCount(); i++) Serial.printf("WIFI saved %d '%s'\n", i, MSWifi::savedSsid(i));
  } else if (strcmp(cmd, "gpio") == 0 && arg) {   // gpio <pin> <0|1>: drive a pin (diagnostics) ; gpio <pin>: read it
    int pin = -1, lv = -1; sscanf(arg, "%d %d", &pin, &lv);
    if (pin >= 0 && lv >= 0) { pinMode(pin, OUTPUT); digitalWrite(pin, lv ? HIGH : LOW); }
    Serial.printf("OK gpio %d = %d\n", pin, pin >= 0 ? digitalRead(pin) : -1);
  } else if (strcmp(cmd, "gpscmd") == 0 && arg && arg[0] == '$') {   // gpscmd $PCAS... : send a sentence to the GNSS receiver (checksum added)
    LocationProvider* lp = T && T->sensors() ? T->sensors()->getLocationProvider() : nullptr;
    if (lp) { lp->sendSentence(arg); Serial.printf("OK gps sent %s\n", arg); } else Serial.println("ERR no GPS");
  } else if (strcmp(cmd, "pos") == 0) {   // where the radio thinks it is, and why (region follows this)
    LocationProvider* lp = T && T->sensors() ? T->sensors()->getLocationProvider() : nullptr;
    Serial.printf("POS gps_enabled=%d gps=%s valid=%d sats=%ld fix=%.5f,%.5f | sensors=%.5f,%.5f | prefs=%.5f,%.5f | manual_region=\"%s\" region=%s\n",
                  T->prefs()->gps_enabled, lp ? "yes" : "none", lp ? (int)lp->isValid() : 0, lp ? (long)lp->satellitesCount() : 0L,
                  lp ? lp->getLatitude() / 1e6 : 0.0, lp ? lp->getLongitude() / 1e6 : 0.0,
                  T->sensors() ? T->sensors()->node_lat : 0.0, T->sensors() ? T->sensors()->node_lon : 0.0,
                  T->prefs()->node_lat, T->prefs()->node_lon, MSNetStats::manualRegion(), MSNetStats::data().slug);
  } else if (strcmp(cmd, "logins") == 0 && arg && strcmp(arg, "clear") == 0) {   // forget every repeater/room login
    MSCmd::clearLogins();
    Serial.println("OK logins cleared");
  } else if (strcmp(cmd, "wifi") == 0 && arg && (strcmp(arg, "on") == 0 || strcmp(arg, "off") == 0)) {
    MSWifi::setEnabled(strcmp(arg, "on") == 0);
    Serial.printf("OK wifi %s\n", arg);
  } else if (strcmp(cmd, "web") == 0) {   // web server status: URL, running, screen code
    MSWeb::consoleStatus();
  } else if (strcmp(cmd, "mapdl") == 0) {   // map pack download: "mapdl", "mapdl list", "mapdl get <slug>"
    if (arg && strcmp(arg, "list") == 0) Serial.println(MSMapDl::fetchList() ? "OK mapdl list" : MSMapDl::lastResult());
    else if (arg && strncmp(arg, "get ", 4) == 0) {
      int k = -1;
      for (int i = 0; i < MSMapDl::count(); i++) if (strcmp(MSMapDl::at(i)->slug, arg + 4) == 0) k = i;
      if (k < 0) Serial.println("ERR unknown region (run mapdl list first)");
      else Serial.println(MSMapDl::install(k) ? "OK mapdl get" : MSMapDl::lastResult());
    }
#ifdef MS_TDECK_UI
    else if (arg && strcmp(arg, "all") == 0) { MSUI::packs_get_all(true); Serial.println("OK mapdl all"); }
    else if (arg && strcmp(arg, "stop") == 0) { MSUI::packs_get_all(false); Serial.println("OK mapdl stop"); }
#endif
    else MSMapDl::consoleStatus();
  } else if (strcmp(cmd, "ota") == 0) {
    MSOta::console(arg ? arg : "status");
  } else if (strcmp(cmd, "upstatus") == 0) {   // the MQTT status message as the radio publishes it
    static char sb[800];
    int n = MSUplink::statusJson(sb, sizeof(sb));
    if (n > 0) Serial.printf("UPSTATUS %s\n", sb); else Serial.println("ERR upstatus");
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
#ifdef MS_TDECK_UI
  } else if (strcmp(cmd, "cardlog") == 0) { MSCardLog::console();
#endif
  } else if (strcmp(cmd, "sd") == 0) {
    if (MSSd::present()) MSSd::console(arg); else Serial.println("SD none: No card slot");
  } else if (strcmp(cmd, "tcp") == 0) {
    Serial.printf("TCP %s listening=%d client=%d port=%u\n", MSTcp::built() ? "built" : "not built", MSTcp::listening(), MSTcp::clientConnected(), MSTcp::port());
  } else if (strcmp(cmd, "stall") == 0) { MSBoard::stallPrint(); MSBoard::stacksPrint();
  } else if (strcmp(cmd, "info") == 0) {   // one line of facts for test scripts (tools/devtest.py)
    NodePrefs* pr = T->prefs();
    const uint8_t* pk = the_mesh.self_id.pub_key;
    int16_t a = MSBoard::antennaDbm10(pr->tx_power_dbm);
    Serial.printf("INFO fw=%s core=%s board=%s model=\"%s\" fem=\"%s\" name=\"%s\" key=%02X%02X%02X%02X freq=%.3f bw=%g sf=%d cr=%d tx=%d ant10=%d "
                  "contacts=%d channels=%d msgs=%d unread=%d psram=%u reset=\"%s\" crash=\"%s\" loopmax=%lu slow=%lu usbstuck=%lu up=%lu\n",
      MS_FW_VERSION, MS_CORE_VERSION, MSBoard::caps().id, T->board()->getManufacturerName(), MSBoard::femName(), pr->node_name,
      pk[0], pk[1], pk[2], pk[3], pr->freq, pr->bw, pr->sf, pr->cr, pr->tx_power_dbm, a == INT16_MIN ? -1 : (int)a,
      the_mesh.getNumContacts(), ms_channel_count(), T->messageCount(), T->unread(), (unsigned)MSBoard::caps().psram_bytes,
      MSBoard::resetReason(), MSBoard::lastCrashNote(), (unsigned long)MSBoard::loopMaxMs(), (unsigned long)MSBoard::loopSlowCount(), (unsigned long)MSBoard::usbStuckSeconds(),
      (unsigned long)(millis() / 1000));
  } else if (strcmp(cmd, "broker") == 0) {   // broker: slots and presets; broker <slot 1|2> <preset id|off>
    if (arg) {
      int slot = atoi(arg) - 1; const char* id = strchr(arg, ' ');
      if (id) { id++; MSBrokers::setSlotPreset(slot, strcmp(id, "off") == 0 ? -1 : MSBrokers::findPreset(id)); }
    }
    for (int i = 0; i < MSBrokers::slots(); i++) {
      int p = MSBrokers::slotPreset(i);
      Serial.printf("BROKER slot %d: %s (%s)\n", i + 1, p < 0 ? "off" : MSBrokers::preset(p).id, MSBrokers::slotState(i));
    }
    if (!arg) { Serial.print("BROKER presets:"); for (int i = 0; i < MSBrokers::presetCount(); i++) Serial.printf(" %s", MSBrokers::preset(i).id); Serial.println(); }
  } else if (strcmp(cmd, "screen") == 0 && arg) {   // screen off|on: the idle-sleep path (screen off, CPU speed)
    if (strcmp(arg, "off") == 0) MSUI::ui_sleep(); else MSUI::ui_wake();
    Serial.printf("OK screen %s cpu=%u MHz\n", arg, (unsigned)getCpuFrequencyMhz());
  } else if (strcmp(cmd, "prof") == 0) {   // prof [reset]: slowest pass per main-loop section
    if (arg && strcmp(arg, "reset") == 0) { MSBoard::secReset(); MSBoard::loopResetStats(); }
    MSBoard::secPrint();
  } else if (strcmp(cmd, "chat") == 0) {   // chat: which messages the open chat shows; chat older|newer: its buttons
    MSUI::chat_console(arg);
  } else if (strcmp(cmd, "sendwait") == 0) {   // what waits for the answer to a text: 1 drawing, 2 flash writes, 3 both; for measuring
    MSUI::sendWait(arg && *arg ? atoi(arg) : -1);
  } else if (strcmp(cmd, "loopreset") == 0) {
    MSBoard::loopResetStats(); Serial.println("OK");
  } else if (strcmp(cmd, "inbox") == 0) {   // inbox: messages waiting for an app; inbox test N: N test messages; inbox save
    if (arg && strncmp(arg, "test ", 5) == 0) Serial.printf("OK inbox test added=%d\n", MSInbox::injectTest(atoi(arg + 5)));
    else if (arg && strcmp(arg, "save") == 0) { MSInbox::flush(); Serial.println("OK inbox save"); }
    char b[200]; MSInbox::describe(b, sizeof(b)); Serial.println(b);
  } else if (strcmp(cmd, "ble") == 0) {   // the phone's Bluetooth link: interval, longest wait, new timings asked
#ifdef BLE_PIN_CODE
    bluetooth_interface.printLink();
#endif
  } else if (strcmp(cmd, "msgsync") == 0) {   // chat history with the phone app, per link: counts only, no message text
    MSMsgSync::print();
  } else if (strcmp(cmd, "reboot") == 0) {   // restart (queued flash writes and the inbox are written first)
    Serial.println("OK reboot"); Serial.flush(); delay(50); esp_restart();
  } else if (strcmp(cmd, "stats") == 0) {
    static const char* reasons[] = { "unknown", "power-on", "external", "software", "panic", "int-wdt", "task-wdt", "wdt", "deep-sleep", "brownout", "sdio", "usb", "jtag" };
    int rr = (int)esp_reset_reason();
    Serial.printf("STATS reset=%s ", rr >= 0 && rr < 13 ? reasons[rr] : "?");
    Serial.printf("up=%lus heap=%u psram=%u psram_big=%u int_big=%u minheap=%u contacts=%d msgs=%d batt=%umV\n",
      (unsigned long)(millis() / 1000), (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
      (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM), (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM), (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA), (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
      the_mesh.getNumContacts(), T->messageCount(), (unsigned)T->board()->getBattMilliVolts());
  } else if (strcmp(cmd, "beep") == 0) {
    // beep <dm|channel|mention|ack|fail|lowbatt> plays that notification (sound and/or flash, ignores quiet hours)
    // beep <hz> <ms> plays a raw tone at medium volume; beep stop
    static const char* EV[MSUI::NE_COUNT] = { "dm", "channel", "mention", "ack", "fail", "lowbatt" };
    int ev = -1;
    if (arg) for (int i = 0; i < MSUI::NE_COUNT; i++) if (strcmp(arg, EV[i]) == 0) ev = i;
    if (ev >= 0) { MSUI::notify_test(ev); Serial.printf("OK beep %s (%s) buzzer_pin=%d quiet_now=%d\n", arg, MSUI::notify_event_name(ev), MSBuzzer::pin(), MSUI::notify_quiet_now()); }
    else if (arg && strcmp(arg, "stop") == 0) { MSBuzzer::stop(); Serial.println("OK beep stop"); }
    else if (arg && isdigit((unsigned char)arg[0])) { int hz = 0, ms = 200; sscanf(arg, "%d %d", &hz, &ms); MSBuzzer::tone(hz, ms, 2); Serial.printf("OK tone %d Hz %d ms pin=%d\n", hz, ms, MSBuzzer::pin()); }
    else Serial.println("ERR beep dm|channel|mention|ack|fail|lowbatt|stop|<hz> <ms>");
  } else if (strcmp(cmd, "kbd") == 0) {
    // kbd: CardKB status; kbd scan; kbd 0x0D (inject one key code); kbd type <text> (inject text)
    if (arg && strcmp(arg, "scan") == 0) MSKbd::rescan();
    else if (arg && strncmp(arg, "type ", 5) == 0) { for (const char* c = arg + 5; *c; c++) MSUI::keyInput((uint8_t)*c); }
    else if (arg && *arg) { unsigned k = strtoul(arg, nullptr, 0); Serial.printf("KEY 0x%02X used=%d\n", k, MSUI::keyInput((uint8_t)k)); }
    Serial.printf("KBD cardkb=%s bus=%s keys=%lu last=0x%02X bt_keyboard=not supported with the phone link\n", MSKbd::present() ? "yes" : "no",
                  MSKbd::busName(), (unsigned long)MSKbd::keyCount(), MSKbd::lastKey());
  } else if (strcmp(cmd, "clock") == 0) {
    uint32_t t = rtc_clock.getCurrentTime();
    Serial.printf("CLOCK utc=%lu set=%d source=%s\n", (unsigned long)t, MSUI::clock_set(), MSUI::clock_source());
  } else if (strcmp(cmd, "batt") == 0) {
    int mv = T->board()->getBattMilliVolts();
    Serial.printf("BATT %d mV %d %% (empty %u mV, full %u mV)\n", mv, MSUI::batt_percent(mv), MSUI::batt_empty_mv, MSUI::batt_full_mv);
  } else if (strcmp(cmd, "font") == 0 && arg && strncmp(arg, "save ", 5) == 0) {   // font save normal|large: as Settings > Text size
    MSUI::font_large = strcmp(arg + 5, "large") == 0; MSUI::fonts_apply(MSUI::font_large); MSUI::settings_save_now(); MSUI::request_rebuild();
    Serial.printf("OK font %s (saved)\n", MSUI::font_large ? "large" : "normal");
  } else if (strcmp(cmd, "font") == 0 && !arg) {
    Serial.printf("FONT %s\n", MSUI::font_large ? "large" : "normal");
  } else if (strcmp(cmd, "font") == 0 && arg) {
    MSUI::font_large = strcmp(arg, "large") == 0; MSUI::fonts_apply(MSUI::font_large); MSUI::request_rebuild();
    Serial.printf("OK font %s (not saved; Settings > Text size saves)\n", MSUI::font_large ? "large" : "normal");
  } else if (strcmp(cmd, "theme") == 0) {   // theme [dark|amber|contrast|0|1|2]: colour theme (saved, rebuilds the screens)
    if (arg && *arg) {
      int t = isdigit((unsigned char)arg[0]) ? atoi(arg) : (strncmp(arg, "amb", 3) == 0 ? 1 : strncmp(arg, "con", 3) == 0 || strncmp(arg, "high", 4) == 0 ? 2 : strncmp(arg, "dark", 4) == 0 ? 0 : -1);
      if (t < 0 || t > 2) { Serial.println("ERR theme dark|amber|contrast"); return; }
      MSUI::theme_set(t);
    }
    Serial.printf("OK theme %s\n", MSUI::theme_name(MSUI::theme_id));
  } else if (strcmp(cmd, "kbsnap") == 0) {   // kbsnap: keyboard rows and snap counters; kbsnap X Y: the key a touch there types
    MSUI::kb_console(arg);
  } else if (strcmp(cmd, "hold") == 0) {     // hold: test hold-to-confirm dialog; hold confirm|cancel
    MSUI::hold_console(arg);
  } else if (strcmp(cmd, "backup") == 0) {   // backup: what a backup holds now; backup settings: print that part
    MSBackup::console(arg);
  } else if (MSUI::mapConsole(cmd, arg)) {
    // map commands: mapgo, mapz, mapsrc, mapov, mappulse, maptile, mapinfo (MSUIMap.cpp)
  } else if (strcmp(cmd, "drive") == 0) {   // drive start [label]|stop|now|status|list|upload|key [new]|set K N
    MSDrive::console(arg);
  } else if (strcmp(cmd, "appapi") == 0) {   // local app API: status, tokens, test token, revoke, mDNS, pairing signature
    MSAppApi::console(arg);
  } else if (!MSUI::consoleExtra(cmd, arg)) {   // Home and chat extras (MSUIHome.cpp, MSUIChatExtras.cpp)
    Serial.println("ERR unknown command");
  }
}

void loop() {
  while (Serial.available()) {
    int c = Serial.read();
    if (c == '\r') continue;
    if (!line) continue;
    if (c == '\n') { line[len] = 0; if (len) run(line); len = 0; }
    else if (len < CON_LINE_MAX - 1) line[len++] = (char)c;
  }
}

}  // namespace MSConsole
