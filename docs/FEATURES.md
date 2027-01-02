# MeshSonar firmware features

## What differs by radio (2.6.0)
All four radios have the same tabs and pages. Code asks about hardware with the flags in brackets, never about one board's name
for a page.

| | V4 | V4-R8 | ThinkNode M9 | T-Deck |
|---|---|---|---|---|
| Screen | upright or wide, icon bar at the bottom when upright | as V4 | wide | wide |
| Input | touch | touch | keys only (`MS_NO_TOUCH`, `MS_KEY_NAV`) | touch, ball and keys (`MS_KEY_NAV`) |
| Shortcuts (`MS_SHORTCUTS`) | none | none | Ctrl, then a letter | Alt with a letter (`MS_ALT_KEYS`) |
| Pocket lock opens with | side button | side button | a key | a key |
| Locks by itself at first | off | off | 5 minutes | 5 minutes |
| Memory card (`MS_HAS_SD`): Files, Backup, many maps | no | yes | yes | yes |
| Voice notes (`MS_HAS_MIC`) | no | no | no | yes |

Any one of the 211 maps fits inside every radio without a card (docs/map-packs.md).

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
- A plug-in buzzer cannot be detected electrically, so Settings > Messages, sounds > Sounds and quiet hours has "Buzzer: Fitted / Not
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
- Text size: Normal / Large. Montserrat Medium/SemiBold on a 12/14/16/20 px scale (`tools/gen_fonts.sh`, lv_font_conv
  1.5.3); Large is one step up (12->14, 14->16, 16 semibold->20 semibold: `src/fonts/ms_font_*_l.c`). The three base font objects are writable so the glyph set is swapped
  in place and every screen is rebuilt.
- Lock screen: Off / Tiles / List (see Lock screen and Home; about 10 % backlight). "Screen
  off" (More) and the IO button double tap always turn the screen fully off.
- Clock: Settings shows the time and what set it (GPS, Internet (NTP), Phone app, Mesh, Estimated) or "Not set"
  (year before 2025). The source is worked out from what changed when the clock moved (MeshCore sets the RTC itself).
  When the clock is not set, the compose screen warns "Clock not set: wrong send time".

### Battery
- Battery % uses a calibrated scale: Settings > Advanced > Battery empty at / Full at (mV), and "Calibrate full" (uses the
  reading now as 100 %, 3.80-4.45 V accepted). Defaults 3.30 V / 4.15 V.

### Radio receive
- RX boosted gain: SX1262 boosted RX gain on/off through MeshCore's own CLI (`set radio.rxgain on|off`, sent with
  CMD_RUN_CLI_COMMAND; MeshCore saves it).
- Front-end amplifier: the V4 FEM LNA (`set radio.fem.rxgain on|off`, HeltecV4Board). Shown "Fixed" and not
  changeable when the board's front end has no controllable LNA (`loRaFEMControl.isLnaCanControl()`).

### IO button
- Tap = back, hold 1 s = Home (unchanged). Settings > Screen > Press the button twice: Nothing / Screen off / Zero-hop advert / Turn the screen (a quarter turn each time, and it stays). With an action
  set, a single tap waits 350 ms for a second one.
- Settings > Screen > Wake the screen with: Touch or button (default) / Button only (NVS `msui/wakebtn`). With Button only a
  touch on a dark screen does nothing (on the lock screen it lights "Press the button to wake"), and one press of the button wakes it. A new message still
  lights the screen (except in quiet hours).

### Serial console (testing)
- `beep dm|channel|mention|ack|fail|lowbatt` plays that notification (ignores quiet hours); `beep 2000 300` raw tone;
  `beep stop`.
- `kbd` CardKB status; `kbd scan`; `kbd 0x0D` injects one key code; `kbd type hello` injects text.
- `clock` (time, set, source); `batt` (mV, %, scale); `font large|normal` (not saved).

## Navigation and launcher (branch feat/ui2) — `src/ui/MSUI.cpp`, `MSUITools.cpp`, `MSUIHome.cpp`
- Bottom bar: **Home | Chats | Map | Tools | More**. Tools replaced Nodes; Nodes opens from the Home grid and the Tools grid
  (it keeps the bar, with a back arrow).
- Every other page belongs to the tab it was opened from: that tab stays lit, and a back arrow (or the IO button tap)
  that leads to the Tools or More hub returns to that tab instead, so a screen opened from a Home tile goes back to Home.
  Taps on the bar and the console `page <name>` go exactly where they say.
- One tile look everywhere (`tile()` in MSUI.cpp): icon, name, a live status line; 4 columns landscape, 3 portrait,
  60 px tall (64 with large text). The launcher entries (icon, name, action, status) live in one table in MSUITools.cpp
  (`launch_go`, `launch_status`) and feed both the Home and the Tools grid.
- **Home**: a compact header (clock; date and battery; nearest place; GPS, Wi-Fi, uplink and app link), the attention
  row (see Home below), then a tile for every screen: Chats, Nodes, Drive, Discover, Packets, Trace, Radio, Radio stats,
  GPS, Sensors, MeshSonar, Wi-Fi, Updates, Settings, Advert here, Advert flood, Screen off; then the detail sections
  below. Built once per rotation; the 2-second refresh only changes labels.
- **Tools** tab: Nodes, Discover, Packets, Trace, Radio, Radio stats, GPS, Sensors, MeshSonar, Advert here, Advert
  flood; the radio statistics under the grid as a two-column fact table (noise
  floor, last packet RSSI / SNR, TX and RX airtime, received flood / direct, receive errors, sent flood / direct, TX
  budget); the Radio stats tile asks the radio and scrolls to it. Trace opens Nodes: pick a contact, then Trace.
- **More** keeps the device items: Settings, Bluetooth, Brightness, Screen off, Device info, Rotation, Calibrate,
  Wi-Fi, Updates.
- Console: `tiles` lists the tiles on the current page (index, name, status, centre x/y, visible or scrolled off);
  `tile <n|name>` scrolls that tile into view and taps it (prints the page before and after); `tile <n|name> show` only
  scrolls it into view and prints its centre for a real `tap x y`.

## Lock screen and Home (src/ui/MSUIHome.cpp)
One page: what the screen shows, dimmed, while nobody uses the radio (Settings > Screen > Lock screen: Off, Tiles, List),
and what a touch on the clock in the status strip opens. Top to bottom: the clock, date, what is linked (phone, Wi-Fi,
sharing) and battery; eight items; and what a touch does.
- Items to begin with: direct messages, the three newest channels, Drive (start and stop on the item, the drive's figures
  while it runs), Discover, Position, Radio. Hold an item to put another there: contacts heard, phone, sharing, battery,
  last signal, Wi-Fi or nothing. Muted chats and #wardriving are left out. A channel item without a channel gives its place
  to the others. Saved as NVS `msui/lktiles` (ids of the `LT_*` list, never renumbered), `lklist`, `lktext`.
- A touch opens the item: a chat at its first unread message, the map, Discover, GPS, Radio. A touch on the dimmed
  screen does the same; a long one there only lights the screen (`saver_first_touch`). Drive's start and stop asks and
  wants a second touch within 4 s, so a brush in a pocket does neither. The Start buttons on the map and in the quick panel
  ask the same while the screen was lit by a touch and no button or key was pressed since (`drive_confirm`).
  Send never asks: one touch sends. Four letters typed at a person's pace, a message sent, a confirmed drive, the button or a
  key count as a person until the screen sleeps. With Button only, touches wait for the button, also when a message lit
  the screen (`touch_waits`). Items take touches inside their own edges only
  (not `pressable()`, whose 44 px area reaches over the neighbours). The clock
  goes back to the page you came from. With Button only, a touch lights "Press the button to wake" for 2 s.
- The button lights it and a second press goes back. A new message lights it too and shows on its item, without a banner.
- "Messages on the lock screen" off, or a screen PIN: names and texts are hidden, the counts stay. Console `home`.

## Command line (src/ui/MSUICmdLine.cpp, MSCliCore.*)
A node's page > Commands (companions: under More). Commands, their answers and ping results are message kinds of their own
(`UITask::convKindOf` = 2): never in Chats, never unread. Two tabs: Log (tap a command to send it again) and Commands,
MeshCore's own list for commands over the air (docs/cli_commands.md and companion_cli.md, 1.19.0) in groups. While you
type, the chips offer the commands and values that fit and the line above says what goes after the command; Tab takes the
first one. `MSCliCore::warning` lists the commands that ask first. Host tests: test/test_cli. After a MeshCore bump,
compare the table with those two documents.

