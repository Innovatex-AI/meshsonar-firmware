// Repeater stats push: schedule, alerts, owner commands and sending. Board independent: everything a repeater knows comes
// through StatsPushHost, which the repeater firmware implements (StatsPushHost.cpp for MeshCore's simple_repeater).
#pragma once

#include <Arduino.h>
#include <Mesh.h>
#include <helpers/IdentityStore.h>   // FILESYSTEM
#include "StatsPushCodec.h"

#ifndef STATS_PUSH_MIN_MINUTES
  #define STATS_PUSH_MIN_MINUTES 180     // shortest interval an owner can set
#endif
#ifndef STATS_PUSH_DEFAULT_MINUTES
  #define STATS_PUSH_DEFAULT_MINUTES 360
#endif
#ifndef STATS_PUSH_ALWAYS_FULL
  #define STATS_PUSH_ALWAYS_FULL 0        // 1 = neighbors, radio and regions in every report (test builds)
#endif
#define STATS_PUSH_MAX_NEIGHBOURS 50
#define STATS_PUSH_MAX_HOPS 3

class StatsPushHost {
 public:
  virtual ~StatsPushHost() {}
  virtual uint16_t spBattMv() = 0;
  virtual void spBasic(statspush::Basic& b) = 0;      // firmware, temperature, noise, totals, queue, board, reset reason
  virtual void spLink(statspush::Link& l) = 0;
  virtual int spNeighbours(statspush::Neighbor* out, int max) = 0;   // strongest first
  virtual void spRadio(statspush::Radio& r) = 0;
  virtual void spRegions(char* out, int len) = 0;
  virtual int spSensors(uint8_t* out, int max) = 0;   // CayenneLPP bytes
  virtual bool spGps(bool& present, bool& fix, uint8_t& sats) = 0;
  virtual bool spMemory(uint16_t& heap_kb, uint16_t& fs_free_kb) = 0;
  virtual bool spWifi(int8_t& rssi, bool& connected) = 0;
  virtual void spFlood(mesh::Packet* pkt) = 0;        // flood in the repeater's default region
};

enum StatsPushRoute : uint8_t { SP_ROUTE_ZERO = 0, SP_ROUTE_PATH = 1, SP_ROUTE_FLOOD = 2 };

struct StatsPushPrefs {
  uint8_t magic, version;
  uint8_t enabled, alerts;
  uint16_t fields;            // statspush::fieldBit mask
  uint16_t interval_min;
  uint16_t slow_hours;        // neighbors, radio and regions
  uint8_t route, hop_size, hop_count;
  uint8_t hops[STATS_PUSH_MAX_HOPS * 3];
  uint16_t restarts;
};

class StatsPush {
 public:
  StatsPush(mesh::Mesh& mesh, StatsPushHost& host);
  void begin(FILESYSTEM* fs);
  void loop();
  // true when the command was one of ours ("push ...", "get push", "set push...."); reply is then filled
  bool handleCommand(const char* command, char* reply);

 private:
  mesh::Mesh& _mesh;
  StatsPushHost& _host;
  FILESYSTEM* _fs;
  StatsPushPrefs _prefs;
  mesh::GroupChannel _channel;

  statspush::Report _report;
  statspush::Kind _kind;
  uint32_t _report_time;
  int _next_part;
  unsigned long _part_at;

  uint64_t _uptime_ms;
  unsigned long _last_ms, _next_report_at, _next_sample_at, _last_now_at, _last_flood_at, _last_slow_at;
  bool _slow_sent, _flooded, _flood_this, _asked_now, _restart_pending;
  uint16_t _batt_min, _batt_max;
  int _nb_offset;

  // alerts
  unsigned long _alert_window_at;
  uint8_t _alerts_in_window;
  bool _batt_low;
  int16_t _noise_base;
  uint8_t _noise_high_count;

  void defaults();
  void load();
  void save();
  bool clockSet();
  void build(bool everything);
  void sample();
  void alert(statspush::Alert a, int16_t value);
  void sendPart(int i);
  void schedule(unsigned long delay_ms);
  void status(char* reply);
  bool setPath(const char* value, char* reply);
};
