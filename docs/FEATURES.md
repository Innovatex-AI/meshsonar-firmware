# MeshSonar firmware features

## Device and settings (branch feat/device)

### Buzzer and notifications
- Hardware: the Heltec WiFi LoRa 32 V4 Expansion Kit has no buzzer on its main board. The buzzer is an optional
  plug-in module for the back-panel "Sensor" sockets (Heltec wiki, buzzer and sensor guide:
  https://wiki.heltec.org/docs/devices/open-source-hardware/esp32-series/lora-32/wifi-lora-32-expansion-kit/sensor-setting ,
  "for kits with a touchscreen the buzzer is enabled by default once installed"). The sockets EXA1-EXA5 carry GPIO6,
  GPIO5, GPIO4, GPIO3, GPIO45, Vext, VUSB and +5 V (expansion board schematic
  https://resource.heltec.cn/download/WiFi_LoRa_32_V4/Schematic/Expansion_board_V0.7.pdf ). The buzzer signal is GPIO6
  (Heltec's own touch-kit build sets PIN_BUZZER=6; the same wiki page tells non-touch kit owners to set "pin6").
  MeshCore's `variants/heltec_v4` does not define a buzzer.
- Firmware: `src/board/MSBuzzer.*`, LEDC channel 4 (timer 2; the backlight uses channel 7 / timer 3), square wave,
  volume = duty (Quiet / Medium / Loud), patterns stepped by an esp_timer (non-blocking). Built only with
  `-D MS_PIN_BUZZER=6` (platformio.ini). The macro is not `PIN_BUZZER` because MeshCore's `AbstractUITask.h` then pulls
  in its own RTTTL buzzer helper and library.
- A plug-in buzzer cannot be detected electrically, so Settings > Sounds and quiet hours has "Buzzer: Fitted / Not
  fitted". Not fitted (or a build without the pin): every event flashes the screen instead (wakes it, coloured
  flashes). "Flash the screen" can also be on together with the buzzer.
- Events, each On/Off with a play button: Direct messages, Channel messages (off by default), Mentions of me
  (`@[my name]` in a channel message), Delivered (ACK), Not delivered (final failure after retries), Low battery
  (15 % and again at 5 %, plus a banner).
- Quiet hours: start/end in local time (Settings > Time zone). In quiet hours: no sound, no flash, and a dark screen
  stays dark for new messages. Not active while the clock is not set.
- Muted chats (bell in a chat) make no sound and no flash.

### Keyboards
- CardKB (I2C 0x5F): probed every 3 s on the sensor bus (Wire, GPIO4 SDA / GPIO3 SCL: the bus of the Sensor sockets
  and the DA217 accelerometer) and the touch bus (Wire1, GPIO47 / GPIO48). Keys type into the compose or prompt field;
  Enter = send / OK, Esc = cancel (or back when no field is open), Backspace, Delete, arrows move the cursor. Typing in
  an open chat opens its compose. Yes/No dialogs: Enter = yes, Esc = no. Lock screen: digits, Backspace, Enter.
- Bluetooth keyboard: NOT SUPPORTED with the phone link. Settings shows "Bluetooth keyboard: not supported with the
  phone link". Why, precisely:
  1. MeshCore's `SerialBLEInterface` (companion phone link, unmodifiable here) registers the global Bluedroid security
     callbacks. Its `onAuthenticationComplete` sets `deviceConnected = true` for ANY bonded link, and on a failed
     pairing calls `pServer->disconnect(pServer->getConnId())`. A keyboard pairing would make MeshCore think the phone
     app is connected (it would queue companion frames to nobody), and a keyboard pairing failure would drop the phone.
  2. Arduino's BLEServer receives GATTS connect/disconnect events for every LE link, so the keyboard disconnecting
     runs MeshCore's `onDisconnect` (phone marked disconnected, advertising restarted) while the phone is still there.
  3. MeshCore sets a static passkey with MITM bonding for all links; a keyboard would have to type the phone PIN.
  4. Memory: with Wi-Fi, TLS and the phone link running, about 10 KB of internal RAM is free. This Arduino build's
     Bluedroid allocates from internal RAM only (`CONFIG_BT_ALLOCATION_FROM_SPIRAM_FIRST` is not set), and a HID host
     adds a GATT client database for the keyboard's HID service, the esp_hidh event task and a second encrypted
     link. The SDK has the parts (`CONFIG_BT_GATTC_ENABLE`, `libesp_hid.a`, 4 ACL links), but not the RAM.
  Items 1-3 cannot be fixed without patching MeshCore, which this project does not do.

### Screen and text
- Text size: Normal / Large. Large is the same Barlow faces generated with lv_font_conv 1.5.3 (11->13, 13->16,
  15 bold->18 bold: `src/fonts/ms_font_*_l.c`). The three base font objects are writable so the glyph set is swapped
  in place and every screen is rebuilt.
- Idle screen: Turns off / Dim clock (black screen, big clock, unread count and battery at 5 % backlight). "Screen
  off" (More) and the IO button double tap always turn the screen fully off.
- Clock: Settings shows the time and what set it (GPS, Internet (NTP), Phone app, Mesh, Estimated) or "Not set"
  (year before 2025). The source is worked out from what changed when the clock moved (MeshCore sets the RTC itself).
  When the clock is not set, the compose screen warns "Clock not set: wrong send time".

### Battery
- Battery % uses a calibrated scale: Settings > Battery > Empty at / Full at (mV), and "Calibrate full" (uses the
  reading now as 100 %, 3.80-4.45 V accepted). Defaults 3.30 V / 4.15 V.

### Radio receive
- Receive gain: SX1262 boosted RX gain on/off through MeshCore's own CLI (`set radio.rxgain on|off`, sent with
  CMD_RUN_CLI_COMMAND; MeshCore saves it).
