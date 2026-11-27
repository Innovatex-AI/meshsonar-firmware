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
