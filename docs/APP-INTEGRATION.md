# MeshSonar radio: app integration (firmware side)

What the MeshSonar app (iPhone, iPad and Android: More > Radio > MeshSonar radio, since app build 78) or any other app can use to tell a MeshSonar radio from a stock MeshCore radio
and to control the MeshSonar parts of it. MeshCore itself is unmodified (companion v1.18.0), so the Bluetooth companion
protocol is exactly MeshCore's; everything MeshSonar-specific goes over the radio's Wi-Fi (local app API) and is tied to
the Bluetooth link by MeshCore's own signing commands.

Code: `src/net/MSAppApi.*` (API, pairing, tokens), `src/net/MSMdns.*` (mDNS responder), `src/net/MSFwId.h`
(identity, force-included), `src/net/MSJOut.h` (JSON writer), `src/net/MSJson.*` (JSON reader for POST bodies),
`src/ui/MSAppHooks.h` (settings accessors), hooks in `src/net/MSWeb.cpp`, `src/net/MSUplink.cpp`, `src/net/MSPayload.*`,
`src/ui/MSUINotify.cpp`, `src/ui/MSUISettings.cpp`, `src/ui/MSConsole.cpp`.

## 1. Identification

### Over Bluetooth (no patch to MeshCore)
MeshCore's `CMD_DEVICE_QUERY` reply (`RESP_CODE_DEVICE_INFO`) carries three strings. MeshCore only defines
`FIRMWARE_VERSION` when the build has not (`#ifndef` in `examples/companion_radio/MyMesh.h`), so this firmware sets it:

| DEVICE_INFO field | Stock MeshCore | MeshSonar firmware |
|---|---|---|
| firmware version (bytes 60-79) | `v1.18.0` | `v1.18.0-ms0.2.0` (`<MeshCore version>-ms<MeshSonar version>`) |
| manufacturer (bytes 20-59) | board class name | unchanged: `Heltec V4 TFT`, `Heltec V4.3 TFT` or `Heltec V4 R8 TFT` |
| build date (bytes 8-19) | `15 Oct 2026` | unchanged |

Rule for apps: a radio is a MeshSonar radio when the firmware version matches `^v?(\d+)\.(\d+)(\.\d+)?-ms(\d+\.\d+\.\d+)`;
group 4 is the MeshSonar version. The usual `(\d+)\.(\d+)` match still reads 1.18, so feature gates that read the MeshCore
version keep working. The same string is in MeshCore's CLI `ver` reply. The BLE name prefix stays `MeshCore-` on purpose
(stock apps look for it). The exact board id (`heltec_v4_touch`, `heltec_v4_r8_touch`) is in `/api/app/v1/info`, the
mDNS TXT record and the uplink status.

Things checked and not usable for this: `CMD_GET_CUSTOM_VARS` / `CMD_SET_CUSTOM_VAR` go to the variant's
`EnvironmentSensorManager` (GPS and sensor settings only); `CMD_RUN_CLI_COMMAND` runs MeshCore's fixed CLI; the advert
carries only name, type and position. None can carry MeshSonar data without patching MeshCore.

### Over Wi-Fi
- mDNS host `meshsonar-<first 4 bytes of the radio's public key, lower-case hex>.local`, e.g. `meshsonar-a1b2c3d4.local`.
  The app can compute it from the key it reads over Bluetooth (SELF_INFO) and open it directly, with no browsing.
- DNS-SD service `_meshsonar._tcp`, instance `meshsonar-a1b2c3d4`, port 80, TXT:
  `v=1`, `api=/api/app/v1`, `fw=0.2.0`, `core=v1.18.0`, `board=heltec_v4_touch`, `pk=a1b2c3d4`.
- `GET /api/app/v1/info` (no token).

The responder is our own (one UDP socket polled from the web server task, buffers in PSRAM): ESP-IDF's mdns component
needs its own 4 KB task in internal RAM, which this radio does not have to spare. It answers PTR / SRV / TXT / A queries
(also one-shot legacy queries), and announces twice when Wi-Fi comes up or the address changes. No IPv6 (AAAA) records.

