#include "MSPayload.h"
#include "MSToken.h"
#include "MSSha256.h"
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

bool decode(const uint8_t* raw, int len, Decoded& d) {
  if (!raw || len < 2) return false;
  int i = 0;
  uint8_t header = raw[i++];
  d.route_type = header & 0x03;
  d.payload_type = (header >> 2) & 0x0F;
  if (d.route_type == 0 || d.route_type == 3) { if (len < i + 4) return false; i += 4; }   // transport codes
  if (i >= len) return false;
  uint8_t path_len = raw[i++];
  d.path_hash_size = (uint8_t)((path_len >> 6) + 1);
  d.hops = path_len & 63;
  if (d.path_hash_size > 3) return false;                       // Packet::isValidPathLen
  int bl = d.hops * d.path_hash_size;
  if (bl > 64 || i + bl >= len) return false;
  d.path = raw + i; i += bl;
  d.payload_len = len - i;
  MSSha256 s;
  s.update(&d.payload_type, 1);
  if (d.payload_type == 9) s.update(&path_len, 1);              // TRACE: the path length byte too
  s.update(raw + i, d.payload_len);
  s.finish(d.hash, 8);
  return true;
}

int packetBody(char* body, size_t n, const char* name, const char* key_hex, const char* ts, int8_t snr4, int8_t rssi,
               const uint8_t* raw, int len, bool backlog) {
  int o = snprintf(body, n, "{\"origin\":\"%s\",\"origin_id\":\"%s\",\"timestamp\":\"%s\",\"type\":\"PACKET\",\"direction\":\"rx\",\"SNR\":%.2f,\"RSSI\":%d,\"raw\":\"",
                   name, key_hex, ts, snr4 / 4.0f, rssi);
  if (o < 0 || (size_t)(o + 2 * len + 20) >= n) return -1;
  MSToken::hexUpper(raw, len, body + o); o += 2 * len;
  body[o++] = '"';
  Decoded d;
  if (decode(raw, len, d)) {
    char hh[17]; MSToken::hexUpper(d.hash, 8, hh); hh[16] = 0;
    int k = snprintf(body + o, n - o, ",\"len\":\"%d\",\"packet_type\":\"%u\",\"route\":\"%s\",\"payload_len\":\"%d\",\"hash\":\"%s\"",
                     len, (unsigned)d.payload_type, (d.route_type == 2 || d.route_type == 3) ? "D" : "F", d.payload_len, hh);
    if (k < 0 || (size_t)(o + k) >= n) return -1;
    o += k;
    if ((d.route_type == 2 || d.route_type == 3) && d.hops) {   // direct: the route it was sent on, one token per hop
      if ((size_t)(o + 10 + d.hops * (2 * d.path_hash_size + 3)) >= n) return -1;
      o += snprintf(body + o, n - o, ",\"path\":[");
      for (int h = 0; h < d.hops; h++) {
        body[o++] = h ? ',' : '"'; if (h) body[o++] = '"';
        for (int b = 0; b < d.path_hash_size; b++) o += snprintf(body + o, n - o, "%02x", d.path[h * d.path_hash_size + b]);
        body[o++] = '"';
      }
      body[o++] = ']';
    }
  }
  int k = snprintf(body + o, n - o, backlog ? ",\"backlog\":true}" : "}");
  if (k < 0 || (size_t)(o + k) >= n) return -1;
  return o + k;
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
  if (s.has_temp && !isnan(s.temp_c)) {   // ,"temp_c":41.3 inside "stats": replace the two closing braces
    char t[24];
    int x = snprintf(t, sizeof(t), ",\"temp_c\":%.1f}}", s.temp_c);
    if ((size_t)o - 2 + x >= n) return -1;
    o -= 2;
    memcpy(body + o, t, x + 1);
    o += x;
  }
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
