#include "StatsPush.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

using namespace statspush;

#define PREFS_FILE  "/push_prefs"
#define PREFS_MAGIC 0x5B
#define BATT_LOW_MV 3500
#define BATT_OK_MV  3600

static const char* FIELD_NAMES[] = { "basic", "link", "neighbors", "radio", "regions", "sensors", "gps", "memory", "wifi" };
static const int FIELD_COUNT = 9;

static bool passed(unsigned long at) { return (long)(millis() - at) >= 0; }

StatsPush::StatsPush(mesh::Mesh& mesh, StatsPushHost& host) : _mesh(mesh), _host(host), _fs(NULL) {
  _next_part = 0;
  _part_at = _last_now_at = _last_flood_at = _last_slow_at = _alert_window_at = 0;
  _slow_sent = _flooded = _flood_this = _asked_now = _batt_low = _restart_pending = false;
  _uptime_ms = 0;
  _batt_min = _batt_max = 0;
  _nb_offset = 0;
  _alerts_in_window = 0;
  _noise_base = 0;
  _noise_high_count = 0;
  _kind = KIND_REPORT;
  _report_time = 0;
}

void StatsPush::defaults() {
  memset(&_prefs, 0, sizeof(_prefs));
  _prefs.magic = PREFS_MAGIC;
  _prefs.version = 1;
  _prefs.enabled = 1;
  _prefs.alerts = 1;
  _prefs.fields = fieldBit(SEC_BASIC);
  _prefs.interval_min = STATS_PUSH_DEFAULT_MINUTES;
  _prefs.slow_hours = 24;
  _prefs.route = SP_ROUTE_ZERO;       // one transmission, nobody relays
}

void StatsPush::load() {
  defaults();
#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
  File f = _fs->open(PREFS_FILE);
#else
  File f = _fs->open(PREFS_FILE, "r");
#endif
  if (!f) return;
  StatsPushPrefs p;
  if (f.read((uint8_t*)&p, sizeof(p)) == sizeof(p) && p.magic == PREFS_MAGIC && p.version == 1) {
    _prefs = p;
    if (_prefs.interval_min < STATS_PUSH_MIN_MINUTES) _prefs.interval_min = STATS_PUSH_MIN_MINUTES;
    if (_prefs.hop_count > STATS_PUSH_MAX_HOPS || _prefs.hop_size > 3) { _prefs.route = SP_ROUTE_ZERO; _prefs.hop_count = 0; }
  }
  f.close();
}

void StatsPush::save() {
#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
  _fs->remove(PREFS_FILE);
  File f = _fs->open(PREFS_FILE, FILE_O_WRITE);
#elif defined(RP2040_PLATFORM)
  File f = _fs->open(PREFS_FILE, "w");
#else
  File f = _fs->open(PREFS_FILE, "w", true);
#endif
  if (!f) return;
  f.write((const uint8_t*)&_prefs, sizeof(_prefs));
  f.close();
}

void StatsPush::begin(FILESYSTEM* fs) {
  _fs = fs;
  load();
  _prefs.restarts++;
  save();
  // channel "#meshsonar-stats", derived the way clients derive a hashtag channel
  memset(&_channel, 0, sizeof(_channel));
  mesh::Utils::sha256(_channel.secret, 16, (const uint8_t*)CHANNEL_NAME, strlen(CHANNEL_NAME));
  mesh::Utils::sha256(_channel.hash, sizeof(_channel.hash), _channel.secret, 16);
  _last_ms = millis();
  _next_sample_at = millis() + 30000;
  _restart_pending = true;
  schedule(120000);   // first report two minutes after a start
}

void StatsPush::schedule(unsigned long delay_ms) { _next_report_at = millis() + delay_ms; }

// the signature carries the time, so nothing is sent before the clock has been set
bool StatsPush::clockSet() { return _mesh.getRTCClock()->getCurrentTime() > 1767225600UL; }   // 2026-01-01