### In the uplink status message
Every 5 minutes the MQTT `status` message (topic `meshcore/<IATA>/<KEY>/status`) now also carries
```json
"meshsonar": {"fw":"0.2.0","core":"v1.18.0","board":"heltec_v4_touch","capture":true,"share":true,"wardrive":false,"linked":true,"app_api":1}
```
The broker only checks the topic, `origin_id` and size; the ingest (`meshsonar-infra stack/ingest/src/normalise.ts`)
reads only the fields it knows from a status message and ignores the rest, so this never counts as a bad message. The
raw capture keeps it. `firmware_version` and `model` are unchanged (`meshsonar-fw 0.2.0 (MeshCore companion-v1.18.0)`).

## 2. Transport rules
- Base URL `http://<radio ip or meshsonar-xxxxxxxx.local>` port 80. Plain HTTP on the local network (the radio cannot
  hold a certificate). The web server, the app API and mDNS run whenever Wi-Fi is connected (there is no on/off switch).
- Every POST must carry the header `X-MS: 1` (a web page on another site cannot send it without a CORS preflight, which
  this server never grants).
- Authorised calls carry `Authorization: Bearer <token>` (32 hex characters from pairing).
- POST parameters: form fields (`application/x-www-form-urlencoded`) or a JSON object body
  (`Content-Type: application/json`). Booleans accept `true/false`, `1/0`, `on/off`. Query parameters work for GET.
- Every reply is JSON. Errors: HTTP status plus `{"error":"plain English text","status":N}`.
  401 = not paired (pair again), 403 = refused, 409 = not possible now, 410 = expired, 423 = radio locked,
  429 = too many tries, 503 = radio busy (retry after a second).
- One request at a time is best: the radio's web server is single-threaded. Each call that needs the UI loop waits up
  to 3 s for it.
- Memory: replies are built in PSRAM; nothing here holds memory between calls except 4 tokens and 4 pairing challenges.

## 3. Pairing

### 3.1 Signed pairing (the app is connected to the radio over Bluetooth)
Proves both ways that the Wi-Fi endpoint and the Bluetooth radio are the same radio, using only MeshCore's
`CMD_SIGN_START` / `CMD_SIGN_DATA` / `CMD_SIGN_FINISH`.

1. App: read the radio's public key over Bluetooth (SELF_INFO), lower-case hex `KEY`. Make 16 random bytes, hex `APP_NONCE`.
2. App -> radio (Wi-Fi): `POST /api/app/v1/pair/start` `app_nonce=APP_NONCE&app=MeshSonar iOS`
   ```json
   {"key":"A1B2...64 hex","nonce":"<32 hex>","expires_in":120,
    "sign_text":"meshsonar-app-pair:v1:<key>:<nonce>:<app_nonce>","radio_sig":"<128 hex>"}
   ```
3. App: check `key` equals the Bluetooth key (ignore case). Check `radio_sig` is a valid Ed25519 signature by `KEY` over
   the UTF-8 text `meshsonar-app-hello:v1:<KEY>:<APP_NONCE>:<nonce>` (lower-case hex everywhere). If not: wrong radio, stop.
4. App: build the pairing text ITSELF: `meshsonar-app-pair:v1:<KEY>:<nonce>:<APP_NONCE>` (compare with `sign_text`; never sign
   text you did not build). Have the radio sign it over Bluetooth (`ClaimRadio.sign`, CMD_SIGN_*).
5. App -> radio: `POST /api/app/v1/pair/finish` `nonce=<nonce>&sig=<128 hex>&app=MeshSonar iOS`
   ```json
   {"token":"<32 hex>","via":"sign","key":"A1B2..."}
   ```
   Store the token per radio key (Keychain). Errors: 403 bad signature (5 bad ones lock pairing for 60 s, 429),
   410 nonce expired or already used (each nonce has one try, 120 s), 403 different device than the one that started.