- Front-end amplifier: the V4 FEM LNA (`set radio.fem.rxgain on|off`, HeltecV4Board). Shown "Fixed" and not
  changeable when the board's front end has no controllable LNA (`loRaFEMControl.isLnaCanControl()`).

### IO button
- Tap = back, hold 1 s = Home (unchanged). Double tap (Settings): Nothing / Screen off / Send advert. With an action
  set, a single tap waits 350 ms for a second one.

### Serial console (testing)
- `beep dm|channel|mention|ack|fail|lowbatt` plays that notification (ignores quiet hours); `beep 2000 300` raw tone;
  `beep stop`.
- `kbd` CardKB status; `kbd scan`; `kbd 0x0D` injects one key code; `kbd type hello` injects text.
- `clock` (time, set, source); `batt` (mV, %, scale); `font large|normal` (not saved).
## RF tools (Tools > Spectrum, Tools > Signal probe) — `src/ui/MSUIRf.cpp`, `src/ui/MSRf.h`

### Spectrum scan
- Sweeps a band with the SX1262 and reads the instantaneous RSSI (GetRssiInst, best of 4 readings per step).
  Bands: US 902-928 MHz (default, 0.2 MHz steps), around the mesh frequency (±1 MHz), EU 863-870, or any range typed
  as `from to step` (150-960 MHz, at most 1024 steps). Step button cycles 0.025 / 0.05 / 0.1 / 0.2 / 0.5 / 1 MHz.
- Chart: bars = last sweep, orange tick = peak hold (Clear resets it), red dashed line = mesh frequency.
- The screen says that mesh receive is paused while the scan runs. The scan runs in bursts of at most ~12 ms with at
  least 25 ms of normal mesh receive between them, only while MeshCore is idle-receiving (never during a transmit or while
  a packet is arriving). After every burst the radio is put back on the mesh frequency in receive mode and checked.
- Stops by itself after 60 s (console: the seconds given, default 15, at most 600), when the page closes, or on a
  restore error. It never transmits.
- On stop the radio is fully restored (image calibration for the mesh frequency, sync word / RX gain / Heltec RX patch
  registers compared and rewritten if needed, `CustomSX1262::startReceive()`), every value is read back, and the screen
  and console report when MeshCore receives its next packet.

### Signal probe
- A probe is a zero-hop node discovery (`UITask::startDiscovery`, answers collected for 8 s), optionally followed by a
  status ping to the strongest repeater that answered and that this radio is logged in to (a repeater only answers
  status requests from its clients).
