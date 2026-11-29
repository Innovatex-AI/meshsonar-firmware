# MeshSonar store and hand off: BLE protocol (radio side)

The radio logs every packet it hears to flash (`/mslog.bin` + `/mslog.old`). Records heard while sharing was on
(`shared` flag) and not yet uploaded are the **backlog**, tracked as inclusive seq ranges (`/msbk.bin`). In the
**Hand off** share mode the phone app pulls the backlog over Bluetooth, uploads it to MeshSonar, and acks the ranges
the broker accepted; the radio then clears them. Code: `src/net/MSHandoff.cpp` (decorator around the Bluetooth
companion interface) and the reader in `src/net/MSUplink.cpp`.

All frames ride the normal MeshCore companion BLE characteristic. First byte is the code. All integers are
**little-endian**. Maximum frame size is 176 bytes (`MAX_FRAME_SIZE`).

## App -> radio (commands)

| Code | Name | Body | Notes |
|---|---|---|---|
| `0xE0` | BK_INFO | (none) | Radio answers BK_INFO_RESP. |
| `0xE1` | BK_GET | `u32 from_seq`, `u8 max_records` | Sends up to `max_records` pending records with `seq >= from_seq` (0 = 16), then BK_DONE. |
| `0xE2` | BK_ACK | `u8 n`, then `n` x (`u32 first_seq`, `u32 last_seq`) | Inclusive ranges the app uploaded and the broker acked. Removed from the backlog. No reply. |
| `0xE3` | WEB_OPEN | `u16 minutes` | Opens the radio's local web server (maps, OTA, app API over Wi-Fi, mDNS) until `minutes` pass with no request. `0` closes it now. Body missing = 10. Radio answers WEB_INFO. |

## Radio -> app (pushes)

### 0xE8 BK_INFO_RESP (18 bytes)

| Off | Type | Field |
|---|---|---|
| 0 | u8 | `0xE8` |
| 1 | u32 | pending_count (records in the backlog ranges) |
| 5 | u32 | oldest_ts (UTC seconds of the oldest pending record; 0 when none) |
| 9 | u32 | first_seq (start of the first range; 0 when none) |
| 13 | u32 | last_seq (end of the last range; 0 when none) |
| 17 | u8 | share_mode bitmask: `0x01` radio uploads over its own Wi-Fi (batch or live), `0x02` hand off to the phone. Hand off = `0x03`, Live = `0x01`, Off = `0x00` (app PROTOCOL.md section 18) |

### 0xE9 BK_REC (25-byte header + raw part, <= 176 bytes)

| Off | Type | Field |
|---|---|---|
| 0 | u8 | `0xE9` |
| 1 | u32 | seq |
| 5 | u32 | ts (UTC seconds, radio RTC) |
| 9 | u16 | ms (0-999) |
| 11 | i32 | lat_e6 (1e-6 degrees, 0 = no fix) |
| 15 | i32 | lon_e6 |
| 19 | i8 | snr4 (SNR x 4) |
| 20 | i8 | rssi (dBm) |
| 21 | u8 | kind (0 = packet; only packets are handed off) |
| 22 | u8 | part (0-based) |
| 23 | u8 | parts (>= 1) |
| 24 | u8 | raw_len_total (whole raw packet length, up to 184) |
| 25 | bytes | this part's raw bytes: up to 151 per part |

A raw packet longer than 151 bytes comes as 2 frames (part 0 then part 1), back to back. Reassemble by `seq`.
Part `p` carries raw bytes `[p*151, min(raw_len_total, (p+1)*151))`.

### 0xEA BK_DONE (9 bytes)

| Off | Type | Field |
|---|---|---|
| 0 | u8 | `0xEA` |
| 1 | u32 | last_seq_sent (0 when none was sent) |
| 5 | u32 | remaining: pending records with seq above last_seq_sent (or above from_seq - 1 when none was sent) |

### 0xEB WEB_INFO (10 bytes)

| Off | Type | Field |
|---|---|---|
| 0 | u8 | `0xEB` |
| 1 | u8 | on (1 = listening now: open and on Wi-Fi) |
| 2 | u32 | ipv4 (first octet in the low byte, i.e. bytes in network order; 0 when off) |
| 6 | u16 | port (80) |
| 8 | u16 | minutes_left (until it closes for being idle; 0 when closed) |

Sent after WEB_OPEN, and again on its own whenever the server comes up or goes down while the app is connected.

## Behaviour

- **Pacing.** Hand-off frames go only to the Bluetooth link, one at a time, at least 70 ms apart and only when the link
  is not write-busy. A MeshCore command received in the same round is passed through first, so the companion's own
  replies are never starved. A full send queue is retried, never dropped.
- **One request at a time.** A BK_GET restarts the transfer. A BK_INFO received during a transfer is answered after
  BK_DONE. WEB_INFO may be interleaved between whole records (never between the parts of one record).
- **Typical loop.** BK_INFO -> BK_GET(first_seq, 32) -> records -> BK_DONE(last, remaining) -> upload -> BK_ACK(ranges)
  -> BK_GET(last + 1, 32) ... until remaining is 0. The radio keeps a cursor, so `from_seq = last + 1` continues
  without rescanning the log.
- **Only shared records.** Records whose `shared` flag is clear are never sent (and are dropped from the backlog if a
  merged range covered them). Records older than 7 days less 10 minutes (what the server accepts) are dropped.
- **Share mode Off:** BK_GET sends no records and answers BK_DONE at once (`remaining` still reports the backlog).
- **Disconnect** aborts the transfer; un-acked records stay in the backlog.
- **Phone publishes live.** After a BK_INFO in Hand off mode, the app publishes the live LOG_RX packets itself (QoS 0),
  so records heard while that BLE connection lasts are logged with `shared = 0` and never become backlog. Disconnect
  (or leaving Hand off) reverts.
- Command codes `0xE0`-`0xE3` and push codes `0xE8`-`0xEB` are unused by MeshCore companion v1.18 (commands end at
  `0x42`, pushes are `0x80`-`0x8F`).

## Share modes (MeshSonar screen, NVS `msup/smode`)

| Mode | NVS value | What happens |
|---|---|---|
| Hand off (default) | 1 | Logged; uploaded by the phone over BLE (above) and in Wi-Fi batches: every 15 min, when more than 200 are pending, or when Wi-Fi comes up, the radio opens MQTT, publishes the backlog (QoS 1, acks clear it) and disconnects. The persistent connection is never held. Built with `-D MS_HTTPS_BATCH`, a batch first tries `POST https://ingest.meshsonar.com/observer-batch` (Bearer broker token, `x-observer-key`, `{"iata","messages":[...]}`, 50 per request; 2xx clears them, 429/503 keeps them for the next batch, 404/401/403/no connection falls back to the MQTT burst for the rest of the boot). Off by default until meshsonar-infra PR #80 is deployed. |
| Live | 2 | The persistent MQTT-over-WSS connection while on Wi-Fi (live queue + backlog), as before. |
| Off | 0 | Nothing is shared or handed off (still logged if "Log what this radio hears" is on). |

First boot with this firmware: a radio whose old "share" setting was saved off starts in Off; otherwise Hand off.

## Local web server

Off by default (it used to start on every Wi-Fi connect). It opens on WEB_OPEN or the Wi-Fi screen's
"Phone/computer transfer" button (10 min idle), and closes after that many minutes with no request (a map pack
upload in progress counts as activity). mDNS (`meshsonar-xxxxxxxx.local`) answers only while it is open. The task
and socket are freed when it closes.