Why it is safe: only a holder of the radio's private key can produce `radio_sig`, so the app knows the Wi-Fi side is the
same radio. Only an app with a Bluetooth link to the radio (BLE PIN pairing) can get the pairing text signed. The texts are
fixed formats with a purpose prefix, so neither signature can be reused as a MeshSonar server proof
(`meshsonar-login:v1:...`) or a broker login token (`v1_...`), and the app's existing signing guard must allow exactly this
format and nothing else.

Test vector (Ed25519 seed `000102...1f`; checked with both Python `cryptography` and MeshCore's `lib/ed25519`):
```
key        03a107bff3ce10be1d70dd18e74bc09967e4d6309ba50d5f1ddc8664125531b8
nonce      00112233445566778899aabbccddeeff
app_nonce  0f1e2d3c4b5a69788796a5b4c3d2e1f0
hello      meshsonar-app-hello:v1:03a107bff3ce10be1d70dd18e74bc09967e4d6309ba50d5f1ddc8664125531b8:0f1e2d3c4b5a69788796a5b4c3d2e1f0:00112233445566778899aabbccddeeff
hello_sig  6b410b6a77369b1fc536f2f951a9e74033af3d971418b7da152108de10896006d05be43f5410f7db55afbd61c17d7b1820d86bc4ecf16bd193a91fc053819402
pair       meshsonar-app-pair:v1:03a107bff3ce10be1d70dd18e74bc09967e4d6309ba50d5f1ddc8664125531b8:00112233445566778899aabbccddeeff:0f1e2d3c4b5a69788796a5b4c3d2e1f0
pair_sig   333f27fd8894418af75e4a661f5843e4e576a3b87f6e2e5c7c7bab5e8a5dc196258d0132d5e55e9c5ca84bff2f571be30d71d7a4057a217f4385bbde82a8a603
```

### 3.2 Approval on the radio (no Bluetooth link)
1. `POST /api/app/v1/pair/ask` `app=MeshSonar iOS` -> `{"n":"<16 hex>","expires_in":60}`. The radio shows
   "Allow MeshSonar iOS on 192.168.1.50 to control this radio over Wi-Fi?" for 60 s. A locked radio never asks.
2. Poll `GET /api/app/v1/pair/ask?n=<n>` every 1-2 s: `{"state":"wait"}`, then `{"state":"yes","token":"...","via":"approve"}`,
   `{"state":"no"}` or `{"state":"locked"}`. The token is handed out once.
   409 when another device is already waiting.

### 3.3 Tokens
- Up to 4 apps; pairing a fifth drops the oldest. Kept hashed (SHA-256) in NVS `msapp`, survive restarts and updates.
- `GET /api/app/v1/tokens` -> `{"tokens":[{"i":0,"app":"MeshSonar iOS","via":"sign","created":1795000000,"seen_s":3,"me":true}]}`
- `POST /api/app/v1/tokens/revoke` `i=0` or `i=all`; `POST /api/app/v1/unpair` drops the caller's own token.
- Serial console: `appapi tokens`, `appapi revoke N|all`.
- A token also authorises the upload routes (`/maps`, `/update`) in place of the screen code.

## 4. Endpoints (all under `/api/app/v1`, token unless marked open)

| Method | Path | Purpose |
|---|---|---|
| GET | `` (index), `/info` | open: identity |
| POST | `/pair/start`, `/pair/finish`, `/pair/ask` | open: pairing |
| GET | `/pair/ask?n=` | open: approval result |
| POST | `/unpair` | drop own token |
| GET / POST | `/tokens`, `/tokens/revoke` | paired apps |
| GET | `/status` | everything at a glance |
| GET / POST | `/uplink` | logging, sharing, wardrive, IATA |
| GET | `/log`, `/log/file`, `/log/records` | on-radio log (packets, GPS points) |
| GET | `/maps` | offline map pack info (upload: `POST /maps`) |
| GET | `/ota` | firmware update state and offer (upload: `POST /update`) |
| POST | `/ota/check`, `/ota/install`, `/ota/channel`, `/ota/auto`, `/ota/restart` | firmware update actions |
| GET / POST | `/settings` | name, brightness, screen timeout, sounds |
| POST | `/lock` | lock screen PIN |
| GET / POST | `/owner`, `/owner/clear` | MeshSonar account link |
| GET / POST | `/people` | nicknames, notes and blocks (2.5.0 on the T-Deck, every radio since 2.6.0) |
| GET | `/heard` | nodes heard with their full keys (2.5.0 on the T-Deck, every radio since 2.6.0) |

### GET /info (open)
```json
{"api":1,"product":"MeshSonar Firmware","fw":"0.2.0","core":"v1.18.0","fw_string":"v1.18.0-ms0.2.0",
 "board":"heltec_v4_touch","model":"Heltec V4 + Expansion Kit (MeshSonar)","key":"A1B2C3D4...","name":"KE4BFI Mobile",
 "host":"meshsonar-a1b2c3d4.local","ip":"192.168.1.77","pair":["sign","approve"],"paired":false}
```
`paired` is true when the request carried a valid token.

### GET /status
```json
{"device":{"name":"KE4BFI Mobile","key":"A1B2...","fw":"0.2.0","core":"v1.18.0","board":"heltec_v4_touch","model":"...",
  "uptime_s":3600,"batt_mv":4012,"batt_pct":84,"clock_set":true,"time":1795000000,"clock_source":"GPS",
  "heap_internal":10432,"psram_free":180224},
 "radio":{"freq":910.525,"bw":62.5,"sf":7,"cr":5,"tx_dbm":22,"contacts":41},
 "wifi":{"state":"Connected to Home","ssid":"Home","ip":"192.168.1.77","rssi":-58,"host":"meshsonar-a1b2c3d4.local","mdns":true,"time_synced":true},
 "uplink":{"state":"Connected to MeshSonar","capture":true,"share":true,"wardrive":false,"iata":"CMH","mqtt":true,"linked":false},
 "log":{"heard":5120,"heard_hour":88,"sent":4980,"sent_hour":85,"pending":12,"backlog_sent":340,"backlog_max_s":3300,
  "dropped":0,"logged":5130,"log_bytes":412000,"gps_points":220,"best_snr":11},
 "ota":{"state":"","busy":false,"progress":0,"update_available":false},
 "maps":{"busy":false,"progress":0},
 "lock":{"set":false,"locked":false}}
```

### GET /uplink, POST /uplink
GET returns `uplink` and `log` as in `/status` plus `owner_key`, `owner_name`.
POST any of `capture` (log what the radio hears), `share` (live upload to MeshSonar), `wardrive` (a GPS point every 15 s
while the fix is valid), `iata` (3 letters/digits); returns the new state. Example: `share=true&wardrive=true`.
`wardrive` and the backlog need `capture` on.

### Log
- `GET /log`: `uplink`, `log`, `hourly` (24 packet counts, oldest first), `files`
  (`[{"which":"old","path":"/mslog.old","size":N},{"which":"current","path":"/mslog.bin","size":N}]`), `format` (`mslog-v1`),
  `spiffs_used`, `spiffs_total`.
- `GET /log/file?which=current|old`: the raw file (`application/octet-stream`). The current file grows while you read it;
  a record cut at the end is incomplete, stop there. At 1.2 MB `/mslog.bin` becomes `/mslog.old` (the older one is dropped).
- `GET /log/records?which=current|old&off=0&limit=50[&kind=packet|gps]`: decoded page, at most 100 records.
  ```json
  {"which":"current","size":412000,"off":0,"records":[
    {"seq":101,"kind":"packet","ts":1795000000,"ms":412,"lat":39.961234,"lon":-82.998765,"snr":7.25,"rssi":-96,"raw":"1500AB..."},
    {"seq":102,"kind":"gps","ts":1795000015,"ms":0,"lat":39.961300,"lon":-82.998700}],
   "next":1234,"end":false}
  ```
  Continue with `off=<next>` until `end` is true. `lat`/`lon` are left out when there was no fix. `bad_record: true` means
  the file has a damaged record at `next`: stop reading that file. Kind 2 records (signal probe results written by older
  firmware) are listed as `"kind":"other"` with `seq`, `kind`, `ts`, `ms` and `lat`/`lon` only.
- Binary record (`/mslog.bin`, little-endian): 24-byte header `0xA5`, kind (0 packet, 1 GPS point; 2 only from older
  firmware), payload length, SNR x4 (int8), seq (u32), time (u32, UTC s), ms (u16), RSSI (int8, 127 = unknown), 0,
  lat x1e6 (i32), lon x1e6 (i32), then the payload (packet: the raw MeshCore packet).

Wardrive and the app: the radio's own wardrive log is a list of GPS points and every packet heard with position, SNR and
RSSI. It is not the app's ping-based drive (the app's `MS:` pings and their repeats); import it as observed packets, never
as pings. Packets that were heard while sharing was on reach MeshSonar from the radio itself (live, or later as backlog),
so the app must not upload them again.