- Modes: Probe now; Auto (probe when GPS shows you moved the set distance, 50 m to 2 km, or at the set interval, 1 to 60
  min or "only when moved"). Auto probes are at least 30 s apart and are skipped while the TX budget is under the set
  percent (10/25/50/75). The airtime card shows MeshCore's TX budget (Dispatcher `getRemainingTxBudget`, aged with the
  airtime factor's duty cycle) and the TX airtime from the companion radio stats (`MSCmd::stats(1)`).
- Each result (time, GPS position, how many answered, best SNR, best RSSI when "Log what this radio hears" is on, the
  nodes, ping result) goes into a 64-entry PSRAM list on the page and into `/mslog.bin` as record kind 2.

### Probe records are local only (not uploaded)
The MeshSonar ingest (`meshsonar-infra/stack/ingest/src/normalise.ts`) accepts only the `packets`, `status`, `raw`,
`neighbors` and `serial/responses` subtopics; a `packets` message must carry a decodable MeshCore `raw` packet, and
shape rejects count toward the observer's automatic `bad_format` quarantine. There is no probe or position message, so
probe records are kept in the on-radio log only and are never published. The discovery answers themselves are ordinary
received packets and upload like any other packet when sharing is on.

Log record kind 2 (`/mslog.bin`, same 24-byte header as packets: 0xA5, kind, len, snr x4 = best SNR, seq, ts, ms,
rssi = best RSSI (127 = not known), lat, lon in 1e-6 degrees): payload byte 0 format (1), 1 trigger (0 manual, 1 moved,
2 interval, 3 console), 2 answered, 3 ping (0 off, 1 answered, 2 no answer, 3 no logged-in repeater), 4-5 ping ms (LE),
6-9 ping repeater key prefix, 10 node count k (≤ 21), then k × 8 bytes: key prefix[4], node type, SNR we heard x4,
SNR it heard us x4, RSSI (127 = not known).

### Console
- `scan 902 928 0.2 [seconds]`, `scan stop`, `scan status`, `scan dump` (every bin: `SCANBIN MHz last peak`).
- `probe now`, `probe list`, `probe status`, `probe auto on|off`, `probe ping on|off`.

## Navigation and launcher (branch feat/ui2) — `src/ui/MSUI.cpp`, `MSUITools.cpp`, `MSUIHome.cpp`
- Bottom bar: **Home | Chats | Map | Tools | More**. Tools replaced Nodes; Nodes opens from the Home grid and the Tools grid
  (it keeps the bar, with a back arrow).
- Every other page belongs to the tab it was opened from: that tab stays lit, and a back arrow (or the IO button tap)
  that leads to the Tools or More hub returns to that tab instead, so a screen opened from a Home tile goes back to Home.
  Taps on the bar and the console `page <name>` go exactly where they say.
- One tile look everywhere (`tile()` in MSUI.cpp): icon, name, a live status line; 4 columns landscape, 3 portrait,
  60 px tall (64 with large text). The launcher entries (icon, name, action, status) live in one table in MSUITools.cpp
  (`launch_go`, `launch_status`) and feed both the Home and the Tools grid.
