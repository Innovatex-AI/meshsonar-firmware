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