void StatsPush::sample() {
  uint16_t mv = _host.spBattMv();
  if (mv > 0) {
    if (_batt_min == 0 || mv < _batt_min) _batt_min = mv;
    if (mv > _batt_max) _batt_max = mv;
    if (!_batt_low && mv < BATT_LOW_MV) { _batt_low = true; alert(ALERT_BATTERY_LOW, (int16_t)mv); }
    else if (_batt_low && mv > BATT_OK_MV) _batt_low = false;
  }
  Basic b = {};
  _host.spBasic(b);
  if (b.noise_dbm != 0) {
    if (_noise_base == 0) _noise_base = b.noise_dbm;
    if (b.noise_dbm > _noise_base + 10) {
      if (++_noise_high_count == 5) alert(ALERT_NOISE_JUMP, b.noise_dbm);
    } else {
      _noise_high_count = 0;
      // the normal level follows slowly: 1 dB per quiet sample
      if (b.noise_dbm > _noise_base) _noise_base++;
      else if (b.noise_dbm < _noise_base) _noise_base--;
    }
  }
}

void StatsPush::build(bool everything) {
  _report.clear();
  _kind = KIND_REPORT;
  uint16_t want = _prefs.fields;
  bool slow = STATS_PUSH_ALWAYS_FULL || everything || !_slow_sent || (millis() - _last_slow_at) >= (unsigned long)_prefs.slow_hours * 3600000UL;

  if (want & fieldBit(SEC_BASIC)) {
    Basic b = {};
    _host.spBasic(b);
    b.batt_mv = _host.spBattMv();
    b.batt_min_mv = _batt_min ? _batt_min : b.batt_mv;
    b.batt_max_mv = _batt_max ? _batt_max : b.batt_mv;
    b.uptime_h = (uint16_t)(_uptime_ms / 3600000UL);
    b.restarts = _prefs.restarts;
    _report.addBasic(b);
  }
  if (want & fieldBit(SEC_LINK)) { Link l = {}; _host.spLink(l); _report.addLink(l); }
  if (slow && (want & fieldBit(SEC_RADIO))) { Radio r = {}; _host.spRadio(r); _report.addRadio(r); }
  if (slow && (want & fieldBit(SEC_REGIONS))) {
    char names[96];
    names[0] = 0;
    _host.spRegions(names, sizeof(names));
    _report.addRegions(names);
  }
  if (want & fieldBit(SEC_SENSORS)) {
    uint8_t lpp[40];
    int n = _host.spSensors(lpp, sizeof(lpp));
    if (n > 0) _report.add(SEC_SENSORS, lpp, n);
  }
  bool present = false, fix = false, wifi_up = false;
  uint8_t sats = 0;
  uint16_t heap = 0, fs_free = 0;
  int8_t rssi = 0;
  if ((want & fieldBit(SEC_GPS)) && _host.spGps(present, fix, sats)) _report.addGps(present, fix, sats);
  if ((want & fieldBit(SEC_MEMORY)) && _host.spMemory(heap, fs_free)) _report.addMemory(heap, fs_free);
  if ((want & fieldBit(SEC_WIFI)) && _host.spWifi(rssi, wifi_up)) _report.addWifi(rssi, wifi_up);

  // neighbors last: they fill whatever the three parts have left, and the rest go next time
  if (slow && (want & fieldBit(SEC_NEIGHBORS))) {
    Neighbor list[STATS_PUSH_MAX_NEIGHBOURS];
    int count = _host.spNeighbours(list, STATS_PUSH_MAX_NEIGHBOURS);
    int sent = _report.addNeighbors(list, count, _nb_offset);
    _nb_offset = (count > 0 && sent < count) ? (_nb_offset + sent) % count : 0;
  }
  if (slow) { _slow_sent = true; _last_slow_at = millis(); }
}