- **Home**: a compact header (clock; date and battery; node name and radio settings, alternating with the running Lua
  app's line; unread, GPS, Wi-Fi, uplink, app link), then a tile for every screen: Chats, Nodes, Map, Discover,
  Packets, Spectrum, Signal probe, Trace, Radio, Radio stats, Terminal, GPS, Sensors, Apps, MeshSonar, Wi-Fi,
  Web console, Updates, Settings, Advert here, Advert flood, Screen off; then one tile per installed Lua app (up to 12;
  tap starts it), then the Status sections below. Built once per rotation; the 2-second refresh only changes labels
  (an app tile row is rebuilt only when the app list or running app changes).
- **Tools** tab: Nodes, Discover, Packets, Spectrum, Signal probe, Trace, Radio, Radio stats, Terminal, GPS, Sensors,
  Apps, MeshSonar, Advert here, Advert flood; the radio statistics card under the grid (the Radio stats tile asks the
  radio and scrolls to it). Trace opens Nodes: pick a contact, then Trace.
- **More** keeps the device items: Settings, Bluetooth, Brightness, Screen off, Device info, Rotation, Calibrate,
  Wi-Fi, Updates, Web console.
- Console: `tiles` lists the tiles on the current page (index, name, status, centre x/y, visible or scrolled off);
  `tile <n|name>` scrolls that tile into view and taps it (prints the page before and after); `tile <n|name> show` only
  scrolls it into view and prints its centre for a real `tap x y`.

## Home (src/ui/MSUIHome.cpp, MSHomeData.*, src/net/MSNetStats.*)
Under the launcher grid, a "Status" area of sections; "Choose what Home shows" (bottom of Home) turns each one on or
off, saved in NVS `mshome` (`mask`, bit 0 clock ... bit 7 network; `chart` = chart series).
- **Clock and nearest place**: time and date (local time zone), "Near <city>, <state> · N km" from the GPS fix, else the
  advert position set on the radio. Places: GeoNames cities15000, US only (3,412 places, about 60 KB of flash),
  generated by `tools/places_gen.py` into `src/ui/MSPlacesData.h` (CC BY 4.0, see THIRD_PARTY_NOTICES.md).
- **Radio and Bluetooth**: name, frequency / SF / BW / CR / TX power, Wi-Fi state, Bluetooth state (app connected, PIN, off).
- **Unread, heard, contacts**: unread total (and how many are direct), nodes heard in the last hour, contact count.
- **Last message**, **last node heard** (name, type, hops, key prefix), **GPS and battery** (fix, satellites, position).
- **Sensor chart, last 24 hours**: temperature, pressure or battery (chips Temp / hPa / Batt). A sample every 5 minutes
  (first one 20 s after start) into a 288-sample PSRAM ring, appended to SPIFFS `/mssens.bin` and reloaded at boot
  (compacted to the newest 288 when the file reaches 576). Temperature and pressure come from the radio's own sensors
  (MeshCore SensorManager); with no temperature sensor the ESP32-S3 chip temperature is used and labelled "Chip temperature".
- **MeshSonar network**: over Wi-Fi, from MeshSonar's public read API: `GET https://meshsonar.com/v1/regions` (streamed,
  about 280 KB, never held in memory) picks the smallest region box holding the radio's position (else the nearest region
  within 150 km, else the region whose code is the uplink IATA code), then `GET /v1/summary?region=<slug>&window=24h`
  gives repeaters / companions active today, stations online, packets in 24 h and in the last hour, channel messages.
  HTTPS with esp_http_client and the ESP-IDF certificate bundle; mbedtls memory is in PSRAM (MSUplink sets it). Every
  15 minutes (2 minutes after a failure; tap the card to update now). Last values are saved in NVS `msnet` and shown with
  their age when offline. The region is picked again when the radio leaves the region box by about 20 km.
- **Limit**: the fetch runs in a FreeRTOS task that exists only during the fetch, with a 7 KB stack. ESP-IDF on this
  build does not allow task stacks in PSRAM (CONFIG_SPIRAM_ALLOW_STACK_EXTERNAL_MEMORY is off), so the stack has to come
  from internal RAM; the fetch waits ("Waiting for free memory") until the largest free internal block is at least 10 KB.
  The console line `NETSTATS ok ... stack_free=N` after each fetch shows how much of the stack was left unused.

