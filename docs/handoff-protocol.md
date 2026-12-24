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
| `0xE0` | BK_INFO | (none), or `u8 version` | Radio answers BK_INFO_RESP. `version` 2 (firmware 0.4+) starts a **v2 session**: journal + live records (see Behaviour). `version` 3 (firmware after 2.4.0) is a v2 session whose records carry their own region, so every region's records are offered. No body or 1 = v1 (app 0.49 and older). |
| `0xE1` | BK_GET | `u32 from_seq`, `u8 max_records` | Sends up to `max_records` pending records with `seq >= from_seq` (0 = 16), then BK_DONE. |
| `0xE2` | BK_ACK | `u8 n`, then `n` x (`u32 first_seq`, `u32 last_seq`) | Inclusive ranges the app uploaded and the broker acked. Removed from the backlog. No reply. |
| `0xE3` | WEB_OPEN | `u16 minutes` | Opens the radio's local web server (maps, OTA, app API over Wi-Fi, mDNS) until `minutes` pass with no request. `0` closes it now. Body missing = 10. Radio answers WEB_INFO. |

## Radio -> app (pushes)

### 0xE8 BK_INFO_RESP (22 bytes; 0.3 sent 21, 0.2 sent 18)

| Off | Type | Field |
|---|---|---|
| 0 | u8 | `0xE8` |
| 1 | u32 | pending_count: records waiting **in the region at offset 18** (journal firmware: records of other regions are not offered to v1/v2 apps; they go by Wi-Fi batch, one POST per region). v3 session: records waiting in every region |
| 5 | u32 | oldest_ts (UTC seconds of the oldest pending record; 0 when none) |
| 9 | u32 | first_seq (start of the first range; 0 when none) |
| 13 | u32 | last_seq (end of the last range; 0 when none) |
| 17 | u8 | share_mode bitmask: `0x01` radio uploads over its own Wi-Fi (batch or live), `0x02` hand off to the phone. Hand off = `0x03`, Live = `0x01`, Off = `0x00` (app PROTOCOL.md section 18) |
| 18 | 3 x ASCII | the radio's MeshSonar region code (IATA), zeros when none (0.3+) |
| 21 | u8 | hand-off protocol version of this session: `3` when the app asked for 3 or more and the radio speaks it, else `2` (0.4+). Absent = 1. |

### 0xEE LIVE_REC (v2 sessions, firmware 0.4+; same layout as BK_REC)

Pushed once for every packet heard in Hand off mode after a v2 BK_INFO, between other hand-off frames. The record is
also in the backlog (`shared = 1`) until the app acks its seq with BK_ACK. Layout, parts and fields are exactly BK_REC's
(below), only the code differs.

**App rules for v2** (so a packet is never lost and never stored twice): publish a LIVE_REC with the radio's time
(`ts` + `ms`), formatted exactly as for a BK_REC of the same seq, then BK_ACK its seq. If the app cannot publish (in the
background, no network), it does nothing: the record stays in the backlog and is uploaded later by BK_GET with the same
timestamp, and the server's key (observer, obs_ts, hash, path) drops a second copy. Do not publish LOG_RX (`0x88`) live
in a v2 session.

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
| 21 | u8 | kind (0 = packet; only packets are handed off). v3 sessions: bit 7 (`0x80`) is set and the record's region follows the header |
| 22 | u8 | part (0-based) |
| 23 | u8 | parts (>= 1) |
| 24 | u8 | raw_len_total (whole raw packet length, up to 184) |
| 25 | bytes | this part's raw bytes: up to 151 per part. v3 sessions: 3 x ASCII region code first, then up to 148 raw bytes |

A raw packet longer than 151 bytes comes as 2 frames (part 0 then part 1), back to back. Reassemble by `seq`.
Part `p` carries raw bytes `[p*151, min(raw_len_total, (p+1)*151))` (148 in place of 151 in a v3 session).
Publish a record that carries a region under that region, not under the one in BK_INFO_RESP.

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
- **Journal firmware (v2 branch, partition `mslog`).** Every record carries its own region, decided when it is heard.
  In v1 and v2 sessions BK_GET returns only records of the region in BK_INFO_RESP, and LIVE_REC is pushed only for
  those; a v3 session gets the records of every region. A record whose region is not known yet is never offered. BK_ACK marks the
  records delivered in place (no range list, no limit on ranges). BK_DONE `remaining` is 0 once the reader reached the
  end, else at least 1. v1 sessions no longer stop journalling (`shared` stays 1): the app's live copy and the later
  backlog copy are deduplicated by the server key. WEB_INFO goes only to a link that sent a MeshSonar command (0xE0-0xE7)
  in this connection.
