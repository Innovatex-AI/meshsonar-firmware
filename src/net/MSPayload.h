// MeshSonar uplink topics and JSON bodies (pure functions, unit-tested natively against the broker rules in
// meshsonar-infra stack/broker/README.md: topic meshcore/<IATA>/<KEY>/<packets|status>, a JSON object whose string
// origin_id equals the key, no retain, MQTT packet under 12 KB).
#pragma once
#include <math.h>
#include <stddef.h>
#include <stdint.h>

namespace MSPayload {
  // node name for a JSON string: escapes " and \, drops control characters
  void jsonName(const char* in, char* out, size_t n);
  // 2026-11-27T12:34:56.789000+00:00 (the observer firmware's format)
  void isoTime(uint32_t ts, uint16_t ms, char* out, size_t n);
  // meshcore/<iata>/<key>/<sub>; returns length or -1
  int  topic(char* out, size_t n, const char* iata, const char* key_hex, const char* sub);
  // MeshCore wire packet facts, decoded from the raw bytes (Packet::readFrom / calculatePacketHash).
  struct Decoded {
    uint8_t route_type;      // 0 transport flood, 1 flood, 2 direct, 3 transport direct
    uint8_t payload_type;    // bits 2-5 of the header
    uint8_t path_hash_size;  // bytes per hop (1..3)
    uint8_t hops;            // hop count
    const uint8_t* path;     // path bytes (hops * path_hash_size)
    int payload_len;
    uint8_t hash[8];         // first 8 bytes of SHA-256(type || [path_len byte, TRACE only] || payload)
  };
  bool decode(const uint8_t* raw, int len, Decoded& d);
  // PACKET body; name must already be JSON-escaped. Returns length or -1 if it does not fit.
  // Fields: origin, origin_id, timestamp, type, direction, SNR, RSSI, raw, (backlog), and when the raw decodes the
  // community observer fields (agessaman/MeshCore observer firmware, read by CoreScope-style analyzers): len, packet_type,
  // route (F flood / D direct), payload_len, hash (16 hex, as the MeshSonar ingest checks it) and path (direct routes:
  // one lowercase hex token per hop).
  int  packetBody(char* out, size_t n, const char* name, const char* key_hex, const char* ts_iso, int8_t snr4, int8_t rssi,
                  const uint8_t* raw, int raw_len, bool backlog);

  struct Status {
    const char* name; const char* key_hex; const char* ts_iso; const char* fw_version; const char* model;
    float freq, bw; int sf, cr;
    uint32_t uptime_s; unsigned battery_mv; uint32_t packets_received;
    // optional JSON object text added as "meshsonar": {...} (firmware id, board, sharing flags). The ingest
    // (meshsonar-infra stack/ingest/src/normalise.ts) reads only the fields it knows, so this is stored in the capture and
    // ignored by the status row. nullptr or "" = not sent.
    const char* meshsonar_json;   // (aggregate init without it leaves it null)
    // board temperature in degC, sent as "stats.temp_c" to 0.1 (ESP32-S3 die sensor: runs warmer than the air).
    // Sent only when has_temp (aggregate init leaves it false). Additive: older ingests ignore it.
    bool has_temp; float temp_c;
  };
  int  statusBody(char* out, size_t n, const Status& s);
  // the "meshsonar" object of the status message; returns length or -1
  int  statusExtra(char* out, size_t n, const char* fw, const char* core, const char* board, bool capture, bool share,
                   bool wardrive, bool linked, int app_api);
}