## Chat extras (src/ui/MSUIChatExtras.cpp, MSUIChat.cpp, UITask, MSCmd)
- **Filter "Not replied"** in Chats: conversations whose newest chat message is incoming and unread.
- **Contact cards**: in a chat, the round + button left of the message field opens "Share a contact" (your own card
  first, then contacts). The card is built from the contact's signed advert (CMD_EXPORT_CONTACT, 17; for your own card
  the 1-byte form) and sent as the official MeshCore link `meshcore://contact/add?name=<name>&public_key=<64 hex>&type=<n>`
  (MeshCore docs/qr_codes.md). Received cards show as a card with "Add contact" (CMD_ADD_UPDATE_CONTACT with no path)
  or "Open contact" if it is already a contact. The older form `meshcore://<hex of the advert>` is also recognised and
  added with CMD_IMPORT_CONTACT (18).
  - **Why not `meshcore://<hex>` over the mesh**: a MeshCore text message carries at most 160 bytes (MAX_TEXT_LEN), and
    the smallest advert is 98 bytes, 196 hex characters (with a name and position it is 103 to 143 bytes, up to 286 characters).
    It can never fit in one message, so the contact/add link (about 120 to 142 characters) is sent instead. A long or
    non-ASCII name is shortened at a whole character so the link fits; in a channel the sender's name and ": " count too.
    The console command `card` prints the full advert link for copying to another app.
- **Repeater ping**: a repeater's thread has a round-arrows button (and the contact page a "Ping" action). One tap logs in
  as guest if needed, sends a status request and writes a line into that thread: SNR and RSSI the repeater heard us at,
  its battery, uptime, hops (or flood) and the round trip. Both steps go through the request queue (below) and are
  matched by request id. A status that gets no answer while we thought we were logged in logs in again once (the
  repeater may have restarted: guests are not saved there); a second miss is written as "no answer".
- **Repeater and room command replies in the thread**: command lines (MK_CLI_OUT) and replies (MK_CLI_IN) belong to the
  contact's conversation; in a repeater's thread the message field sends a command. They are never counted as unread.
  The contact page console still shows them.
- **Nodes**: the contact list starts with "N of 350 contacts" (MAX_CONTACTS of this build), amber from 90 %.

## Nodes, contact page and Discover (branch feat/nodes-round1) — `src/ui/MSUINodes.cpp`, `MSCmd.*`, `UITask.*`

### Requests to repeaters, rooms and sensors (MSCmd)
- MeshCore keeps ONE pending remote request (login, status, telemetry, binary) and clears it on every new one
  (`clearPendingReqs`, companion MyMesh.cpp). The UI's requests are therefore queued (6 deep, PSRAM) and sent one at a
  time; the next goes when the answer arrives or the request times out. Request buttons are disabled meanwhile.
- Each kind (login, status, telemetry, neighbours, owner info) has its own result slot with key prefix, request id,
  state (queued, sending, waiting, done, refused, error, no answer) and a deadline: MeshCore's estimate (RESP_SENT) + 20 %
  + 2 s, at least 30 s for a login (a repeater or room sends nothing back for a wrong password). No answer by then:
  "No answer from X" ("wrong password, or out of range" for a login). Before RESP_SENT: 5 s.
- The tap sees every frame MeshCore writes, including answers to the phone app. A RESP_* frame counts as ours only when
  it arrives within 50 ms of MeshCore reading one of our frames (the companion answers inside the same handleCmdFrame
  call). Status and telemetry pushes are matched by key prefix (MeshCore's own scheme), binary answers (neighbours,
  owner info) by the tag from our RESP_SENT: MeshCore also pushes unmatched answers with the same code.
- Login role from the v7 login frame: ACL permissions byte (`f[12] & 3`): Guest / Read-only / Member / Admin (old
  firmware: admin flag only). Each login keeps its time; the header shows "Admin · logged in 5m ago". After a request to
  that node times out the login is "unknown" until a login succeeds again.
- Room status is the 52-byte ServerStats (posts and pushes at the end), repeater status the 56-byte RepeaterStats
  (RX airtime, receive errors). `err_events` is shown as flags (hex), not a count.