- **v1 session (app 0.49 and older): phone publishes live.** After a BK_INFO without a version in Hand off mode, the
  app publishes the live LOG_RX packets itself (QoS 0), so records heard while that BLE connection lasts are logged with
  `shared = 0` and never become backlog. Disconnect (or leaving Hand off) reverts. Known gap: a packet heard while that
  app is in the background but still connected is published by no one (fixed by v2).
- **v2 session (BK_INFO version 2, firmware 0.4+): journal + ack.** Every packet stays in the backlog (`shared = 1`)
  and is also pushed at once as LIVE_REC. Nothing depends on the app staying in the foreground. Disconnect ends the
  session; the next BK_INFO picks the version again.
- Command codes `0xE0`-`0xE7` and push codes `0xE8`-`0xEE` are unused by MeshCore companion v1.19 (commands end at
  `0x42`, pushes are `0x80`-`0x90`).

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

## File transfer

Everything the radio's Wi-Fi web server does with files can also be done over this Bluetooth link: upload a map pack,
upload a firmware update (`.bin`, the app image), download the packet log. Wi-Fi stays as an alternative. Code:
`src/net/MSHandoff.cpp` (same decorator), firmware writer `src/net/MSOta.cpp` (`MSOta::ble*`). Same rules as above:
little-endian, frames up to 176 bytes, first byte is the code. One transfer at a time.

### App -> radio

| Code | Name | Body | Notes |
|---|---|---|---|
| `0xE4` | FX_BEGIN | `u8 kind`, `u32 total_size`, `u8 sha256[32]`, `u16 chunk_size` (40 bytes with the code) | kind 1 map pack, 2 firmware, 3 log download. Uploads need the size and the SHA-256 of the whole file; download: size and sha 0. `chunk_size` = data bytes per FX_DATA, at most 165 (the app sends 165; download: what the radio sends, 0 or > 165 = 165; upload: informational). Answer: FX_STATUS. |
| `0xE5` | FX_DATA | `u32 offset`, then up to 165 bytes (frame at most 170) | Upload: file bytes at `offset`, in order. Download: `u32 offset` alone moves the stream there (resume after a reconnect). |
| `0xE6` | FX_END | upload: `u8 flags` (optional; bit 0 = firmware: restart as soon as it is installed) | Upload: every byte sent; the radio verifies and commits. Download: closes it (after the data or to stop early). Answer: FX_STATUS. |
| `0xE7` | FX_ABORT | (none) | Drops the transfer. A partial map pack leaves no pack (the old one is already gone); a partial firmware changes nothing. Answer: FX_STATUS idle, err 8. |

### Radio -> app

#### 0xEC FX_STATUS (12 bytes + message)

| Off | Type | Field |
|---|---|---|
| 0 | u8 | `0xEC` |
| 1 | u8 | kind (as in FX_BEGIN) |
| 2 | u8 | state: 0 idle, 1 ready, 2 receiving (upload) / sending (download), 3 verifying, 4 done, 5 error |
| 3 | u32 | offset_acked: upload = bytes received in order (send on from here); download = next byte the radio sends |
| 7 | u32 | total |
| 11 | u8 | err_code: 0 ok, 1 busy (another update or a Wi-Fi map upload), 2 bad request, 3 too large, 4 not a map pack / not an ESP32 image, 5 SHA-256 mismatch, 6 flash or card write failed, 7 no space, 8 aborted, 9 timed out, 10 log rotated during the download, 11 failed its checks (map header, firmware board/marker/image check), 12 out of memory, 13 incomplete (FX_END before the last byte) |
| 12 | ascii | message for the user (may be empty), up to 164 bytes |

#### 0xED FX_DATA (download, 5 bytes + data)

| Off | Type | Field |
|---|---|---|
| 0 | u8 | `0xED` |
| 1 | u32 | offset |
| 5 | bytes | up to 165 (`chunk_size`; frame at most 170) |