void StatsPush::sendPart(int i) {
  uint8_t data[MAX_DATA];
  uint8_t msg[MAX_DATA + 2];
  int n = frame(data, _kind, _report, i, _mesh.self_id.pub_key, _report_time);
  int m = signedMessage(msg, data, n);
  _mesh.self_id.sign(&data[n], msg, m);
  n += SIG_LEN;

  uint8_t plain[3 + MAX_DATA];
  plain[0] = (uint8_t)(DATA_TYPE & 0xFF);
  plain[1] = (uint8_t)(DATA_TYPE >> 8);
  plain[2] = (uint8_t)n;
  memcpy(&plain[3], data, n);
  mesh::Packet* pkt = _mesh.createGroupDatagram(PAYLOAD_TYPE_GRP_DATA, _channel, plain, 3 + n);
  if (!pkt) return;

  // a flood at most once a day (all parts of one report); otherwise it goes to whoever hears it directly
  if (i == 0) {
    _flood_this = _prefs.route == SP_ROUTE_FLOOD && (!_flooded || millis() - _last_flood_at >= 86400000UL);
    if (_flood_this) { _flooded = true; _last_flood_at = millis(); }
  }
  if (_flood_this) {
    _host.spFlood(pkt);
  } else if (_prefs.route == SP_ROUTE_PATH && _prefs.hop_count > 0) {
    uint8_t path_len = (uint8_t)(((_prefs.hop_size - 1) << 6) | _prefs.hop_count);
    _mesh.sendDirect(pkt, _prefs.hops, path_len);
  } else {
    _mesh.sendZeroHop(pkt);
  }
}

void StatsPush::alert(Alert a, int16_t value) {
  if (!_prefs.enabled || !_prefs.alerts || !clockSet() || _next_part < _report.parts()) return;
  if (_alerts_in_window == 0 || millis() - _alert_window_at >= 3600000UL) { _alerts_in_window = 0; _alert_window_at = millis(); }
  if (_alerts_in_window >= 3) return;
  _alerts_in_window++;
  _report.clear();
  _report.addAlert(a, value);
  _kind = KIND_ALERT;
  _report_time = _mesh.getRTCClock()->getCurrentTimeUnique();
  _next_part = 0;
  _part_at = millis();
}

void StatsPush::loop() {
  unsigned long now = millis();
  _uptime_ms += (uint32_t)(now - _last_ms);
  _last_ms = now;
  if (!_prefs.enabled) return;

  if (passed(_next_sample_at)) {
    _next_sample_at = now + 60000;
    sample();
    if (_restart_pending && clockSet()) {
      Basic b = {};
      _host.spBasic(b);
      alert(ALERT_RESTART, b.reset_reason);
      _restart_pending = false;
    }
  }

  if (_next_part < _report.parts()) {   // parts still to go, 20 to 40 s apart
    if (passed(_part_at)) {
      sendPart(_next_part++);
      _part_at = millis() + 20000 + _mesh.getRNG()->nextInt(0, 20000);
    }
    return;
  }

  if (passed(_next_report_at)) {
    if (!clockSet()) { schedule(600000); return; }
    build(_asked_now);
    _asked_now = false;
    _report_time = _mesh.getRTCClock()->getCurrentTimeUnique();
    _next_part = 0;
    _part_at = millis();
    _batt_min = _batt_max = 0;
    // 5% jitter so repeaters started together drift apart
    unsigned long period = (unsigned long)_prefs.interval_min * 60000UL;
    schedule(period - period / 20 + _mesh.getRNG()->nextInt(0, period / 10));
  }
}

void StatsPush::status(char* reply) {
  char fields[80];
  int n = 0;
  fields[0] = 0;
  for (int i = 0; i < FIELD_COUNT; i++) {
    if (_prefs.fields & (1u << i)) n += snprintf(&fields[n], sizeof(fields) - n, "%s%s", n ? "," : "", FIELD_NAMES[i]);
  }
  const char* route = _prefs.route == SP_ROUTE_FLOOD ? "flood" : _prefs.route == SP_ROUTE_PATH ? "path" : "zero";
  snprintf(reply, 160, "%s %um slow %uh alerts %s path %s: %s", _prefs.enabled ? "on" : "off", _prefs.interval_min,
           _prefs.slow_hours, _prefs.alerts ? "on" : "off", route, fields);
}

