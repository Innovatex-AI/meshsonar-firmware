#include "MSCliCore.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>

namespace MSCliCore {

static const char ONOFF[] = "on|off";
static const char ZERO1[] = "0|1";

const Cmd CMDS[] = {
  // name, what, args, values, group, form, types
  { "advert", "Flood advert", nullptr, nullptr, G_ACTIONS, PLAIN, F_INFRA },
  { "advert.zerohop", "Zero-hop advert", nullptr, nullptr, G_ACTIONS, PLAIN, F_INFRA },
  { "clock", "Its time (UTC)", nullptr, nullptr, G_ACTIONS, PLAIN, F_INFRA },
  { "clock sync", "Set its clock from this radio", nullptr, nullptr, G_ACTIONS, PLAIN, F_INFRA },
  { "time", "Set its clock by hand", "seconds since 1970 (UTC)", nullptr, G_ACTIONS, ARGS, F_INFRA },
  { "neighbors", "Repeaters it hears", nullptr, nullptr, G_ACTIONS, PLAIN, F_RPT },
  { "discover.neighbors", "Look for repeaters near it", nullptr, nullptr, G_ACTIONS, PLAIN, F_RPT },
  { "neighbor.remove", "Take one off its list", "start of the key", nullptr, G_ACTIONS, ARGS, F_RPT },
  { "room.post", "Post as the room", "the text", nullptr, G_ACTIONS, ARGS, F_ROOM },
  { "clear stats", "Counters back to zero", nullptr, nullptr, G_ACTIONS, PLAIN, F_INFRA },
  { "log start", "Start its packet log", nullptr, nullptr, G_ACTIONS, PLAIN, F_RPT | F_ROOM },
  { "log stop", "Stop its packet log", nullptr, nullptr, G_ACTIONS, PLAIN, F_RPT | F_ROOM },
  { "log erase", "Erase its packet log", nullptr, nullptr, G_ACTIONS, PLAIN, F_RPT | F_ROOM },
  { "start ota", "Update over its own Wi-Fi", nullptr, nullptr, G_ACTIONS, PLAIN, F_INFRA },
  { "reboot", "Restart it", nullptr, nullptr, G_ACTIONS, PLAIN, F_ALL },
  { "clkreboot", "Reset its clock and restart", nullptr, nullptr, G_ACTIONS, PLAIN, F_INFRA },
  { "poweroff", "Turn it off", nullptr, nullptr, G_ACTIONS, PLAIN, F_ALL },

  { "ver", "Firmware version", nullptr, nullptr, G_INFO, PLAIN, F_ALL },
  { "board", "Hardware", nullptr, nullptr, G_INFO, PLAIN, F_INFRA },
  { "name", "Name", "the new name", nullptr, G_INFO, GETSET, F_ALL },
  { "role", "Role", nullptr, nullptr, G_INFO, GET, F_INFRA },
  { "public.key", "Public key", nullptr, nullptr, G_INFO, GET, F_INFRA },
  { "owner.info", "Owner info", "the text", nullptr, G_INFO, GETSET, F_INFRA },
  { "lat", "Latitude", "degrees", nullptr, G_INFO, GETSET, F_INFRA },
  { "lon", "Longitude", "degrees", nullptr, G_INFO, GETSET, F_INFRA },
  { "powersaving", "Sleep between packets", "on or off", ONOFF, G_INFO, BARE, F_RPT },
  { "adc.multiplier", "Battery reading correction", "0 to 10", nullptr, G_INFO, GETSET, F_ALL },
  { "pwrmgt.support", "Power management", nullptr, nullptr, G_INFO, GET, F_INFRA },
  { "pwrmgt.source", "Power source", nullptr, nullptr, G_INFO, GET, F_INFRA },
  { "pwrmgt.bootreason", "Why it last restarted", nullptr, nullptr, G_INFO, GET, F_INFRA },
  { "pwrmgt.bootmv", "Battery at start", nullptr, nullptr, G_INFO, GET, F_INFRA },
  { "bootloader.ver", "Bootloader (nRF52)", nullptr, nullptr, G_INFO, GET, F_INFRA },
  { "eth.status", "Ethernet", nullptr, nullptr, G_INFO, PLAIN, F_RPT | F_ROOM },
  { "tz.offset", "Time zone", "hours from UTC", nullptr, G_INFO, GETSET, F_COMP },
  { "buzzer", "Buzzer", "on or off", ONOFF, G_INFO, GETSET, F_COMP },
  { "ble.name", "Bluetooth name", "the new name", nullptr, G_INFO, GETSET, F_COMP },
  { "wifi.status", "Wi-Fi state", nullptr, nullptr, G_INFO, GET, F_COMP },
  { "wifi.ip", "Wi-Fi address", nullptr, nullptr, G_INFO, GET, F_COMP },
  { "wifi.enabled", "Wi-Fi", "0 or 1", ZERO1, G_INFO, GETSET, F_COMP },
  { "wifi.ssid", "Wi-Fi network", "its name", nullptr, G_INFO, GETSET, F_COMP },
  { "wifi.pwd", "Wi-Fi password", "the password", nullptr, G_INFO, GETSET, F_COMP },
  { "ui.show_clock", "Clock on its screen", "0 or 1", ZERO1, G_INFO, GETSET, F_COMP },
  { "ui.gps_action", "What its GPS key does", "toggle or once", "toggle|once", G_INFO, GETSET, F_COMP },
  { "ui.nd_name", "Names in its node list", "0 or 1", ZERO1, G_INFO, GETSET, F_COMP },

  { "radio", "Frequency, BW, SF, CR", "MHz,kHz,SF,CR like 910.525,62.5,7,5", "910.525,62.5,7,5", G_RADIO, GETSET, F_ALL },
  { "tempradio", "Try radio settings for a while", "MHz,kHz,SF,CR,minutes", nullptr, G_RADIO, ARGS, F_INFRA },
  { "freq", "Frequency", nullptr, nullptr, G_RADIO, GET, F_ALL },
  { "tx", "Transmit power", "1 to 22 dBm", "22|20|17|14|10", G_RADIO, GETSET, F_ALL },
  { "radio.rxgain", "RX boosted gain", "on or off", ONOFF, G_RADIO, GETSET, F_ALL },
  { "radio.fem.rxgain", "Receive amplifier", "on or off", ONOFF, G_RADIO, GETSET, F_ALL },
  { "radio.fem.txgain", "Transmit amplifier", "on or off", ONOFF, G_RADIO, GETSET, F_ALL },
  { "dutycycle", "Duty cycle limit", "1 to 100 %", "100|50|10|1", G_RADIO, GETSET, F_ALL },
  { "af", "Airtime factor", "0 to 9", nullptr, G_RADIO, GETSET, F_ALL },
  { "int.thresh", "Interference threshold", "a number, 0 is off", nullptr, G_RADIO, GETSET, F_ALL },
  { "cad", "Listen before sending", "on or off", ONOFF, G_RADIO, GETSET, F_ALL },
  { "agc.reset.interval", "AGC reset", "0 to 1020 seconds, 0 is off", nullptr, G_RADIO, GETSET, F_ALL },

  { "repeat", "Repeat packets", "on or off", ONOFF, G_ROUTING, GETSET, F_INFRA },
  { "path.hash.mode", "Path hash size", "0 is 1 byte, 1 is 2, 2 is 3", "0|1|2", G_ROUTING, GETSET, F_ALL },
  { "loop.detect", "Loop detection", "off, minimal, moderate or strict", "off|minimal|moderate|strict", G_ROUTING, GETSET, F_INFRA },
  { "flood.max", "Most hops for a flood", "0 to 64", nullptr, G_ROUTING, GETSET, F_INFRA },
  { "flood.max.unscoped", "Most hops without a region", "0 to 64", nullptr, G_ROUTING, GETSET, F_INFRA },
  { "flood.max.advert", "Most hops for an advert", "0 to 64", nullptr, G_ROUTING, GETSET, F_INFRA },
  { "txdelay", "Flood delay factor", "0 to 2", nullptr, G_ROUTING, GETSET, F_ALL },
  { "direct.txdelay", "Direct delay factor", "0 to 2", nullptr, G_ROUTING, GETSET, F_ALL },
  { "rxdelay", "Receive delay", "0 to 20", nullptr, G_ROUTING, GETSET, F_ALL },
  { "multi.acks", "Extra acks", "0 or 1", ZERO1, G_ROUTING, GETSET, F_ALL },

  { "advert.interval", "Zero-hop advert every", "60 to 240 minutes, 0 is off", "60|120|240|0", G_ADVERTS, GETSET, F_INFRA },
  { "flood.advert.interval", "Flood advert every", "3 to 168 hours, 0 is off", "12|24|48|0", G_ADVERTS, GETSET, F_INFRA },
  { "advert.loc", "Location in adverts", "none, share or prefs", "none|share|prefs", G_ADVERTS, GETSET, F_INFRA },

  { "password", "Admin password", "the new password", nullptr, G_ACCESS, ARGS, F_INFRA },
  { "guest.password", "Guest password", "the new password", nullptr, G_ACCESS, GETSET, F_INFRA },
  { "ro.password", "Read-only password", "the new password", nullptr, G_ACCESS, GETSET, F_INFRA },
  { "setperm", "What one contact may do", "key, then 0 guest to 3 admin", nullptr, G_ACCESS, ARGS, F_INFRA },
  { "allow.read.only", "Reading without a password", "on or off", ONOFF, G_ACCESS, GETSET, F_ROOM },
  { "pin", "Bluetooth PIN", "6 digits", nullptr, G_ACCESS, SET, F_COMP },

  { "region", "All its regions", nullptr, nullptr, G_REGIONS, PLAIN, F_RPT | F_ROOM },
  { "region get", "One region", "name, or *", nullptr, G_REGIONS, ARGS, F_RPT | F_ROOM },
  { "region put", "Add a region", "name", nullptr, G_REGIONS, ARGS, F_RPT | F_ROOM },
  { "region remove", "Remove a region", "name", nullptr, G_REGIONS, ARGS, F_RPT | F_ROOM },
  { "region allowf", "Let a region's floods through", "name, or *", nullptr, G_REGIONS, ARGS, F_RPT | F_ROOM },
  { "region denyf", "Stop a region's floods", "name, or *", nullptr, G_REGIONS, ARGS, F_RPT | F_ROOM },
  { "region home", "Home region", "name", nullptr, G_REGIONS, BARE, F_RPT | F_ROOM },
  { "region default", "Default scope", "name, or <null> for none", nullptr, G_REGIONS, BARE, F_RPT | F_ROOM },
  { "region def", "Add several at once", "names, each inside the one before", nullptr, G_REGIONS, ARGS, F_RPT | F_ROOM },
  { "region load", "Add one to a new list", "name, then F to let floods through", nullptr, G_REGIONS, ARGS, F_RPT | F_ROOM },
  { "region save", "Keep the region changes", nullptr, nullptr, G_REGIONS, PLAIN, F_RPT | F_ROOM },

  { "gps", "GPS state", "on or off", ONOFF, G_GPS, BARE, F_ALL },
  { "gps fix", "Last GPS fix", nullptr, nullptr, G_GPS, PLAIN, F_ALL },
  { "gps sync", "Set its clock from GPS", nullptr, nullptr, G_GPS, PLAIN, F_ALL },
  { "gps once", "Get one fix now", nullptr, nullptr, G_GPS, PLAIN, F_ALL },
  { "gps period", "Time between fixes", "like 10m, 0 is always on", "0|10m|1h|1d", G_GPS, BARE, F_ALL },
  { "gps firstfix", "Longest wait for a first fix", "like 5m", nullptr, G_GPS, BARE, F_ALL },
  { "gps fix_stats", "How long fixes took", nullptr, nullptr, G_GPS, PLAIN, F_ALL },
  { "gps diag", "GPS receiver details", nullptr, nullptr, G_GPS, PLAIN, F_ALL },
  { "gps setloc", "Use the fix as its location", nullptr, nullptr, G_GPS, PLAIN, F_INFRA },

  { "sensor list", "Its sensors", nullptr, nullptr, G_SENSORS, PLAIN, F_INFRA },
  { "sensor get", "Read one", "name", nullptr, G_SENSORS, ARGS, F_INFRA },
  { "sensor set", "Change one", "name and value", nullptr, G_SENSORS, ARGS, F_INFRA },

  { "bridge.type", "Bridge type", nullptr, nullptr, G_BRIDGE, GET, F_RPT },
  { "bridge.enabled", "Bridge", "on or off", ONOFF, G_BRIDGE, GETSET, F_RPT },
  { "bridge.delay", "Bridge delay", "0 to 10000 ms", nullptr, G_BRIDGE, GETSET, F_RPT },
  { "bridge.source", "Which packets it bridges", "logRx or logTx", "logRx|logTx", G_BRIDGE, GETSET, F_RPT },
  { "bridge.baud", "RS-232 speed", "baud", "9600|19200|38400|57600|115200", G_BRIDGE, GETSET, F_RPT },
  { "bridge.channel", "ESP-NOW channel", "1 to 14", nullptr, G_BRIDGE, GETSET, F_RPT },
  { "bridge.secret", "ESP-NOW secret", "up to 15 characters", nullptr, G_BRIDGE, GETSET, F_RPT },
};
const int CMD_N = sizeof(CMDS) / sizeof(CMDS[0]);

const char* groupName(int g) {
  static const char* N[G_COUNT] = { "Actions", "Info", "Radio", "Routing", "Adverts", "Access", "Regions", "GPS", "Sensors", "Bridge" };
  return g >= 0 && g < G_COUNT ? N[g] : "";
}

bool canGet(const Cmd& c) { return c.form != ARGS && c.form != SET; }
bool canSet(const Cmd& c) { return c.form == GETSET || c.form == SET || c.form == ARGS || c.form == BARE; }

void line(const Cmd& c, bool get, char* out, size_t n) {
  const char* verb = c.form == GETSET || c.form == SET || c.form == GET ? (get ? "get " : "set ") : "";
  snprintf(out, n, "%s%s%s", verb, c.name, get ? "" : " ");
}

// text starts with p, letter case aside
static bool starts(const char* text, const char* p) { return strncasecmp(text, p, strlen(p)) == 0; }

const Cmd* find(const char* text) {
  if (!text) return nullptr;
  while (*text == ' ') text++;
  const Cmd* best = nullptr; size_t bl = 0;
  for (int i = 0; i < CMD_N; i++) {
    for (int g = 0; g < 2; g++) {
      if (g ? !canGet(CMDS[i]) : !canSet(CMDS[i])) continue;
      char l[48]; line(CMDS[i], g, l, sizeof(l));
      size_t n = strlen(l); while (n && l[n - 1] == ' ') l[--n] = 0;
      if (n < bl || !starts(text, l) || (text[n] && text[n] != ' ')) continue;
      if (n > bl || !best) { best = &CMDS[i]; bl = n; }
    }
  }
  return best;
}

// where the value starts in the text, or -1: "set tx 2" -> 7, "set tx" -> -1
static int value_at(const char* text, const Cmd& c) {
  if (!canSet(c)) return -1;
  char l[48]; line(c, false, l, sizeof(l));
  return starts(text, l) ? (int)strlen(l) : -1;
}

void tidy(char* text) {
  if (!text) return;
  size_t n = strlen(text), lead = 0;
  while (text[lead] == ' ') lead++;
  while (n > lead && text[n - 1] == ' ') n--;
  memmove(text, text + lead, n - lead); text[n - lead] = 0;
  const Cmd* c = find(text);
  if (!c) return;
  char l[48];
  for (int g = 0; g < 2; g++) {
    if (g ? !canGet(*c) : !canSet(*c)) continue;
    line(*c, g, l, sizeof(l));
    size_t k = strlen(l); while (k && l[k - 1] == ' ') k--;
    if (strncasecmp(text, l, k) == 0 && (!text[k] || text[k] == ' ')) { memcpy(text, l, k); break; }
  }
  int v = c->values ? value_at(text, *c) : -1;
  if (v < 0) return;
  for (const char* p = c->values; *p; ) {
    const char* e = strchr(p, '|'); size_t k = e ? (size_t)(e - p) : strlen(p);
    if (strlen(text + v) == k && strncasecmp(text + v, p, k) == 0) { memcpy(text + v, p, k); return; }
    p += k + (e ? 1 : 0);
  }
}

bool asksForList(const char* text) {
  while (*text == ' ') text++;
  size_t n = strlen(text); while (n && text[n - 1] == ' ') n--;
  return (n == 1 && *text == '?') || (n == 4 && strncasecmp(text, "help", 4) == 0) || (n == 8 && strncasecmp(text, "commands", 8) == 0);
}

bool needsValue(const char* text) {
  const Cmd* c = find(text);
  if (!c) return false;
  while (*text == ' ') text++;
  char l[48]; line(*c, false, l, sizeof(l));
  size_t n = strlen(l); while (n && l[n - 1] == ' ') l[--n] = 0;
  if (c->form == BARE || !canSet(*c) || !starts(text, l)) return false;
  for (const char* p = text + n; *p; p++) if (*p != ' ') return false;
  return strcmp(c->name, "ro.password") != 0;   // "set ro.password" alone clears it
}

static bool has(const Offer* o, int n, const char* t) { for (int i = 0; i < n; i++) if (strcasecmp(o[i].text, t) == 0) return true; return false; }

int offers(const char* typed, uint8_t type, Offer* out, int max) {
  int n = 0;
  if (!typed || max <= 0) return 0;
  while (*typed == ' ') typed++;
  auto add = [&](const char* t, bool complete) {
    if (n >= max || strcasecmp(t, typed) == 0 || has(out, n, t)) return;
    snprintf(out[n].text, sizeof(out[n].text), "%s", t); out[n].complete = complete; n++;
  };
  // the values the command takes, once it is typed
  const Cmd* c = find(typed);
  int v = c && c->values ? value_at(typed, *c) : -1;
  if (v >= 0) {
    for (const char* p = c->values; *p; ) {
      const char* e = strchr(p, '|'); size_t l = e ? (size_t)(e - p) : strlen(p);
      char t[64]; snprintf(t, sizeof(t), "%.*s%.*s", v, typed, (int)l, p);
      if (starts(t, typed)) add(t, true);
      p += l + (e ? 1 : 0);
    }
  }
  if (!*typed) {   // nothing typed: what people ask a node first
    static const char* FIRST[] = { "ver", "clock", "neighbors", "get radio", "get tx", "get repeat", "advert", "clock sync", "set " , "get " };
    for (const char* f : FIRST) { const Cmd* k = find(f); if (!k || (k->types & type)) add(f, f[strlen(f) - 1] != ' '); }
    return n;
  }
  char l[48];
  for (int pass = 0; pass < 3; pass++)   // begins with it, then a word of its name, then a word of its meaning
    for (int i = 0; i < CMD_N && n < max; i++) {
      if (!(CMDS[i].types & type)) continue;
      for (int g = 1; g >= 0; g--) {
        if (g ? !canGet(CMDS[i]) : !canSet(CMDS[i])) continue;
        if (!g && CMDS[i].form == BARE && pass) continue;
        line(CMDS[i], g, l, sizeof(l));
        if (pass == 0) { if (starts(l, typed)) add(l, g); continue; }
        // "power" finds "get pwrmgt.source" and "get tx"; "ra" offers "get radio" before "clock sync" (its text says radio)
        bool hit = false;
        const char* w = pass == 1 ? CMDS[i].name : CMDS[i].what;
        for (const char* p = w; *p && !hit; p++)
          if ((p == w || p[-1] == ' ' || p[-1] == '.') && starts(p, typed)) hit = true;
        if (hit) add(l, g);
      }
    }
  return n;
}

const char* warning(const char* text) {
  if (!text) return nullptr;
  while (*text == ' ') text++;
  struct W { const char* p; const char* why; };
  static const W WARN[] = {
    { "reboot", "It restarts and is off the air for a few seconds." },
    { "clkreboot", "Its clock is reset and it restarts." },
    { "poweroff", "It turns off. Someone has to go there to turn it on again." },
    { "shutdown", "It turns off. Someone has to go there to turn it on again." },
    { "start ota", "It opens its own Wi-Fi for an update. Someone has to be near it." },
    { "set radio", "Wrong values cut it off from the mesh. Check them first." },
    { "set freq", "A wrong frequency cuts it off from the mesh." },
    { "set repeat off", "It stops passing on packets for others." },
    { "password", "You need the new password for the next login." },
    { "set prv.key", "It becomes a different node on the mesh." },
    { "clear stats", "Its counters go back to zero." },
    { "log erase", "Its packet log is erased." },
    { "erase", "Everything on it is erased." },
  };
  for (const W& w : WARN) { size_t n = strlen(w.p); if (starts(text, w.p) && (text[n] == 0 || text[n] == ' ')) return w.why; }
  return nullptr;
}

}