### Flow

**Upload (map pack, firmware).**
`FX_BEGIN(kind, size, sha, 165)` -> `FX_STATUS(receiving, 0)` -> `FX_DATA(0, ...)`, `FX_DATA(165, ...)`, ... The app keeps
at most **8 KB** sent but not acked. The radio answers FX_STATUS (receiving, offset_acked) every **4 KB** and when the
last byte arrives. Then `FX_END` -> `FX_STATUS(verifying)` -> `FX_STATUS(done)` or `FX_STATUS(error, err_code, message)`.

- **Lost frames.** The radio only takes data at exactly offset_acked. A frame at any other offset is dropped and the
  radio sends FX_STATUS(receiving, offset_acked, err 0, "Resend from N") (at most once a second while the gap lasts):
  the app goes back to that offset and sends on from there. (The radio's Bluetooth receive queue is 2 KB; if the app
  writes faster than the radio's loop drains it, frames are lost and this rewind recovers them. The radio drains up
  to 8 frames per loop round while a transfer runs.)
- **Resume.** The app resends FX_BEGIN (same size and sha) after 10 s without a status. After a disconnect the partial upload stays on the radio for 10 minutes. `FX_BEGIN` with the same kind,
  size and sha answers FX_STATUS(receiving, offset_acked, "Resuming at N"): send on from offset_acked. A different file
  drops the partial one and starts over. After 10 minutes with no data the transfer is dropped (err 9).
- **Map pack.** First 4 bytes must be `MSMP`. A pack that fits the `maps` flash partition is written there sector by
  sector (4 KB) as it arrives; the first sector is erased at FX_BEGIN and written last, only after the SHA-256 and
  header checks pass, so a partial or bad pack never opens. The map screen closes the pack while it is written (as
  for a Wi-Fi upload) and reopens it when the transfer ends. A pack larger than the partition goes to the microSD
  card (V4-R8 with Kit V2, `MS_HAS_SD`) as `/maps/map.tmp`, renamed to `/maps/map.msmp` when it checks out; the flash
  pack's first sector is then erased so the card's pack is the one used (the flash pack wins otherwise). No card or
  no room: err 3. A Wi-Fi map upload and a Bluetooth one never run together (err 1 / the web page says so).
- **Firmware.** The same writer and checks as POST /update: the inactive app slot only, ESP32-S3 image header, the
  MeshSonar board marker for this board, SHA-256, the IDF image check, rollback as for any update. FX_END flags bit 0
  set: done, then the radio restarts after 3 s. Clear: done, and the radio asks on its screen "Restart now?"
  (Settings > Device > Updates shows it installed). Verifying takes 1-2 s, during which the radio's loop is busy.
- The radio shows a banner during the transfer ("Receiving map pack 43%"), keeps its screen on, and shows the outcome.

**Download (packet log).**
`FX_BEGIN(3, 0, zeros, 165)` -> `FX_STATUS(ready, 0, total = log size)` -> FX_DATA frames from offset 0 ->
`FX_STATUS(done, total, total)`. The app needs no FX_END (it may send one to close early); it is finished when it has
`total` bytes. The current app, on a gap or 10 s of silence, sends FX_ABORT and starts again from 0 (up to 5 times). The bytes are `/mslog.old` then `/mslog.bin`, raw, as stored
(the record format of `src/net/MSUplink.cpp`). The radio takes a snapshot of both sizes at FX_BEGIN (after writing
its buffered records); records logged later are not included. If the log rotates during the download the radio sends
FX_STATUS(error, err 10): start again. Disconnect stops the download; to resume, `FX_BEGIN(3)` then `FX_DATA(offset)`
(offset alone) to continue where the app's copy ends (the sizes are taken again, so a rotation since shows as a
different total). total 0 = empty log: FX_STATUS(done) at once.

FX_STATUS always carries the real kind of the current transfer (0 only before any transfer).

**Pacing.** FX frames go only between whole backlog records and take turns with BK_REC frames when both have work.
MeshCore commands are passed through at once and their replies are never starved (the radio stops queueing FX frames
when the link's send queue is two thirds full). On the NimBLE link FX frames go at least 15 ms apart; on the stock Bluedroid link 70 ms apart as for the backlog.