### Map pack
`GET /maps`:
```json
{"partition":true,"space_kb":8192,"busy":false,"progress":0,"last_result":"",
 "pack":{"name":"Columbus","zmin":8,"zmax":14,"zdef":12,"tiles":5321,"bytes":3911000,"lat":39.96,"lon":-82.99},
 "upload":{"method":"POST","path":"/maps","field":"file","size_arg":"size"}}
```
`pack` is null when no pack is in the partition (a pack on the R8's microSD card is not listed). Upload: `POST /maps?size=<bytes>`,
multipart field `file`, header `Authorization: Bearer <token>` (no `X-MS` needed on this route). The file must start with `MSMP`
and fit the partition. The reply is plain text (`Done: 3819 KB written...`). While it runs `/status` `maps.busy` and
`progress` show it; the map reopens the pack when it is done. Packs are made with `tools/mappack.py`.

### Firmware updates
`GET /ota`:
```json
{"state":"idle","state_text":"","busy":false,"progress":0,"last_result":"Updated to MeshSonar 0.1.0.",
 "beta":false,"auto_check":true,"feed":"https://meshsonar.com/firmware/heltec-v4-touch/stable.json","fw":"0.1.0",
 "board":"heltec_v4_touch","slot":"app0","pending_verify":false,"valid_in_s":0,
 "offer":{"newer":true,"allowed":true,"channel":"stable","version":"0.2.0","build":12,"size":2841000,"sha256":"...",
          "min_version":"0.1.0","notes":"...","checked_s_ago":40},
 "upload":{"method":"POST","path":"/update","field":"file"}}
```
`offer` is null before a check. `state`: idle, checking, downloading, receiving, ready, rebooting.
- `POST /ota/check` (then poll `/ota`), `POST /ota/install` `[force=true]` (downloads over Wi-Fi into the other slot; the radio
  asks on its screen to restart), `POST /ota/channel` `beta=true|false`, `POST /ota/auto` `on=true|false`,
  `POST /ota/restart` `confirm=yes`.
- Push a file from the phone: `POST /update`, multipart field `file` (`meshsonar-<board slug>-<version>.bin`), token header.
  The radio checks the MeshSonar marker for its own board, then restarts into it; rollback is automatic when the new
  firmware does not run for 60 s (`pending_verify`, `valid_in_s`).

### Settings
`GET /settings`:
```json
{"name":"KE4BFI Mobile","brightness":80,"screen_timeout_ms":120000,"screen_timeouts":[30000,60000,120000,300000,600000,0],
 "sounds":{"buzzer_built":true,"buzzer_fitted":true,"volume":2,"flash":true,"events":61,
   "event_bits":["dm","channel","mention","delivered","not_delivered","low_battery"],"quiet_on":false,"quiet_start":1320,"quiet_end":420},
 "lock":{"set":false,"locked":false}}
```
`POST /settings` with any of `name` (1-31 characters, the MeshCore node name), `brightness` (5-100), `screen_timeout_ms`
(one of the list, 0 = never), `buzzer_fitted`, `volume` (1-3), `flash`, `events` (bit mask, bit i = `event_bits[i]`),
`quiet_on`, `quiet_start` + `quiet_end` together (minutes after local midnight, 0-1439). Nothing changes when a value is out
of range (400). Returns the new settings.

`POST /lock` `action=lock_now` (locks the screen now; needs a PIN), `action=set&pin=1234` (only when no PIN is set; 4-8 digits),
`action=clear&pin=1234`. Five wrong PINs block this call for 5 minutes (429).

### Owner (MeshSonar account link)
`GET /owner` -> `{"linked":false,"owner_key":"","owner_name":"","self_key":"A1B2...","share":true}`.
`POST /owner` `key=<64 hex>&name=<label>`: the radio's next broker login token names that radio as its owner (ID step 5),
and MeshSonar shows the person who proved that radio an offer under My observers (`/me/observers`). The key cannot be this
radio's own key (400). `POST /owner/clear` removes it. Both reconnect the uplink at once. Server side this is behind the
`OWNER_HINTS` flag (off on production as of Nov 27 2026).

### People and heard (2.5.0 on the T-Deck, every radio since 2.6.0)
Kept on the radio apart from MeshCore's contacts: an advert never changes them. Other boards answer 404.

- `GET /people?off=0` -> `{"v":1,"total":3,"items":[{"key":"a1b2c3d4e5f6","nick":"Dad","note":"red truck","blocked":false}],"next":-1}`.
  `key` is the first 6 bytes of the public key. `next` is the `off` of the next page, -1 at the end. A page is about 1.5 KB.
- `POST /people` `key=<12 or 64 hex>&nick=&note=&blocked=0|1`: a field left out stays as it is, an empty one is cleared. Answers the
  item as it is now. `nick` is up to 31 bytes and `note` up to 80 (400 when longer); 507 when the radio has no room (400 records).
  A record with no nickname, no note and no block is dropped. Messages from a blocked person are kept but not shown or counted.
- `GET /heard?off=0&name=<optional>` -> `{"v":1,"total":120,"items":[{"key":"<64 hex>","name":"Ann","type":1,"last":1798837200,"hops":2,
  "lat":39.96,"lon":-83.0,"contact":false}],"next":7}`. Newest first, the last 300 nodes whose advert was heard, in the contacts or not.
  `type` is MeshCore's advert type (1 person, 2 repeater, 3 room, 4 sensor), `last` is when it was heard by the radio's clock, `lat` and
  `lon` are 0 when it shares no position. `name` gives only the nodes with exactly that name (upper or lower case does not matter).

## 4b. The same calls over Bluetooth (2.4.6)
A radio on firmware 2.4.6 or newer answers these calls on its Bluetooth companion link. No Wi-Fi and no token: the link
is already paired with the radio's PIN. Older radios, and any other MeshCore radio, answer `0xF4` with the normal
"unsupported command" error (`01 01`), so an app can ask once and hide what is not there. `src/net/MSApiFrames.h`.

- Request: `[F4][id][part from 0][parts][bytes]`. The parts joined are the method and path without `/api/app/v1`, then, for a
  POST, a newline and the form fields: `GET /status`, or `POST /settings` newline `name=Andy&brightness=70`. A GET takes its
  fields after a `?`: `GET /log/records?off=0&limit=10`. Percent encoding as in a web form; no JSON bodies.
- Answer: `[FC][id][part from 0][parts][bytes]`. Joined: the HTTP status (2 bytes, little-endian), then the same JSON as over Wi-Fi.
- A frame is up to 172 bytes, so 168 bytes a part. A request is up to 1,200 bytes.
- One request at a time: a new `id` ends the one before it. Parts come in order; anything else answers 400. After a lost
  link start again from part 0. 503 means the radio was busy for 3 seconds: ask again.
- Paths: `/info`, `/status`, `/settings`, `/lock`, `/uplink`, `/owner`, `/owner/clear`, `/ota`, `/ota/check`, `/ota/install`,
  `/ota/channel`, `/ota/auto`, `/ota/restart`, `/maps`, `/log`, `/log/records`, `/people` and `/heard`. Anything else answers 404. Pairing and tokens
  belong to Wi-Fi. Files (map packs, firmware, the packet log) use the file transfer frames.
- Checking for and downloading an update still needs the radio on Wi-Fi.
- MeshCore's own companion commands and answers are unchanged, and a radio never sends `0xFC` unasked. The Wi-Fi
  companion link (port 5000) does not take `0xF4`.

## 5. Serial console
- `appapi bt GET /status` or `appapi bt POST /settings|brightness=70`: the call as Bluetooth would carry it, frames and all.
- `appapi` status (host, mDNS, tokens), `appapi tokens`, `appapi token` (makes a test token, prints it),
  `appapi revoke N|all`, `appapi mdns on|off`, `appapi signpair <nonce> <app_nonce>` (prints the text and the radio's
  signature, to test `/pair/finish` without Bluetooth).

## 6. Test steps (integrator, radio on Wi-Fi, laptop on the same network)
```sh
R=meshsonar-a1b2c3d4.local            # or the IP from the radio's Wi-Fi screen; serial: appapi -> host
dns-sd -B _meshsonar._tcp             # macOS: the radio is listed; dns-sd -L meshsonar-a1b2c3d4 _meshsonar._tcp shows TXT
curl -s http://$R/api/app/v1/info
# signed pairing without a phone: start, then let the radio sign on the serial console
AN=$(openssl rand -hex 16)
curl -s -H 'X-MS: 1' -d "app_nonce=$AN&app=curl" http://$R/api/app/v1/pair/start      # note "nonce" and "radio_sig"
#   serial console:  appapi signpair <nonce> <AN>      -> SIGNPAIR sig=<128 hex>
curl -s -H 'X-MS: 1' -d "nonce=<nonce>&sig=<sig>&app=curl" http://$R/api/app/v1/pair/finish   # -> token
T=<token>                              # or: serial "appapi token"
A="Authorization: Bearer $T"
curl -s -H "$A" http://$R/api/app/v1/status
curl -s -H "$A" -H 'X-MS: 1' -d 'wardrive=true' http://$R/api/app/v1/uplink
curl -s -H "$A" "http://$R/api/app/v1/log/records?which=current&off=0&limit=5"
curl -s -H "$A" -o mslog.bin "http://$R/api/app/v1/log/file?which=current"
curl -s -H "$A" http://$R/api/app/v1/maps
curl -s -H "$A" -F "file=@cmh.msmp" "http://$R/maps?size=$(stat -f%z cmh.msmp)"
curl -s -H "$A" -H 'X-MS: 1' -X POST http://$R/api/app/v1/ota/check; sleep 5; curl -s -H "$A" http://$R/api/app/v1/ota
curl -s -H "$A" -H 'X-MS: 1' -d 'screen_timeout_ms=300000&volume=3' http://$R/api/app/v1/settings
curl -s -H "$A" -H 'X-MS: 1' -d 'action=lock_now' http://$R/api/app/v1/lock      # needs a PIN set on the radio
curl -s -H 'X-MS: 1' -d 'app=curl' http://$R/api/app/v1/pair/ask                    # tap Allow on the radio, then:
curl -s "http://$R/api/app/v1/pair/ask?n=<n>"
curl -s http://$R/api/app/v1/status                                                # 401 without a token
curl -s -H "$A" -d 'share=true' http://$R/api/app/v1/uplink                          # 403 without X-MS
```
Expected: every call answers within a second or two; the radio keeps receiving mesh traffic; `stats` on the serial
console shows the internal heap unchanged by idle mDNS, and `web` shows the web task's `stack_free` staying above 1 KB.
Bluetooth check: a stock MeshCore app shows the firmware as `v1.18.0-ms0.2.0` and works normally.