static int hexVal(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

bool StatsPush::setPath(const char* v, char* reply) {
  if (strcmp(v, "zero") == 0) { _prefs.route = SP_ROUTE_ZERO; _prefs.hop_count = 0; return true; }
  if (strcmp(v, "flood") == 0) { _prefs.route = SP_ROUTE_FLOOD; _prefs.hop_count = 0; return true; }
  uint8_t hops[STATS_PUSH_MAX_HOPS * 3];
  int count = 0, size = 0, len = 0;
  while (*v) {
    int digits = 0;
    while (v[digits] && v[digits] != ',') digits++;
    if (count >= STATS_PUSH_MAX_HOPS || (digits != 2 && digits != 4 && digits != 6) || (size && digits != size * 2)) {
      strcpy(reply, "Err - path: zero, flood, or up to 3 repeater IDs of the same length, e.g. a1b2,c3d4");
      return false;
    }
    size = digits / 2;
    for (int i = 0; i < size; i++) {
      int h = hexVal(v[i * 2]), l = hexVal(v[i * 2 + 1]);
      if (h < 0 || l < 0) { strcpy(reply, "Err - path: not hex"); return false; }
      hops[len++] = (uint8_t)(h << 4 | l);
    }
    count++;
    v += digits;
    if (*v == ',') v++;
  }
  if (!count) { strcpy(reply, "Err - path: zero, flood, or repeater IDs"); return false; }
  _prefs.route = SP_ROUTE_PATH;
  _prefs.hop_size = size;
  _prefs.hop_count = count;
  memcpy(_prefs.hops, hops, len);
  return true;
}

bool StatsPush::handleCommand(const char* command, char* reply) {
  while (*command == ' ') command++;
  if (strcmp(command, "get push") == 0) { status(reply); return true; }

  if (strcmp(command, "push on") == 0 || strcmp(command, "push off") == 0) {
    _prefs.enabled = command[6] == 'n';
    save();
    if (_prefs.enabled) schedule(5000);
    else _next_part = _report.parts();
    status(reply);
    return true;
  }
  if (strcmp(command, "push now") == 0) {
    if (!_prefs.enabled) strcpy(reply, "Err - push is off");
    else if (!clockSet()) strcpy(reply, "Err - clock not set");
    else if (_last_now_at && millis() - _last_now_at < 600000UL) strcpy(reply, "Err - once in 10 minutes");
    else {
      _last_now_at = millis();
      _asked_now = true;
      schedule(2000);
      strcpy(reply, "OK - sending");
    }
    return true;
  }
  if (strncmp(command, "set push.", 9) != 0) return false;
  const char* c = command + 9;

  if (strncmp(c, "fields ", 7) == 0) {
    uint16_t mask = 0;
    const char* v = c + 7;
    while (*v) {
      int n = 0;
      while (v[n] && v[n] != ',') n++;
      int i = 0;
      while (i < FIELD_COUNT && !((int)strlen(FIELD_NAMES[i]) == n && strncmp(FIELD_NAMES[i], v, n) == 0)) i++;
      if (i == FIELD_COUNT && !(n == 3 && strncmp(v, "all", 3) == 0)) { strcpy(reply, "Err - unknown field"); return true; }
      mask |= (i == FIELD_COUNT) ? (uint16_t)((1u << FIELD_COUNT) - 1) : (uint16_t)(1u << i);
      v += n;
      if (*v == ',') v++;
    }
    _prefs.fields = mask;
    _slow_sent = false;
  } else if (strncmp(c, "interval ", 9) == 0) {
    const char* v = c + 9;
    if (!*v) { strcpy(reply, "Err - interval in hours, or minutes with m"); return true; }
    long n = atol(v);
    long mins = v[strlen(v) - 1] == 'm' ? n : n * 60;   // hours unless it ends in m
    if (mins < STATS_PUSH_MIN_MINUTES || mins > 7L * 24 * 60) {
      snprintf(reply, 160, "Err - %d minutes to 168 hours", STATS_PUSH_MIN_MINUTES);
      return true;
    }
    _prefs.interval_min = (uint16_t)mins;
    schedule((unsigned long)mins * 60000UL);
  } else if (strncmp(c, "neighbors ", 10) == 0) {
    long h = atol(c + 10);
    if (h < 1 || h > 168) { strcpy(reply, "Err - 1 to 168 hours"); return true; }
    _prefs.slow_hours = (uint16_t)h;
  } else if (strcmp(c, "alerts on") == 0 || strcmp(c, "alerts off") == 0) {
    _prefs.alerts = c[8] == 'n';
  } else if (strncmp(c, "path ", 5) == 0) {
    if (!setPath(c + 5, reply)) return true;
  } else {
    strcpy(reply, "Err - set push.fields|interval|neighbors|alerts|path");
    return true;
  }
  save();
  status(reply);
  return true;
}