- Neighbours: 14 per answer (the repeater's 130-byte result buffer); "14 of 31" and a More button that asks for the next
  page (offset) and appends.
- Telemetry: every Cayenne LPP type MeshCore defines is named (voltage, current, power, temperature, humidity, pressure,
  altitude, luminosity, GPS, acceleration, ...); channel 1 is the node itself.
- Favourite keeps the contact's "last heard" (the frame carries lastmod; MeshCore otherwise stamps now).
- Reset path, Share, Favourite and Remove say "done" only after this radio's RESP_OK (RESP_ERR 3: "radio busy, try
  again"). A full queue to MeshCore (8 frames) shows "A command was dropped" instead of losing it silently.
- Commands (CLI): only sent when logged in as admin ("Log in as admin first" otherwise). Each command line shows
  "sent direct / by flood, waiting", "answered in N s", or "no reply" when no reply came within MeshCore's estimate
  + 20 % + 2 s (the node waits before it answers). A reboot is shown as "sent (a reboot sends no reply)".

### Contact page (order: what a user checks first)
1. Header: name; type, role and login age (amber when unknown).
2. Facts: last heard and path (hops and the path hashes, 1-3 bytes each), distance and compass bearing, position, key.
3. Actions by type. Repeater: Log in, Ping, Status, Telemetry, Neighbours, Trace. Room: Message, Log in, Status, Trace
   path. Sensor: Log in, Telemetry, Trace path. Companion: Message, Telemetry, Trace path, On map.
4. The answer card for the current request: countdown while waiting, the answer, or "No answer".
5. Admin (logged in as admin, repeaters and rooms): Clock, Sync clock (only when this radio's clock is set), Advert,
   Advert 0-hop, Version, Radio, TX power, Repeat (repeaters: asks `get repeat` first, then offers on/off with a
   confirmation), My position (`set lat` / `set lon` from GPS or the Settings position, confirmed), Owner info
   (REQ_TYPE_GET_OWNER_INFO on repeaters with firmware level 2+, else `get owner.info`), Clear stats, Reboot
   (confirmed). Serial-only commands (get acl, stats-*, erase, log, get prv.key) are not offered. Answers land in the
   command log and the thread.
6. Thread (repeaters), Send cmd, Cmd log, On map, Reset path, Share, Favourite, Remove.
- Trace: only repeaters forward, so a repeater is traced out and back through itself; rooms, companions and sensors
  with hops are traced to the last repeater of their path and back. The trace hash is the first byte of each path hash
  (multi-byte paths), up to 63 entries (31 hops); a longer path is refused with a message. Timeout about 10 s per hop.
- Sensors: Status is not offered: simple_sensor (MeshCore 1.18) does not answer REQ_TYPE_GET_STATUS.
- "On map" calls `map_show_node()`; until the map branch is merged a weak stand-in says the map cannot show nodes yet.

### Nodes list
- "Sort:" button on the line above the rows (Heard / Name / Distance / Hops), saved in NVS `msnodes/sort`; unknown
  distance or no path sorts last. Rows: type tag, hops, distance and bearing, age in green (< 1 h), muted, or dim (> 3 days).
- Heard: adverts heard recently, contacts or not, with type (from the advert itself, kept for the newest 48 adverts while
  "Log what this radio hears" is on, or from a discovery answer), hops, key prefix and age; non-contacts are muted and
  marked "not a contact yet".

### Discover
- A bar and "Listening... N s left · M answered" during the 8 s window, then "N answered · K new".
- Results strongest first (by the weaker direction), with a quality word (Excellent / Good / Fair / Weak / Marginal)
  and bars plus SNR for both directions (it heard us, we heard it). Tap opens a contact; repeaters have Ping (contacts)
  and Trace (any direct neighbour; a non-contact's trace result shows at the top of the list).
- History of the last 10 runs (time, answered, new) under the results, including signal probe runs.
- "NEW": a node that answered and was never seen in a run before and is not a contact. Seen keys are kept in NVS
  (`msdisc/seen`, 128). `discover_new_count()` = new repeaters from runs finished while Discover was not open, until
  `discover_ack_new()` (opening Discover or tapping Again clears it).

# MeshSonar firmware features: notes and limits

## Map (src/ui/MSUIMap.cpp, src/ui/MSMvt.cpp, src/net/MSMapNet.cpp)

- **Online tiles are vector tiles, rendered on the radio.** The MeshSonar basemap (`api.meshsonar.com/basemap/t/na-20261108/{z}/{x}/{y}.bin`) serves Mapbox Vector Tiles (protobuf), not PNG, so there is nothing for LVGL's PNG decoder to do. The firmware decodes the MVT itself and draws it in the offline pack's 16-colour palette with the same layers, order and line widths as `tools/mappack.py` (land use, parks, water, rivers, buildings at z14, boundaries, roads).
- **No place names on online tiles.** The pack builder draws city names with a TrueType font on the computer. The radio has no font rasteriser for map text, so online tiles have no place-name labels. Marker names still show.
- **Online tiles only from zoom 11.** Basemap tiles below z11 are 70-200 KB each, too big to fetch and render in the PSRAM that is free at run time. Below z11 the map shows the pack (if any) or plain land. Each tile is only fetched when enough PSRAM is free for the download, the 32 KB tile and 12 KB of working memory, keeping 48 KB spare.
- **No bounding-box query on the server.** MeshSonar's public `public-coverage` and `region-repeaters` endpoints take no bbox. The firmware asks for coverage at H3 resolution 8 with gzip (about 28 KB on the wire for CMH), parses it as a stream, and keeps cells within 80 km of the map centre (up to 2000) and up to 300 repeaters.
- **Heard-packet pulses need "Log what this radio hears"** (MeshSonar page, on by default). Raw packets reach the firmware only through the capture tap. Sent, received, delivered (ACK) and channel pulses come from the message store and always work. Adverts from contacts with a position also pulse when the contact list updates.
- **The download task uses about 6 KB of internal RAM while it runs** (TLS handshake). It is created only when there is something to fetch, closes its TLS session after 4 s idle and ends after 8 s idle; every buffer (download, tile, inflate window, JSON read buffer) is freed after each job. It waits while the uplink is (re)connecting so two TLS handshakes never overlap (it goes ahead if the uplink has been down for 2 minutes). If internal RAM is too low it does not start, and `mapinfo` shows the reason.

## App integration — `src/net/MSAppApi.*`, `src/net/MSMdns.*`, `src/net/MSFwId.h`
Reference: docs/APP-INTEGRATION.md. Prompt that built the app side (MeshSonar app build 78, More > Radio > MeshSonar radio): docs/IOS-BUILDER-PROMPT.md.
- **Bluetooth identification without patching MeshCore**: `FIRMWARE_VERSION` (DEVICE_INFO, CLI `ver`) is built as
  `v1.18.0-ms<version>` (MeshCore's MyMesh.h only sets it when undefined). Board from DEVICE_INFO's manufacturer string.
  BLE name prefix unchanged. Custom vars (SensorManager), the fixed CLI and adverts cannot carry MeshSonar data.
- **Local app API** `/api/app/v1/...` on the existing web server (port 80): info, signed pairing (MeshCore CMD_SIGN_* over
  Bluetooth proves the same radio; the radio also signs the app's nonce) or approval on the screen, up to 4 hashed app
  tokens (NVS `msapp`), status, sharing / wardrive / capture / IATA, log stats, log file download, decoded log records,
  probe results and Probe now, map pack info, Lua apps (list, catalog, install, run, stop, remove), OTA (state, check,
  install, channel, auto, restart), screen and sound settings, lock PIN, owner link, spectrum start / stop / bins.
  A token also authorises the uploads `/maps`, `/apps/upload` and `/update`.
- **mDNS** `meshsonar-<key 4 bytes hex>.local`, `_meshsonar._tcp` with TXT (v, api, fw, core, board, pk): own responder on
  one UDP socket polled by the web task, buffers in PSRAM (ESP-IDF's mdns needs a 4 KB internal-RAM task). Checked on the
  host with dnspython against a socket shim (PTR, SRV, TXT, A, service enumeration, legacy unicast). No AAAA.
- **Uplink status** carries `"meshsonar":{fw,core,board,capture,share,wardrive,linked,app_api}`; the ingest ignores unknown
  status fields (normalise.ts), so it is never a bad-format reject. Unit test `test_status_meshsonar_extra`.
- Spectrum bins come from `MSRf::scanView` in `src/ui/MSUIRf.cpp` (merged for 0.2.0, APP-INTEGRATION.md section 5), so
  `/spectrum` reports `bins_available: true` and the last and peak levels of the running scan.
- Console: `appapi`, `appapi tokens|token|revoke N|all|mdns on|off|signpair NONCE APPNONCE`.
