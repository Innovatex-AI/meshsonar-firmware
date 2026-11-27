#pragma once
#include <Arduino.h>
namespace MSUplink { struct Stats { uint32_t heard_total, heard_hour, sent_total, sent_hour, dropped, logged, log_bytes, pending_old, gps_points; int8_t best_snr4; bool mqtt_connected; };
  struct RfPkt { uint32_t ts, ms; int8_t snr4, rssi; uint8_t len; uint8_t raw[40]; };
  static int recentPackets(RfPkt* o, int max) { int n = max < 30 ? max : 30; for (int i = 0; i < n; i++) { memset(&o[i], 0, sizeof(RfPkt)); o[i].ts = 1764000000; o[i].ms = millis() - i * 2000; o[i].snr4 = (int8_t)(i * 3 - 20); o[i].rssi = -90 - i; o[i].len = 30; o[i].raw[0] = (uint8_t)((i % 6) << 2 | 1); o[i].raw[1] = (uint8_t)(i % 3); } return n; }
  static uint32_t packetsSeen() { return 99; } static bool captureOn() { return true; } static int uniqueLastHops(int) { return 4; } static void hourly(uint16_t o[24]) { for (int i = 0; i < 24; i++) o[i] = i; }
  static void getStats(Stats& s) { memset(&s, 0, sizeof s); } static const char* stateText() { return "ok"; } static bool shareOn() { return true; } static const char* iata() { return "CMH"; } }