## Sensor log and MeshSonar network figures (home_loop, MSHomeData.*, src/net/MSNetStats.*)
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

## Data screens: GPS, Sensors, Packets, Device info, Settings
Shared look (`fact_grid()` / `fact()` in MSUI.cpp): a wrapping two-column grid of cells, a small muted key over a one-line
value; some cells span the row, some only in portrait. Heights come from `lv_font_get_line_height`, values end in dots
when too long, so both orientations and Large text fit. Cells are made once; refresh only changes text when it differs.
- **GPS** (`src/ui/MSUISettings.cpp`): two compact buttons on top (Turn GPS on / off, Share / Hide my position; the
  label says what a tap does now), a hint while searching ("needs open sky; indoors it may never get a fix"), then:
  Fix, Last fix (age), Satellites, Receiver (Talking / Quiet / No data), Latitude, Longitude, Altitude (m and ft), Speed,
  Heading, GPS time (UTC), Radio clock (time and what set it), Position in adverts, Advert position. Header line: "Fix ·
  N satellites" / "Searching · N satellites seen" / off. Limits: MeshCore's `LocationProvider` gives position, altitude,
  satellites, fix and time but no NMEA speed or course, so **speed and heading are calculated** from successive fixes
  while the page is open (4 s or more apart; under 2 km/h shows "Not moving"; heading only after 8 m of movement).
  Last fix age and receiver activity are parsed from the provider's diagnostics line (`MicroNMEALocationProvider::
  formatDiagnostics`: `fa:` ms since the last valid GGA/RMC, `na:` since the last good NMEA sentence, `ub:` bytes);
  another provider shows "-".
- **Sensors**: one row per reading, name and value with unit (portrait: name above the value): Battery (V and % on the
  Settings > Advanced > Battery scale), every reading MeshCore's sensor manager gives (the ones others can request as telemetry;
  position as latitude / longitude / altitude rows; channel shown when not 1), and, when there is no temperature sensor,
  "Chip temperature (not air)" from the ESP32-S3. Read when the page opens and every 10 s; the footer says how long ago.
- **Packets**: filter chips under the header with how many of each type were heard since start: All, Advert, Text
  (direct and channel text), ACK, Path, Trace, Other (a raw-packet listener counts every packet; tap a chip to filter
  the list). Rows (newest 30 of MSUplink's ring of 48), two lines each: type (coloured by group), route (flood / direct;
  `*` = with transport codes), hops or "from sender", age (from `millis()`, so right even with the clock unset); SNR,
  RSSI, size in bytes, last hop. Pause freezes the list (counts keep going). Rows are made once; the page refreshes with
  the 2 s label refresh instead of rebuilding its list.
- **Device info** (Settings > Device > Device info): RADIO (name, public key, frequency, bandwidth · SF · CR, TX power, airtime since
  start, noise floor, last packet), CONNECTIONS (Bluetooth and pairing PIN, phone app, Wi-Fi and its signal, IP address,
  web page address and upload code, MeshSonar uplink, MeshSonar account, drive upload with the driver key state and
  pings waiting), DEVICE (board `MS_MODEL_NAME`, firmware, MeshCore version, battery, uptime, internal RAM free and its
  largest block (orange under 10 KB), PSRAM free of total, flash storage (SPIFFS, read every 10 s), SD card (state from
  mounting), touch, motion sensor, rotation), CONTACTS AND MESSAGES (contacts of the maximum, heard in the last hour,
  messages stored, unread). Radio statistics are asked for every 15 s while the page is open.
- **Settings**: every setting kept, ordered by how often people change them, with section headers: Screen and text
  (brightness, screen off after, text size, rotation, lock screen, touch sensitivity, lock PIN), Notifications (channel
  banners, sounds and quiet hours), Bluetooth (on / off, pairing PIN), Radio (RX boosted gain, front-end amplifier; a note
  points to Tools > Radio for frequency and power), Position and privacy (position in adverts, who can read position /
  battery / sensors, add new contacts), Clock (clock, time zone: a list with the time there now), Battery (empty, full, calibrate), Device and advanced
  (direct message acks, IO button double tap, CardKB, Bluetooth keyboard note, MeshSonar account, restart, about). A row whose
  title and value do not fit on one line becomes two lines (title, value under it) instead of overlapping.
- Not verified on the radio when written: the layouts were checked by line-height arithmetic only (both builds compile);
  screenshots in both orientations at Normal and Large text are still to be taken.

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
   (confirmed). Serial-only commands (get acl, stats-*, erase, log, get prv.key) are not offered. Answers show on this
   page and in the node's command line.
6. Commands (repeaters, rooms, sensors; companions under More), On map, Reset path, Share, Favourite, Remove.
- Trace: only repeaters forward, so a repeater is traced out and back through itself; rooms, companions and sensors
  with hops are traced to the last repeater of their path and back. The trace hash is the first byte of each path hash
  (multi-byte paths), up to 63 entries (31 hops); a longer path is refused with a message. Timeout about 10 s per hop.
- Sensors: Status is not offered: simple_sensor (MeshCore 1.18) does not answer REQ_TYPE_GET_STATUS.
- "On map" calls `map_show_node()`; until the map branch is merged a weak stand-in says the map cannot show nodes yet.

### Nodes list
- "Sort:" button on the line above the rows (Heard / Name / Distance / Hops), saved in NVS `msnodes/sort`; unknown
  distance or no path sorts last. Rows: type tag, hops, distance and bearing, age in green (< 1 h), muted, or dim (> 3 days).
- Heard: adverts heard recently, contacts or not, with type (from the advert itself, kept for the newest 48 adverts while
  "Log packets heard" is on, or from a discovery answer), hops, key prefix and age; non-contacts are muted and
  marked "not a contact yet".

### Discover
- A bar and "Listening... N s left · M answered" during the 8 s window, then "N answered · K new".
- Results strongest first (by the weaker direction), with a quality word (Excellent / Good / Fair / Weak / Marginal)
  and bars plus SNR for both directions (it heard us, we heard it). Tap opens a contact; repeaters have Ping (contacts)
  and Trace (any direct neighbour; a non-contact's trace result shows at the top of the list).
- History of the last 10 runs (time, answered, new) under the results.
- "NEW": a node that answered and was never seen in a run before and is not a contact. Seen keys are kept in NVS
  (`msdisc/seen`, 128). `discover_new_count()` = new repeaters from runs finished while Discover was not open, until
  `discover_ack_new()` (opening Discover or tapping Again clears it).

# MeshSonar firmware features: notes and limits

## Map (src/ui/MSUIMap.cpp, src/ui/MSMvt.cpp, src/net/MSMapNet.cpp)

- **Online tiles are vector tiles, rendered on the radio.** The MeshSonar basemap (`api.meshsonar.com/basemap/t/na-20261108/{z}/{x}/{y}.bin`) serves Mapbox Vector Tiles (protobuf), not PNG, so there is nothing for LVGL's PNG decoder to do. The firmware decodes the MVT itself and draws it in the offline pack's 16-colour palette with the same layers, order and line widths as `tools/mappack.py` (land use, parks, water, rivers, buildings at z14, boundaries, roads).
- **No place names on online tiles.** The pack builder draws city names with a TrueType font on the computer. The radio has no font rasteriser for map text, so online tiles carry no names of their own.
- **Town names where the tiles have none** (`MSUIMap.cpp` `place_labels_pick`, logic in `MSPlaceLabels.h`, tests `test/test_places`). Screen tiles that the pack does not hold at the current zoom (online tiles, no tile, an enlarged coarser tile) get names from the built-in GeoNames table (`MSPlacesData.h`, CC BY 4.0, credited in THIRD_PARTY_NOTICES.md). Only rows in the view's latitude band are read (binary search on the latitude-sorted table), at most 64 candidates, best-ranked first, no two overlapping, at most 10 (6 in portrait), clear of the chip and buttons. The table has no population, so places are ranked once (3.4 KB in PSRAM) by how many listed places lie within about 35 km; zoomed out (z7-9) lone small towns are left out. Picked only when the tile buffer is redrawn, drawn as text on a 60 % theme-background pill (readable in all three themes). Map options "Town names" On/Off (NVS `msmap/places`, default On).
- **Online tiles only from zoom 11.** Basemap tiles below z11 are 70-200 KB each, too big to fetch and render in the PSRAM that is free at run time. Below z11 the map shows the pack (if any) or plain land. Each tile is only fetched when enough PSRAM is free for the download, the 32 KB tile and 12 KB of working memory, keeping 48 KB spare.
- **No bounding-box query on the server.** MeshSonar's public `public-coverage` and `region-repeaters` endpoints take no bbox. The firmware asks for coverage at H3 resolution 8 with gzip (about 28 KB on the wire for CMH), parses it as a stream, and keeps cells within 80 km of the map centre (up to 2000) and up to 300 repeaters.
- **Heard-packet pulses need "Log packets heard"** (MeshSonar page, on by default). Raw packets reach the firmware only through the capture tap. Sent, received, delivered (ACK) and channel pulses come from the message store and always work. Adverts from contacts with a position also pulse when the contact list updates.
- **The download task uses about 6 KB of internal RAM while it runs** (TLS handshake). It is created only when there is something to fetch, closes its TLS session after 4 s idle and ends after 8 s idle; every buffer (download, tile, inflate window, JSON read buffer) is freed after each job. It waits while the uplink is (re)connecting so two TLS handshakes never overlap (it goes ahead if the uplink has been down for 2 minutes). If internal RAM is too low it does not start, and `mapinfo` shows the reason.
- **Chip and legend.** The top-left chip always reads zoom, contacts with a position and the tile source, e.g. `z13 · 12 nodes · pack CMH`, `z12 · 0 nodes · no tiles: Wi-Fi off`, plus `· loading` while online tiles download and `· driving` during a drive. Its width is measured from the text (it used to collapse to a bare "..." with nothing loaded). Tap the chip for the legend: you, companion, repeater, room, sensor, pinned point, MeshSonar repeaters (active, quiet), coverage colours and drive ping colours. Tap the legend or the map to close it.
- **Drive trail.** The current or last drive from the drive engine (`src/drive/MSDrive.h`) is drawn in the overlay layer, so it costs no LVGL objects: a thin teal route line and a dot per ping, green heard, red not heard, amber waiting. The points are re-read and normalised only when `MSDrive::version()` changes (checked once a second), into a PSRAM table of up to 3000 points; a longer drive keeps every ping and thins the plain route points. Only segments and dots inside the area being redrawn are drawn, and route points under 3 px apart are merged. "Drive trail" On/Off is in Map options (saved as its own NVS key `trail`, so options saved before it existed still load and the trail defaults to On). While a drive is running and follow is on, the map re-centres on you twice a second; with follow off the "you" marker still moves as the position changes.
- **Show on map (for other screens).** `map_show_node(key6)` opens the Map tab on a contact at zoom 14 or more (clamped to what the tiles allow) with its card open, and toasts "No position shared" if it has none. `map_show_point(lat, lon, label)` does the same for a point (a Discover or Drive result), dropping a red pin with a card (title, coordinates, distance and bearing, Clear pin). Both turn follow off so the view stays put. Console: `mapnode <hex 6 bytes>`, `mappin lat lon [label]`, `mappin clear`, `mapov trail on|off`; `mapinfo` prints the drive state, points drawn, pin and chip text.
- **Marker card.** Shows distance and compass bearing from you (`2.4 km NE`, `350 m SW`). Repeaters, companions and rooms with a stored path get a Trace button: it opens the contact page and starts the same trace as the contact page's Trace (out along the stored path, through the node and back), and the result shows there. The buttons share the card width and the card grows with its text, so it stays on the map in both orientations.
- **Scale bar.** Bottom left above the attribution: a metric bar (5 m to 500 km, at most 90 px) for the latitude at the centre of the view, updated on zoom and pan.

## App integration — `src/net/MSAppApi.*`, `src/net/MSMdns.*`, `src/net/MSFwId.h`
Reference: docs/APP-INTEGRATION.md.
- **Bluetooth identification without patching MeshCore**: `FIRMWARE_VERSION` (DEVICE_INFO, CLI `ver`) is built as
  `v1.19.0-ms<version>` (MeshCore's MyMesh.h only sets it when undefined). Board from DEVICE_INFO's manufacturer string.
  BLE name prefix unchanged. Custom vars (SensorManager), the fixed CLI and adverts cannot carry MeshSonar data.
- **Local app API** `/api/app/v1/...` on the existing web server (port 80): info, signed pairing (MeshCore CMD_SIGN_* over
  Bluetooth proves the same radio; the radio also signs the app's nonce) or approval on the screen, up to 4 hashed app
  tokens (NVS `msapp`), status, sharing / wardrive / capture / IATA, log stats, log file download, decoded log records,
  map pack info, OTA (state, check, install, channel, auto, restart), screen and sound settings, lock PIN, owner link.
  A token also authorises the uploads `/maps` and `/update`.
- **mDNS** `meshsonar-<key 4 bytes hex>.local`, `_meshsonar._tcp` with TXT (v, api, fw, core, board, pk): own responder on
  one UDP socket polled by the web task, buffers in PSRAM (ESP-IDF's mdns needs a 4 KB internal-RAM task). Checked on the
  host with dnspython against a socket shim (PTR, SRV, TXT, A, service enumeration, legacy unicast). No AAAA.
- **Uplink status** carries `"meshsonar":{fw,core,board,capture,share,wardrive,linked,app_api}`; the ingest ignores unknown
  status fields (normalise.ts), so it is never a bad-format reject. Unit test `test_status_meshsonar_extra`.
- Console: `appapi`, `appapi tokens|token|revoke N|all|mdns on|off|signpair NONCE APPNONCE`.

## Drive (src/drive/MSDrive.*; console `drive`)
A coverage drive run from the radio itself, the same as the MeshSonar phone app's wardrive engine
(meshsonar `lib/radio/wardrive_engine.dart`, `packet.dart`, `sync_service.dart`) and uploaded in the format MeshSonar's
validator takes (meshcore-insights `src/lib/drive/validate.ts`, `handlers.ts`, `docs/MESHSONAR_DRIVE_FORMAT.md`).
The Drive tab and the Map trail read `MSDrive.h` only; the engine runs from `UITask::loop` (same task as the mesh).

### Behaviour
- **Channel**: hashtag channel `#wardriving`, key = first 16 bytes of SHA-256("#wardriving"). Starting a drive reuses a
  slot with that name (its key is rewritten if it differs), else joins it in the first free slot (`MSCmd::setChannel`,
  as Chats > Join does). "Couldn't join #wardriving" after 8 s without the slot.
