#include "MSPayload.h"
#include "MSToken.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

namespace MSPayload {

void jsonName(const char* s, char* out, size_t n) {
  size_t o = 0;
  for (; *s && o + 2 < n; s++) { if (*s == '"' || *s == '\\') out[o++] = '\\'; if ((uint8_t)*s >= 0x20) out[o++] = *s; }
  out[o] = 0;
}

void isoTime(uint32_t ts, uint16_t ms, char* out, size_t n) {
  time_t t = ts; struct tm g; gmtime_r(&t, &g);
  snprintf(out, n, "%04d-%02d-%02dT%02d:%02d:%02d.%03u000+00:00", g.tm_year + 1900, g.tm_mon + 1, g.tm_mday, g.tm_hour, g.tm_min, g.tm_sec, ms);
}

int topic(char* out, size_t n, const char* iata, const char* key_hex, const char* sub) {
  int k = snprintf(out, n, "meshcore/%s/%s/%s", iata, key_hex, sub);
  return (k < 0 || (size_t)k >= n) ? -1 : k;
}

int packetBody(char* body, size_t n, const char* name, const char* key_hex, const char* ts, int8_t snr4, int8_t rssi,
               const uint8_t* raw, int len, bool backlog) {
  int o = snprintf(body, n, "{\"origin\":\"%s\",\"origin_id\":\"%s\",\"timestamp\":\"%s\",\"type\":\"PACKET\",\"direction\":\"rx\",\"SNR\":%.2f,\"RSSI\":%d,\"raw\":\"",
                   name, key_hex, ts, snr4 / 4.0f, rssi);
  if (o < 0 || (size_t)(o + 2 * len + 20) >= n) return -1;
  MSToken::hexUpper(raw, len, body + o); o += 2 * len;
  o += snprintf(body + o, n - o, backlog ? "\",\"backlog\":true}" : "\"}");
  return o;
}

#ifndef MS_CORE_VERSION   // src/net/MSFwId.h in firmware builds; the host tests build this file alone
#define MS_CORE_VERSION "v1.19.0"
#endif

int statusBody(char* body, size_t n, const Status& s) {
  int o = snprintf(body, n,
    "{\"status\":\"online\",\"origin\":\"%s\",\"origin_id\":\"%s\",\"timestamp\":\"%s\",\"model\":\"%s\","
    "\"firmware_version\":\"meshsonar-fw %s (MeshCore companion-" MS_CORE_VERSION ")\",\"radio\":\"%.3f,%g,%d,%d\","
    "\"stats\":{\"uptime_secs\":%lu,\"battery_mv\":%u,\"packets_received\":%lu}}",
    s.name, s.key_hex, s.ts_iso, s.model, s.fw_version, s.freq, s.bw, s.sf, s.cr, (unsigned long)s.uptime_s,
    s.battery_mv, (unsigned long)s.packets_received);
  if (o < 0 || (size_t)o >= n) return -1;
  if (s.meshsonar_json && s.meshsonar_json[0]) {   // replace the closing brace with ,"meshsonar":{...}}
    size_t x = strlen(s.meshsonar_json);
    if ((size_t)o + x + 14 >= n) return -1;
    o--;
    o += snprintf(body + o, n - o, ",\"meshsonar\":%s}", s.meshsonar_json);
  }
  return o;
}

int statusExtra(char* out, size_t n, const char* fw, const char* core, const char* board, bool capture, bool share,
                bool wardrive, bool linked, int app_api) {
  int o = snprintf(out, n, "{\"fw\":\"%s\",\"core\":\"%s\",\"board\":\"%s\",\"capture\":%s,\"share\":%s,\"wardrive\":%s,\"linked\":%s,\"app_api\":%d}",
                   fw, core, board, capture ? "true" : "false", share ? "true" : "false", wardrive ? "true" : "false", linked ? "true" : "false", app_api);
  return (o < 0 || (size_t)o >= n) ? -1 : o;
}

}  // namespace MSPayload