- **Refused while a phone app is connected** ("Phone app connected: drive from the app or disconnect it"). An app that
  connects mid-drive pauses it (state PAUSED, no pings) until it disconnects.
- **When a ping is due**: both the interval since the last ping (10-120 s, default 30) and the distance moved since it
  (haversine, 15-500 m, default 15) are met. The first ping goes as soon as there is a GPS fix. Due times sit on a grid
  (previous due + interval); a ping more than half an interval late restarts the grid from its send. "Ping now" works
  any time while driving. GPS: MeshCore's LocationProvider, a valid fix (the GPS reports no accuracy, so
  `gps_accuracy_m` and `speed_mps` are null). The RTC must be set (2025 or later) before pinging.
- **Skipped, never queued**: radio transmitting or a packet arriving (`radio_driver.isInRecvMode()` / `isReceiving()`),
  a chat message sent in the last 2 s, or ping airtime (MeshCore's own estimate) over 2 % of a rolling 10 minutes.
  A skipped ping is asked again 2 s later.
- **On air**: channel text `MS:` + 10 random characters `[0-9a-z]` (esp_random), sent with `UITask::sendChannel`, so it
  also shows in the #wardriving chat. The timestamp the companion put in the GRP_TXT is that message's `ts`.
- **Listening**: 10 s by default (4-20 s; at most interval - 1 s, at least 7 s). While repeats keep arriving (the newest
  under 4 s old) it extends in 500 ms steps up to 15 s, never into the next due time (not for windows under 5 s).
- **Echo**: a flood GRP_TXT heard through the MSUplink raw tap with our channel hash, a good MAC
  (`mesh::Utils::MACThenDecrypt` with the slot's key), our timestamp, text equal to the ping or ending ": " + ping, and a
  non-empty path. Repeater = first path hop (hash size `(path_len>>6)+1` bytes), hops = `path_len & 63`. One echo per
  repeater: fewest hops, then best SNR. SNR and RSSI come from the companion's LOG_RX_DATA frame; delay = arrival - send.
  Heard = at least one echo. A ping cut short by radio settings changing with nothing heard is not kept.
- **Raw packets with logging off**: MeshCore only pushes raw packets to the tap while it reports "connected" (capture on).
  During a drive the tap is forced connected (`MSUplink::setTapForced`, under the drive engine's own bit), with nothing
  logged or shared.
- **pkt_hash**: MeshCore `calculatePacketHash` (8 bytes) of a heard repeat, else rebuilt from the sent packet
  (timestamp, node name and text, encrypted exactly as `BaseChatMesh::sendGroupMessage` does).
- **Trail**: a position-only point every 25 m moved while driving (Map). Distance adds up GPS moves of 8 m or more.

### Storage (SPIFFS)
- One append-only file per drive, `/drv/<id 8 hex>.bin`: a header record (UUID v4 of the drive, start time, radio
  frequency / bandwidth / SF / CR / TX power, node name, public key, label, firmware), then ping records (64 bytes:
  UUID, time, position, tx epoch, tag, packet hash, window, noise floor, TX power) each followed by 8 bytes per echo
  (repeater prefix, hash size + hops, SNR x4, RSSI, delay), trail records (16 bytes) and an end record (8 bytes).
- `/drv/index.bin`: up to 64 drives (start, end, pings, heard, distance, label, upload progress: pings confirmed and the
  file offset after them, end time sent, refused).
- Drive files are kept under 1 MB together: when a new drive starts, the oldest fully uploaded drives are removed first,
  then the oldest others (logged on serial). A drive also stops when SPIFFS has less than 48 KB free.
- A restart mid-drive keeps the drive: at boot it becomes a stopped drive with its pings, its end time is the last
  record. A drive with no pings is not kept.
- PSRAM working set for the current (or last) drive: up to 4000 points (pings and trail), every echo SNR (median), up
  to 64 repeaters.

### Upload
- Only over Wi-Fi (`MSWifi::connected()`): `POST https://meshsonar.com/api/cmh/drive-upload`, headers `x-driver-key`,
  `Content-Type: application/json`, body `meshsonar.drive.v1.3` (session with id, started_at, ended_at, label, channel,
  radio, antenna `{type:"internal",gain_dbi:null,height_m:null}`, companion `{public_key, name, firmware}`,
  enrich `{weather:true}`; pings with id, ts, lat, lon, kind "tx", noise_floor_dbm, echoes (path null: only the first
  hop is kept), neighbor null, pkt_hash, tx_epoch_s, wire_tag, tx_dbm, window_ms, outcome).
- At most 200 pings per request, built a few pings per UI loop into a PSRAM buffer. Pings are marked uploaded only on
  HTTP 200 (stored, duplicate and rejected all count, so nothing is sent forever). 413 halves the chunk (a single ping
  refused as too large counts as rejected); 401 / 403 stop uploads and mark the key refused; 429 waits Retry-After or
  60 s; 5xx, timeouts and no network back off 30 s doubling to 15 minutes; 400 / 409 mark that drive refused (`drive
  upload` retries it).
- During a drive every N minutes (default 5, "upload during drive" on); when it stops, the rest, then one upload with
  no pings carrying `ended_at`. Older drives go up whenever Wi-Fi is there.
- HTTPS like MSNetStats / MSMapNet: esp_http_client with the ESP-IDF certificate bundle, a short-lived task with a 7 KB
  internal-RAM stack (stacks cannot be in PSRAM), started only when the largest free internal block is 10 KB or more,
  one HTTPS job at a time (MSNetGate) and never while the uplink is (re)connecting.

### Driver key (no user input)
- On the first upload with Wi-Fi the radio asks for its own key: `POST https://meshsonar.com/api/cmh/driver-request`
  `{"name":"<node name> radio"}` -> 201 `{driverId, key, status:"approved"}`. Kept in NVS `msdrive` (`key`, `drvid`,
  `keybad`). Serial shows only the first 6 characters. `drive key new` forgets it and asks again.

### Limits
- No GPS accuracy or speed from the GPS driver: those fields are null. Echo `path` is null (only the first hop is
  stored). No neighbour discovery. Settings in NVS `msdrive` (`int`, `dist`, `listen`, `uplive`, `upmin`).
- Console: `drive status`, `drive start [label]`, `drive stop`, `drive now`, `drive list`, `drive upload`,
  `drive key`, `drive key new`, `drive set interval|dist|listen|live|every N`.

## Round 1 (2026-11-28): compose, status bar, Drive tab, emoji, defaults

- **Compose and keyboard** (`src/ui/MSUI.cpp` build_compose): the same layout in portrait and landscape: close /
  recipient / Send, the text field (two lines in portrait), a row of quick-message chips, and a full QWERTY keyboard
  (portrait keys about 24 x 46 px, landscape about 32 x 34 px). Letters type where the finger lands and never repeat.
- **Word suggestions** (2.4.19, `src/ui/MSPredict.*`, host tests test/test_predict): while a word is typed, up to six words that
  begin with it stand in the place of the quick phrases (sideways: in the place of the recipient). A touch puts the word in and a
  space after it; `. , ? ! ; :` typed next takes the space back. CardKB: Tab takes the first word. Only in messages: passwords, names
  and commands have neither the words nor the T9 key. An apostrophe need not be typed (dont, im). Capitals follow what is typed.
  The 5,000 words are flash data (23 KB, `tools/words_gen.py`, lists in `tools/words/`); a search reads the words of one first letter
  and needs no memory of its own. Switch: Settings > Messages, sounds > Word suggestions (NVS `msui/words`).
- **T9 keypad** (2.4.19): the T9 key of the message keyboard; "qwerty" goes back; kept in NVS `msui/t9`. The field shows the best
  word of the pressed length, or as many letters as keys while only longer words fit. `next word` goes through the words,
  `Spell` (first in the row) types letter by letter with several presses on a key, key 1 gives `. , ? ! ' - : 1`, a key held for
  0.8 s between words types its digit, and the key right of 4 5 6 shows and changes the capitals (abc, Abc, ABC).
- **Quick messages**: ranked by what MeshCore users really send on public channels (MeshSonar data: 354k channel
  messages over 30 days to 2026-11-28, bot commands left out). The chip row shows the most used ("All" opens the grouped
  list: test and copy, yes/no/thanks, hello, signal report, questions, status). `{hops}` and `{snr}` fill in from the
  newest message heard in the open chat, `{near}` from the nearest town to your position; a phrase whose value is not
  known is not offered. Tap adds the phrase, hold sends it at once.
- **Emoji and letters** (2.4.11): behind every text font stand 261 letters and signs (`ms_latin_*`: accents, curly quotes,
  currency, arrows) and then all 1,406 emoji of Noto Emoji in one colour (`ms_emoji_set`, `tools/emoji-codepoints.txt`).
  Skin tones, joiners and "show as picture" marks take no room (`MSEmoji.cpp`). Quick messages start with 34 emoji.
- **Reactions** (2.4.11, `MSReact`, host tests test/test_react): the reactions other MeshCore apps send as text ("r:eb83:02",
  or an emoji and a code) show under the message they name, with who sent them in its Details. Where that message is not
  here they read "Reacted 😂". The radio does not send reactions, as the phone app.
- **Paths** (2.4.12, `MSPathCore` with host tests test/test_paths, `MSUIPaths.cpp`): every copy of a message the radio hears is
  filed under MeshCore's packet hash; copies over the same repeaters are one path, also with another ID size, numbered in
  the order they came. Details, the Rx log's packet page and the map show them. Colors 1 to 6 are fixed, later paths are
  gray; in the amber theme each line also has its own make. Solid = sure, dashed = one-byte ID with one known repeater,
  dotted = a repeater without a known position is between. 96 messages are kept in `/msgp.bin` (at most 16 KB, written
  20 s after the last copy).
- **Status bar**: time; then only what needs attention: unread messages, newly heard repeaters (from Discover runs),
  a drive in progress (heard/pings); Bluetooth (teal when the phone app is connected) and battery (red at 15 % or less).
  Rotation lock, Wi-Fi and GPS icons were removed from it (their state is on Home and in Settings).
- **Chats**: an "N new" line where the unread messages start, and the chat opens there; messages that mention you have
  a highlight border; hold any message for Reply (channel and room messages), Copy to message, Send again (a failed
  direct message) and Details (time, delivery, SNR, hops, round trip).
- **Drive tab** (`src/ui/MSUIDrive.cpp`): the bottom bar is Home | Chats | Drive | Tools | More. The Drive tab is the map
  with a control strip: Start / Stop, the live state ("Waiting for GPS", "Listening 6 s", "Heard by 3"), the drive so
  far (pings, heard %, distance, time; tap the text to ping now), and a sheet with the numbers, the repeaters that heard
  you, settings (ping every, move at least, listen, upload while driving, upload every), MeshSonar upload and the radio's
  own driver key, and the drives kept on the radio. The engine is described in "Drive" above.
- **Coverage now** (top of the Drive sheet, `src/ui/MSUIDrive.cpp`): the best SNR and best RSSI of the packets heard in
  the last minute (worked out every 5 s), a grade (Good / Fair / Weak / Very weak) and the packet count, and a 10-minute
  chart with one bar per 30 s (the best SNR in it, scale -20 to +15 dB; no bar when the radio was not listening, a short
  stub when nothing was heard). It never transmits. It listens while the Drive tab is open even with "Log what this
  radio hears" off: the MSUplink tap is forced under its own bit, next to the drive engine's. Packets come from an
  MSUplink raw listener (up to 6: Nodes, Packets, map pulses, the drive engine, Coverage now).
- **Bluetooth off stays off** (2.4.9): the switch in Settings and on the Quick panel is saved (NVS `msui/bleoff`) and applied
  at the end of `UITask::begin`.
- **Bluetooth pairing PIN**: 000000 by default (MeshCore picks a random PIN on every boot for its 123456 default on
  display builds). A PIN the user set, including 123456, is kept. Settings shows the PIN; the More tab's Bluetooth tile
  shows it while no phone is connected; a new PIN is used by the next pairing without a restart.
- **TX power**: the default is the maximum, 22 dBm (`LORA_TX_POWER`); a saved setting is kept.

## 0.4 Phase 2 (2026-12-03): phone links, hand-off v2, upload region, Wi-Fi

### Wi-Fi app link next to Bluetooth (src/net/MSTcp.*)
- Every build: TCP port 5000 with MeshCore's framed companion protocol while Bluetooth stays on. MeshCore's
  MultiSerialInterface sends every reply to every connected link, so the official MeshCore app and the MeshSonar app can
  be connected at the same time (one over Bluetooth, one over Wi-Fi). The old Wi-Fi-only env is gone.
- Trust: a new client address gets a screen prompt (Allow / Not now, 60 s, no answer = Not now). Allowed addresses are
  remembered (NVS `mstcp/trust`, 8 max); hold the "App on Wi-Fi" card on the Wi-Fi page to forget them. Until allowed,
  nothing the client sends reaches the mesh and nothing is sent to it.
- Refused over Wi-Fi (answered RESP_CODE_ERR / bad state): private key export (23) and import (24), device PIN (37),
  factory reset (51).
- Compared with MeshCore's SerialWifiInterface (MIT) it is adapted from: 16-frame PSRAM send queue drained every pass
  (stock: 4, one per pass: drops during a contact sync), a foreign or oversized frame is skipped without spinning,
  the server restarts when Wi-Fi comes back. Console `tcp`.

### Hand-off v2 (docs/handoff-protocol.md)
- A v2 app (BK_INFO version 2) gets journal + live records: every packet stays in the backlog until acked and is pushed
  at once as LIVE_REC (0xEE). Fixes packets lost while the app is in the background on Bluetooth. v1 apps unchanged.

### Upload region (src/net/MSUplink.cpp, MSNetStats.cpp)
- Packets are filed under the MeshSonar region picked from the position (confirmed by a GPS fix this boot), the region
  set by hand (once it has loaded), or the code the app set. Nothing is uploaded until one is known; a packet logged
  outside the region box (+0.5 degree) is held. Before 0.4 the default was CMH everywhere.

### Wi-Fi joining (src/net/MSWifi.cpp)
- Reconnect = scan, then join the strongest saved network in range (every 60 s while nothing is in range). The Wi-Fi
  page shows the last scan. Before: blind tries every 30 s wiped the scan list ("No networks found" with 35 in range).

### Robustness
- 20 s task watchdog on the main loop (restart + Device info "Last restart: task watchdog" instead of a hang).
- Console `screen off|on` runs the idle-sleep path for tests.

## 0.4 Phase 3 (2026-12-03): observer standard

### Packet JSON (src/net/MSPayload.cpp)
- `len`, `packet_type`, `route` (F/D), `payload_len`, `hash` (16 hex), `path` (direct routes, lowercase hex per hop), all
  strings, as agessaman/MeshCore's observer firmware; decoded from the raw bytes. The MeshSonar ingest checks `hash` and
  `packet_type` against its own decode (vectors in test/test_payload, cross-checked with the ingest's decoder).

### Also share with (src/net/MSBrokers.*)
- MeshSonar page > "Also share with": pick a community analyzer (22 presets: LetsMesh US/EU, MeshMapper, CHIMesh,
  regional CoreScope-style brokers; TLS + Ed25519 JWT only). 1 slot on the V4, 2 on the V4-R8. Off by default. Live
  packets of the current region + status every 5 min; the backlog stays MeshSonar's. Console `broker [slot id|off]`.

## 0.4 Phase 4 (2026-12-03): wardrive and links

- Reply routing (src/net/MSRoute.h): replies go only to the link that asked; pushes to all; contact sync stays with its
  link. Drives no longer pause or refuse while a phone app is connected (don't also drive from the app).
- Two-way check (Drive settings, default On): after each ping's listen window, if >= 4 s remain before the next ping and
  the 2 % airtime budget has room, a zero-hop discover; the best repeater (by its weaker direction) is uploaded as Drive
  Format `neighbor` (local and remote SNR).
- Home zone (Drive settings: Off / 200 m / 500 m / 1 km around where the radio is when set): no pings there, and stored
  pings there are never uploaded (also older drives).
- A ping needs a GPS fix from the last 5 s. Echoes louder than -30 dBm (a repeater in the same car) are ignored.
- USB serial keep-alive (src/board/MSBoard.cpp): re-arms the HWCDC TX interrupt every second (Arduino-ESP32 2.0.17 leaves
  it off after a computer stops reading mid-transfer, which silenced USB until a reset). `info` shows `usbstuck`.

## 0.4 Phase 6 (2026-12-03): radio tools

Four new tiles on the Tools tab open one page (`P_RFTOOLS`, console `page rftools`) in four views; the contact page's
trace also draws as bars. Code: `src/ui/MSUIRfTools.cpp` (screens, tiles, console), `src/ui/MSRfTools.*` (noise ring and
scan engine, the only code that touches the radio), `src/ui/MSRfMath.*` (pure maths, native tests in `test/test_rfmath`).
Ideas from Saitama (GPL-3.0: spectrum, CAD channel scan), Faro (link budget), Meck (MIT: visual trace) and CAIRN (band
scan with loud state and auto-stop, passive noise trend; ideas only). No code copied from any of them.

### Noise floor (passive)
- MeshCore's own noise floor (`radio_driver.getNoiseFloor()`, the Radio stats figure) is sampled once a minute into a
  24 h ring (1440 bytes, PSRAM), from power-on (not kept over a restart). Charts: the last hour per minute and the last
  24 h as hourly averages (newest bar in accent, bars 10 dB over the average in amber), plus now / lowest / average /
  highest. Never touches the radio: the mesh is not paused.
- Console: `noise` (now, 24 h summary, hourly averages, last 10 minutes), `noise sample` (take this minute's sample
  now), `noise show` (open the view).

### Channel scan (pauses the mesh)
- Band from the mesh frequency: US 902-928 MHz in 26 x 1 MHz steps (902.5 ... 927.5), EU 863-870 MHz in 28 x 0.25 MHz,
  433 MHz ISM in 7 x 0.25 MHz, anything else 26 x 1 MHz around the mesh frequency. Bars: average RSSI per channel, a tick
  at the loudest sample, an amber dot where LoRa was heard, the mesh channel in accent. Quietest / loudest channel listed.
- How it stays safe: MeshCore's loop and the UI loop share one task. Each step (one channel) runs inside the UI loop and
  puts the radio back on the mesh frequency in receive before it returns, so MeshCore never runs while the radio is on a
  scan channel and nothing can be sent anywhere but the mesh frequency. The scan never transmits. A step starts only when
  the radio is idle in receive (no packet arriving, no interrupt pending, nothing being sent); a step keeps the radio away
  25-45 ms, then the mesh gets 60 ms. While away, the radio listens with no interrupt line mapped (DIO1 mask 0), so
  nothing heard on a scan channel can reach MeshCore. Only the frequency changes; SF, bandwidth, coding rate and TX power
  are never written. At the stop the saved frequency is written back and all four are read back (`scan status` shows
  `restored=1`).
- Loud state: a red "MESH PAUSED" banner with the seconds left, the header turns red, the tile says "Scanning". Stops
  after 60 s, on Stop, when the page is left (any other page, the IO button, a tile) and on `scan stop`. It refuses to
  start while a drive runs (its echoes would be missed).
- Activity mark: a real SX1262 CAD (channel activity detection at the mesh SF and bandwidth) is run on each channel,
  with no interrupt line mapped and the IRQ register polled (MeshCore's own receive interrupt would otherwise take the
  CAD-done interrupt for a packet), plus a LoRa preamble seen during the RSSI dwell. CAD needs about 4 symbols, so it
  runs only when that fits in 40 ms (SF7-SF10 at 62.5 kHz, up to SF11 at 125 kHz); at slower settings (e.g. SF12 / 62.5
  kHz, 65 ms symbols, over 250 ms per CAD) the scan is RSSI only and says so. Activity is only for LoRa at the mesh's own
  SF and bandwidth; other modulations show as RSSI.
- Console: `scan start` (opens the view and starts), `scan stop`, `scan status` (per channel avg / peak / sweeps /
  activity, the longest step, steps skipped because a packet was arriving, the restore check).

### Hear me
- One zero-hop discovery through `UITask::startDiscovery` (the Discover machinery; the run also lands in Discover's
  history). After the 8 s window, every repeater that answered: name, "They hear you" (the SNR the repeater measured on our
  request) and "you hear them" (our SNR on its answer), sorted best first by the weaker direction, and a verdict from the
  margin over what the current SF can decode (10 dB or more good, under 5 dB poor): Good two-way link / Usable two-way
  link, little to spare / They hear you poorly / You hear them poorly / Weak both ways. Other node types are counted.
- Console: `hearme` (sends, prints the answers after 8 s), `hearme show`.

### Visual trace (contact page)
- Under the existing trace text, the hop chain You > hop > ... > You as one bar per hop, its length and colour from the
  SNR the receiving end measured (green >= 10 dB over the SF's decode floor, amber >= 5 dB, red below). Names come from
  contacts (repeaters and rooms) by the 1-byte hash. Console: `tracevis` prints the chain with each bar's colour.

### Link budget
- Starts from this radio's settings: TX power (shown with the power at the antenna from `MSBoard::antennaDbm10`, the
  GC1109 table), SF and bandwidth; gains default 2 dBi each, losses 1 dB; a fixed 10 dB reserve for fading (a stepper for it was cut to keep
  the page to six controls). All adjustable for what-if, nothing saved. Results: receiver sensitivity (SX1262: -174 dBm/Hz + 10 log10 BW + 6 dB noise figure + SF decode floor,
  e.g. SF7/62.5 kHz -127.5 dBm), EIRP, the largest path loss it can bridge (with and without the margin) and the
  line-of-sight free-space range for both. The screen says real ground range is often a tenth of that.
- Console: `budget` (this radio's settings) or `budget <chip dBm> <gain tx> <gain rx> <loss> <margin> <sf> <bw>`.
### Drive exports from the radio's web page (src/net/MSWebDrives.cpp, src/drive/MSDriveExport.*)
- Open the web page (Wi-Fi screen > Phone or computer, or Drive sheet > MeshSonar > "Export drives"), then go to
  `http://<radio ip>/drives` (also linked from `/`). The page asks for the 6-digit code shown on the Wi-Fi screen (and
  in the Drive sheet's "Exports" row); five wrong codes lock the code out for 60 s. A paired app's token
  (`Authorization: Bearer ...`) works instead: `GET /drives` lists the drives, `GET /drives/get?id=<8 hex>&fmt=csv|gpx|kml`
  downloads one. With the code the list posts `code`, `id`, `fmt` to `POST /drives/get` (no code in the URL).
- Every drive in the index (newest first, the running one too: what is on SPIFFS so far) gets CSV, GPX and KML buttons.
  The file is named `drive-YYYYMMDD-HHMM-<id>.<ext>` (UTC start time). It is streamed with chunked HTTP from the SPIFFS
  drive file one ping at a time (8 KB PSRAM out buffer + 6 KB row buffer + the cursor, ~18 KB PSRAM while a download runs,
  freed after); the web task yields after every 8 KB. The web task reads only a copy of the drive list and home zone that
  the UI loop refreshes every second under a lock, so the drive engine's working set is never touched from the web task.
- Pings inside the Drive home zone (the rule the engine uses for pings and uploads, `MSDriveExport::inHomeZone`) are never
  exported, also from drives recorded before the zone was set. Trail points (position only) are not exported.
- Repeater names and positions come from contacts (repeaters whose key starts with the path hash).
- **CSV** (MeshMapper import layout, as meshcore_cardputer writes it), header
  `Time,Latitude,Longitude,Status,Repeater,Name,SNR,RSSI,RemoteSNR,Packet,Accuracy,RptLat,RptLon`, CRLF line ends:
  - `Time` ISO 8601 UTC of the ping; `Latitude`/`Longitude` where the ping was sent (6 decimals);
  - `Status` 5 = a repeater repeated the ping and we heard the repeat (one row per repeater; `SNR`/`RSSI` of the repeat
    we heard, `Repeater` = first path hop as hex, 1-3 bytes); 0 = nothing repeated the ping (one row, `Repeater` empty);
    6 = the two-way check answered (`Repeater` = 8-byte key prefix, `SNR` = our SNR of it, `RemoteSNR` = its SNR of us);
  - `Name` the contact name (quoted when it holds a comma or quote); `Packet` the ping's packet hash (8 bytes hex);
    `Accuracy` empty (the GPS gives no accuracy figure); `RptLat`/`RptLon` the repeater's advertised position or empty.
- **GPX** 1.1: one track, one `trkpt` per ping with `<time>` and extensions in namespace
  `https://meshsonar.com/xmlns/drive/1`: `ms:heard` (repeaters that repeated it), `ms:snr` (best SNR, dB, when heard),
  `ms:repeaters` (their hex ids), `ms:twoway repeater= in= out=` (two-way check), `ms:manual` (a "Ping now" ping).
- **KML** 2.2: one placemark per ping (name = UTC time, `TimeStamp`, description lists each repeater with its SNR and the
  two-way result), coloured by the best SNR heard: green >= +5 dB, yellow -5 to +5 dB, red below -5 dB, grey = heard
  nothing (the same grades as "Coverage now").
- Console: `drive export <id|last> csv|gpx|kml [max pings, default 20]` prints the same output to the serial console
  (and how many pings the home zone left out).

### Smart pinging and the region's driving rules (default On; console `drive set smart 0|1`)
- An automatic ping in a spot that is already mapped is one zero-hop check of nearby repeaters, not a flood. Mapped is the
  phone app's rule: a repeater heard a ping in this coverage cell in the last 3 days, or heard one of this drive's own pings
  within 140 m. If no repeater answers the check, the flood goes out right after it.
- "Inside a cell": the nearest cell centre, if it is no farther than one H3 edge length at the overlay's resolution
  (res 8: 531 m). Near a corner a point may count for the neighbouring cell.
- The radio reads its region's rules (`/api/cmh/wardrive-rules`) together with the coverage overlay and keeps them with it:
  the number of days that count as mapped, floods an hour for each driver (never more than one in 30 s), the scope drive
  floods carry, checks only, or listening only. Until they were read, the defaults apply: 3 days, 120 floods an hour.
  Path hash size is shown by the app only; the radio does not change its own setting for it.
- Ping now floods anywhere, except in a region without floods, where it is a check too.

### Drive strip and sheet states
- The strip has three lines (portrait 240x320 and landscape 320x240): the live state, the drive so far
  ("12 pings · 75% heard · 3 skipped · 2.1 km · 12:03"), and a third line: "Home zone: no pings or uploads here" or
  "GPS fix is old: waiting for a fresh one" (amber; line 1 turns amber too), else the last two-way check
  "two-way: <repeater name, or its key hex> in X / out Y dB" (green) or "two-way: no repeater answered", else a hint.
  The map's scale, card and attribution sit above the taller strip (`drive_bar_height()`).
- The sheet shows the same states as rows under the drive numbers (Home zone, GPS fix is old, Two-way check with the
  repeater name, both SNRs, its key hex and when), the skipped count, the "Skip covered spots" setting, and in the
  MeshSonar section "Exports: open http://<ip>/drives on Wi-Fi" with the code while the web page is open, or an
  "Export drives" row that opens it for 10 minutes when Wi-Fi is up.
## 0.4 Phase 7 (2026-12-03): themes, keyboard accuracy, safety, backup

### Themes (Settings > Screen > Theme; src/ui/MSThemePal.h, MSTheme.cpp)
- **Dark** (default, the app's palette, unchanged), **Amber night** (amber and red on black, no blue at all, the map
  recoloured to amber of the same brightness: keeps night vision while driving), **High contrast** (white on black, orange
  accent, 2 px white outlines on cards, buttons and keys: bright sun). Saved in NVS `msui/theme`; switching rebuilds every
  screen (the text-size path) and re-initialises LVGL's theme. Console `theme [dark|amber|contrast]`.
- Every theme is checked by test/test_theme with the WCAG 2.x formula: text, muted text and accent on every surface, the
  labels on filled buttons and chips, status colours and map markers >= 4.5:1; the deliberately dim "old" colour >= 3:1;
  Amber night has blue = 0 in every colour and in the recoloured map.

### Keyboard accuracy (src/ui/MSKeySnap.h, MSUI.cpp compose)
- Every key types on **lift**: the highlight and popover follow the finger, and the key under the finger when it comes up
  is typed (LVGL used to type on touch-down and drop the key when the finger slid).
- V4-R8 (2.4.17): that panel's reports wander while a finger holds still, so a press stays where it landed until the finger
  has moved 12 px, and one far report is ignored (`src/board/MSTouchHold.h`, test_touch_r8). The V4's touch is locked by
  test_touch_v4: change it only on purpose, after a run on a real V4.
- V4-R8 (2.4.22): its panel is off near the edges, most at the top (measured with the touch test on one V4-R8). A fixed correction,
  the same for every radio, takes the steady part out (`src/board/MSTouchEdge.h`).
  2.4.24 fits it on 90 presses of six runs and covers the middle, the right side and the lower right corner too. The 8 to 10 pixels
  left differ at every press, so they are met where the press is used: a press up to 14 px beside a button (10 px over the map)
  counts for the nearest button (`src/ui/MSTapReach.h`; not on the lock screen), and between two letters of a message the one
  the word goes on with is typed (`MSKeySnap::likely_key`), never when the press is within 3 px of a letter's middle.
  Console: `reach 0|1` turns both off and on.
  2.4.25: the correction at the panel's top holds up to 188 across instead of fading from 160. That strip lies under backspace of
  the sideways keyboard and had no cross in the test; its size comes from a tester's report, not from a measurement. Four crosses cover it now.
  2.4.25 also took a new zero point after the screen was lit. It made no difference on a real V4-R8, so 2.4.26 dropped it. (Its "Zero 12" was
  no reading of the zero point: see 2.4.28.) The same photo gave panel type 12.10 with settings version 3; versions 4 and 5 exist. In 2.4.26 the touch test reads the
  controller's settings and its 12 sensors while a cross is held (`src/board/MSTouchSense.h`, read only, only during the test) and shows
  them as two square codes, one after the other. `tools/touchcode.py PHOTO PHOTO` reads them.
  2.4.27: the first codes from a real V4-R8 gave its settings (panel 12.10, version 3) and 38 presses, 19 of them sideways. Its controller runs
  program 0248; the place of the 12 sensors in memory was known for 0224 only, so they read as 0. Sideways the correction is now its own
  (`MSTouchEdge::side`): only the panel's part, plus 10 px up and 4 left on the screen as it is held.
  2.4.28: 0x91D8, where the sensors are in program 0224, holds a constant 12 in 0248. The touch test therefore reads the whole working memory
  (0x9000 to 0x9DFF) once with no finger there and once at each press, into PSRAM, and `MSTouchSense::find` looks for the 12 numbers that
  move with the finger. The codes carry them, the two numbers on each side, and the same with no finger there (the zero point).
  Console `tram` prints all that was read, while the test's result is on the screen.
  2.4.30: the first codes from 2.4.28 held return addresses instead of sensors (0x9B2E is where that program keeps them), and 0x8000 to 0x8FFF had
  not been read. Now 0x8000 to 0x9DFF is read, 512 bytes a sample, so a cross is held for about half a second, and `find` tries every run of
  12 numbers, side by side and every other one: a straight line from their shares to the place the controller gave, checked on each press with that
  press left out. The best run is sent. Tried on memory images from a replay of program 0224 with leftovers in the way: right in 30 of 30.
- The cursor (2.4.29) is an orange bar that blinks every half second while the keyboard is open (`cursor_blink`, and `cursor_in_view` for a
  space that fills the line). LVGL's keyboard gives the focus to itself instead of the field, and an unfocused field shows no cursor.
- A touch in the gap between keys or in the edge padding **snaps to the nearest key**; lifting more than 14 px away from
  every key types nothing (the way to cancel a press).
- **Landscape rows are 41 px** (were 32): the top bar is one 28 px row (close, recipient, quick messages, Send) and the text
  field one 28 px line. The chip row does not fit in landscape any more; the list button opens the same grouped quick
  messages over the keyboard. Portrait is unchanged (rows 47 px, chips kept). Prompts, Wi-Fi password, compose, reply and
  the CardKB are unchanged. Console `kbsnap` (rows, smallest row, snap counters) and `kbsnap X Y` (the key a touch types).

### Safety
- **Hold to confirm** (1 s, a red bar fills across the button; lifting early empties it): delete a chat, leave a channel,
  remove a contact, forget a Wi-Fi network (was: instant on a long press), forget Wi-Fi apps, restart the radio, unlink the
  MeshSonar account, and on a repeater's admin page Reboot and Clear stats. Typing "delete" / "remove" / "leave" /
  "reboot" is gone. There is no factory-reset or erase action in the UI to guard. Console `hold`, `hold confirm|cancel`.
- Every dialog (yes/no, pick list, hold) **ignores taps for 300 ms** after it opens, so a tap meant for the screen under
  it (for example when "App on Wi-Fi" pops up) cannot answer it.
- The safe answer is on the **left** in every dialog (checked: askYesNo, hold, pick list's Back).

### Backup and restore (src/net/MSBackup.*, MSBackupFmt.*, the radio's web page)
- Settings > Phone and Wi-Fi > Wi-Fi > Phone or computer, then the page at the radio's address. The page now has one code field for all
  actions, plus **Back up** (downloads `meshsonar-backup-<key>.json`) and **Restore** (choose the file, tick groups,
  Restore). Same sign-in as the map upload: the code on the Wi-Fi screen or a paired app's token; 5 wrong codes lock
  backup and restore for a minute.
- In the file: settings by group (Screen, sounds and map; Drive; MeshSonar sharing and brokers; Region), channels (names
  and keys), contacts (every field of MeshCore's contact record plus `advert`, MeshCore's own export of the signed advert),
  the count of paired and trusted Wi-Fi apps, and the names of saved Wi-Fi networks. **Never** in it: the private key, Wi-Fi
  passwords, app tokens, the lock PIN, the drive upload key. Restore writes only the allow-listed keys (a crafted file cannot
  set a PIN or a token), checks types and ranges, adds or updates contacts (others stay) and sets channel slots.
- Settings take effect after an automatic restart 8 s after the restore (MeshCore has saved the contacts by then). Wi-Fi
  networks are listed only: without passwords they cannot be joined, so the page says to join them again.
- Memory: the file is never held whole on the radio. The backup streams in 6 KB PSRAM pieces (about 12 contacts per UI
  loop step); the page sends a restore in small requests (contacts 8 at a time), paced on MeshCore's command queue.
- Console `backup` (what a backup holds now) and `backup settings` (prints the settings part).
## 0.4 Phase 5 (2026-12-03): messaging and radio

### DM auto-retry (src/ui/MSRetry.h, UITask::sendAttempt / checkTimeouts)
- Settings > Messages, sounds > **Auto-retry DMs** (Direct message acks 1 or 2 is under Advanced) (default On, NVS `msui/dmretry`).
- On (2.3, 2026-12-12): exactly the official MeshCore app's policy (v1.51) and the phone app's (`lib/chat/outbox.dart`):
  up to 8 tries. Tries 1-4 go the way MeshCore chooses (direct on the stored route, flood when there is none); before
  try 5 the route is forgotten once (`resetPathTo`, only when one is stored); tries 5-8 follow (floods unless a reply
  brought a new route). Each try waits MeshCore's own timeout estimate x 1.2, plus 0-1 s at random before the next try.
  No ACK after the last try: "Not delivered". A text over 158 bytes gets 4 tries (tries 5+ need 2 bytes for the attempt
  byte), as on the phone.
- Off: one try (direct if a route is stored, else flood), then "Not delivered" after the wait.
- A restart (update, crash, Restart) does not end the tries: the message waits once more for its confirmation, then the
  tries it has left go out, counted from before the restart. Not when it is over 10 minutes old, or when the radio lost
  power (it cannot tell for how long): then it is "Not delivered" and "Send again" works.
- 0.4 to 2.2: 3 tries on the route, a reset, 2 floods, waits growing x1 to x3 with 0-25 % jitter. Before 0.4: 3 tries.
- Every try keeps the message's timestamp and text, so a receiver that already has it drops the repeat; MeshCore's
  attempt number goes up on every try, so each packet is new on the air and has its own ACK. "Send again" on a failed
  message is a new send (new timestamp, tries from the first), as the official app's and the phone's Try again.
- Bubble while trying: "try 3 of 8 · direct" ("sent direct" / "sent by flood" on the first try or with auto-retry off).
  Details: Tries ("3 direct, 1 flood · up to 8 tries (4, then a route reset and 4 more)"), seconds left until the next
  try or Not delivered, the route used. Serial prints one `DM <name> try N ...` line per try.

### Channel "Heard N" (UITask::onRawRx), checked
- Counts every repeat of our post heard in the 2 minutes after sending (decrypted, timestamp and text match), like the
  phone app. Bubble "heard N repeats" and Details "Heard N repeats · best SNR" now use the same words and number; Details
  lists each repeater (hops, SNR, RSSI, seconds after sending). No repeat yet: "sent · no repeat heard yet".

### Flood scopes / regions (src/ui/MSScopes.*, MSScope.h, MSUIScope.cpp)
- MeshCore 1.19 gives the companion: a saved default scope (CMD_SET/GET_DEFAULT_FLOOD_SCOPE 63/64, NodePrefs
  default_scope_name/key), a session-wide override for the phone app (CMD_SET_FLOOD_SCOPE_KEY 54, not saved), and
  anonymous REGIONS requests to repeaters (CMD_SEND_ANON_REQ 57, type 1). It has **no per-channel scope** (MyMesh says
  "TODO: have per-channel send_scope").
- **Default scope**: Settings > Radio > Flood scope opens a list: None, the current scope, regions found nearby, Type a
  region name..., Find regions nearby. Names are kept as `#name` (letters, digits, - _ ., up to 29; case kept); key =
  first 16 bytes of SHA-256 of `#name`, as MeshCore's repeaters work it out. Fix: before 0.4 "ohio" typed without the
  `#` was hashed without it, a key no repeater knew. Private `$` regions and `*` are refused (no key from the name).
- **Per-channel scope** (our addition, since 1.19 has none): in a channel, the menu (top right) > Flood scope: Radio
  default / None / a region. Posts written on this screen are then flooded with that region's transport code (or none)
  through MeshCore's public `sendFlood`, the same packet `sendGroupMessage` makes. Posts sent from a phone app use the
  app's own scope. The session override is not touched (it is the phone app's). Saved in NVS `msscope` by channel key;
  the thread header shows "Channel · scope #x" / "Channel · no scope"; Details of a post shows the channel's scope.
- **Find regions nearby**: a zero-hop discover (repeaters, full keys, 6 s), then a REGIONS request to each repeater
  that answered (up to 8, one at a time, 2 min cap). A repeater in the contacts with no stored route first gets the
  0-hop route (it answered from direct range; repeaters answer REGIONS only when sent direct). One not in the contacts
  is a temporary MeshCore entry until restart (hidden from Nodes). The list opens again with the results.
- Console: `scope`, `scope default <#name|none>`, `scope channel <slot> <default|none|#name>`, `scope scan`.

### Radio settings safety (src/ui/MSBand.h, MSUITools.cpp)
- Save (Tools > Radio) first checks: the whole channel (centre +/- half the bandwidth) inside **902-928 MHz**, TX power
  from -9 to MAX_LORA_TX_POWER (22 dBm), a LoRa bandwidth, SF 5-12, CR 5-8. Refused with the reason, e.g.
  "927.950 MHz with 125 kHz bandwidth uses 927.8875-928.0125 MHz: outside the US band (902-928 MHz). Not saved."
  Only the US band is known: radios set to another band (EU 868) cannot save here.
- **Try, then keep**: the new settings apply at once and "Keep these radio settings?" counts down 60 s. Keep: done.
  Revert or no answer: the previous frequency, bandwidth, SF, CR and TX power go back. A restart before Keep also goes
  back (previous settings in NVS `msradio/prev`). If MeshCore refused them (repeat on outside its allowed bands) the try
  ends at once with a message.
- Console: `radio`, `radio check <MHz> <kHz> [dBm]`, `radio try <MHz> <kHz> <SF> <CR> [dBm]`, `radio keep`,
  `radio revert`.

## Share position when moving (src/ui/MSUIBeacon.cpp, MSBeacon.h; Settings > Privacy)
- Row "Share position when moving": Off (default) / Every 500 m / Every 1 km / Every 5 km, saved in NVS `msbeacon/dist` only when tapped.
- Every 5 s the UI loop checks `MSBeacon::should_send`: a GPS fix, outside the Drive home zone (Drive settings), at least 5 minutes since the last one, and moved the chosen distance from where the last one was sent (the first fix only sets the start point). Then the normal self advert is sent zero-hop (`MSCmd::advert(false)`, the same call as the Advert tile's "Nearby"): nearby radios only, no mesh-wide flood every few minutes.
- Nothing is sent while Privacy > "Position in my adverts" is Hidden; turning the row on while it is Hidden shows a toast saying so.
- Unit tests: `test/test_places` (distance, interval, home zone, millis wrap).

## Fewer things on a screen (2.4.4)
- Settings: Phone and Wi-Fi, Radio, "Messages, sounds", Screen, MeshSonar, Device, and Advanced (path hash size, repeat
  packets, direct message acks, RX boosted gain, front-end amplifier, who gets telemetry, battery scale, touch,
  CardKB). Row ids and handlers are unchanged; which sections are open is kept in NVS `msui/stopen2`.
- Drive settings: Upload now, Smart pinging, Home zone; timing, live upload, two-way check, exports and map layers are
  under Advanced. Map layers: Coverage, Repeaters, Contacts, Drive trail, Follow me; Look has the map, icon and name
  choices. The region and its data are only in Settings > MeshSonar.
- Device info opens with name, key, firmware, battery and uptime; the rest is under Technical. MeshSonar sharing: Share
  packets, four figures and the chart; logging, GPS track and other analyzers are under Advanced.
- Contact and repeater page: at most five actions, then Commands, Quick commands (admins only) and More.
