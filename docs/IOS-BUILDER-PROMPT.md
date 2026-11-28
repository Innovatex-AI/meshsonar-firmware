# Prompt for the MeshSonar app builder: MeshSonar radio integration

Paste everything below the line into the MeshSonar app (Flutter, `~/MeshSonar/meshsonar`) builder session.

---

## Goal
The MeshSonar app already works with any MeshCore radio as a normal companion over Bluetooth. Andy now has radios running
**MeshSonar Firmware** (Heltec V4 + Expansion Kit touch, and Heltec V4-R8 + Kit V2): unmodified MeshCore companion
v1.18.0 plus a MeshSonar touch UI, Wi-Fi, an on-radio packet/wardrive log, its own MeshSonar uplink, offline map packs,
Lua apps, spectrum scan, signal probe and over-the-air updates. Build the app side so the app recognises a MeshSonar
radio and controls those parts from the phone: a MeshSonar radio settings page, pairing, wardrive and sharing control,
log and backlog, map pack push, firmware update, Lua apps, owner link, spectrum and probe results.
The app must keep working exactly as today with stock MeshCore radios: none of this shows, runs or costs anything unless
the connected radio is a MeshSonar radio.

Read first: `AGENTS.md`, `docs/ARCHITECTURE.md`, `docs/PROTOCOL.md`, `docs/FEATURES.md`. The firmware reference is
`~/MeshSonar/wt/fw-appapi/docs/APP-INTEGRATION.md` (branch `feat/appapi` of `meshsonar-firmware`; after merge,
`~/MeshSonar/meshsonar-firmware/docs/APP-INTEGRATION.md`). It is the contract: endpoints, fields, error codes, the
pairing texts and a signature test vector. Where this prompt and that file differ, the file wins; tell Andy.

## What the radio offers (summary of APP-INTEGRATION.md)
1. **Identification over Bluetooth, nothing new on the wire.** DEVICE_INFO's firmware version string is
   `v1.18.0-ms<MeshSonar version>` (e.g. `v1.18.0-ms0.1.0`) instead of `v1.18.0`. Detect with
   `^v?(\d+)\.(\d+)(?:\.\d+)?-ms(\d+\.\d+\.\d+)`. `parseFirmwareVersion` in `lib/radio/caps.dart` already reads 1.18 from it,
   so existing gates keep working. The manufacturer string is MeshCore's board name (`Heltec V4 TFT`, `Heltec V4.3 TFT`,
   `Heltec V4 R8 TFT`). BLE name and service UUID are stock. There is NO MeshSonar data in the BLE companion protocol and
   there must not be any attempt to add some (MeshCore is never patched).
2. **Local app API over Wi-Fi**, `http://<radio>/api/app/v1/...`, port 80, plain HTTP on the local network, JSON replies.
   Every POST carries `X-MS: 1`; authorised calls carry `Authorization: Bearer <token>`. Errors are
   `{"error": "...", "status": N}` with 401 (pair again), 403, 409, 410, 423 (radio locked), 429, 503 (busy, retry).
   The radio's web console switch must be On (it is by default) and the radio must be on Wi-Fi.
3. **Discovery.** mDNS host `meshsonar-<first 8 hex of the radio's public key, lower-case>.local`; DNS-SD
   `_meshsonar._tcp`, TXT `v=1 api=/api/app/v1 fw=… core=… board=… pk=<8 hex>`; `GET /api/app/v1/info` (no token) gives
   `key`, `fw`, `core`, `board`, `model`, `name`, `host`, `ip`, `paired`.
4. **Pairing that proves it is the same radio** (signed pairing, uses CMD_SIGN_* that `ClaimRadio.sign` already sends):
   app nonce -> `POST pair/start` -> check the radio's signature over `meshsonar-app-hello:v1:<key>:<app_nonce>:<nonce>`
   with the Bluetooth key -> build `meshsonar-app-pair:v1:<key>:<nonce>:<app_nonce>` yourself -> radio signs it over
   Bluetooth -> `POST pair/finish` -> token. Fallback without Bluetooth: `POST pair/ask` + poll `GET pair/ask?n=` while
   the person taps Allow on the radio. Up to 4 apps per radio; `tokens`, `tokens/revoke`, `unpair`.
5. **Endpoints**: `status`, `uplink` (capture / share / wardrive / IATA), `log` + `log/file` + `log/records` + `probes` +
   `probe/now`, `maps` (+ upload `POST /maps`), `apps` + `apps/run|stop|remove|catalog|install` (+ upload
   `POST /apps/upload`), `ota` + `ota/check|install|channel|auto|restart` (+ upload `POST /update`), `settings`, `lock`,
   `owner` + `owner/clear`, `spectrum` + `spectrum/start|stop`. Uploads take the same Bearer token.
6. **Uplink status**: the radio's own MQTT `status` message carries `"meshsonar": {fw, core, board, capture, share,
   wardrive, linked, app_api}`. Nothing for the app to do; do not publish MeshSonar radio data yourself.

## Rules (in addition to AGENTS.md)
- Stock radios first: every new code path is behind `RadioCaps.isMeshSonar` (new). With a stock radio the app looks and
  behaves exactly as build 77; add tests that prove it (no request to any local address, no new rows on Radio screens).
- Signing guard: extend the signing guard next to `signableProofText` (`lib/core/person_identity.dart`) with a
  `signablePairText(bytes, pubkeyHex)` that accepts ONLY `meshsonar-app-pair:v1:<this radio's key, 64 lower hex>:<32 lower
  hex>:<32 lower hex>` and only when the app itself generated that app nonce in the last 2 minutes. Never pass server- or
  radio-supplied text straight to `sign`. The existing login-proof guard stays as it is.
- Privacy: nothing from the radio API goes to MeshSonar servers through the app (the radio uploads its own data). No position,
  name or identifier in on-air text (the `MS:` ping rule is unchanged). Tokens live in `flutter_secure_storage`, keyed by
  the radio key, never logged, never in diagnostics exports (redact them in `lib/core/redact.dart`).
- Pure Dart: protocol parsing, the API client and the pairing state machine go in `lib/core` / `lib/radio` (no Flutter
  imports), UI in `lib/ui`, platform bits (Bonjour) behind a seam in `lib/platform`. Use the existing `http` and
  `cryptography` (Ed25519 verify) packages. A new package needs a licence check (MIT/BSD/Apache only) and a
  `THIRD_PARTY_NOTICES.md` entry.
- iOS: add `NSLocalNetworkUsageDescription` ("MeshSonar talks to your MeshSonar radio on your Wi-Fi."), `NSBonjourServices`
  = `_meshsonar._tcp`, and `NSAppTransportSecurity` / `NSAllowsLocalNetworking` = YES (plain HTTP to local addresses only;
  do not add `NSAllowsArbitraryLoads`). Android: a network security config that allows cleartext only for local
  addresses, and NSD for discovery (Android does not resolve `.local` names in `getaddrinfo`).
- Discovery order: (1) the last address that worked for this radio key, (2) `meshsonar-<pk8>.local` built from the
  Bluetooth key (iOS resolves it with no browsing), (3) DNS-SD browse for `_meshsonar._tcp` matching TXT `pk`,
  (4) an address typed by the person (shown on the radio's Wi-Fi screen). Always confirm with `GET /info` that `key`
  equals the Bluetooth key before using an address.
- Timeouts: 4 s per call, one request at a time per radio (the radio's server is single-threaded), retry 503 once after
  1 s. Poll at most every 2 s, and only while a screen that needs it is open and the app is in the foreground.
- Never block or slow the Bluetooth companion link; the Wi-Fi part is optional and fails quietly to a "Not on Wi-Fi" state.
- Plain English labels, the app's existing theme, light and dark, phone and iPad layouts, Dynamic Type.
- Follow AGENTS.md for tests, `flutter analyze`, version bump, CHANGELOG and docs (PROTOCOL: local app API section,
  ARCHITECTURE, FEATURES). Do not cut a release or upload; Andy does that.

## Build this

### A. Detection (`lib/radio`)
- `MeshSonarFw` value: `msVersion`, `coreVersion`, `boardName`; `MeshSonarFw.tryParse(DeviceInfoFrame)`.
- `RadioCaps.isMeshSonar`, `RadioCaps.meshSonar` (null on stock radios). Unit tests: `v1.18.0` (stock), `v1.18.0-ms0.1.0`,
  `1.18-ms0.2.10`, `v1.17.1-observer-x` (stock), empty and missing strings.

### B. API client and pairing (`lib/core/msradio/`)
- `MsRadioApi` (base URL, token, typed calls for every endpoint in section 4 of APP-INTEGRATION.md, typed errors per status).
  Parse tolerantly: unknown fields ignored, missing optional fields null (same style as `person_observers.dart`).
- `MsRadioDiscovery` (order above, caches the last good address per radio key).
- `MsPairingFlow` state machine: idle -> finding -> starting -> verifyingRadio -> signing -> finishing -> paired, or
  wrongRadio / signFailed / expired / refused / rateLimited / notOnWifi / failed; approval path: asking -> waiting -> paired /
  refused / locked. The radio-signature check (`hello` text) must pass before anything is signed.
- Token store per radio key; on 401 from any call drop the token and offer pairing again.
- Tests: the signature test vector in APP-INTEGRATION.md section 3.1 (verify `hello_sig` and `pair_sig` against `key`),
  a fake HTTP server (MockClient) for the whole flow, wrong key in `/info`, bad `radio_sig`, 410 on finish, 429, approval
  yes / no / locked / timeout, and the signing guard refusing every other text.

### C. Screens (`lib/ui/msradio/`)
Entry: on the Radio screen (`lib/ui/radio/radio_screen.dart`), only for a MeshSonar radio, a "MeshSonar radio" row with the
MeshSonar version and a Wi-Fi state chip (Paired, Not paired, Not on Wi-Fi). It opens **MeshSonar radio**, a page with
these sections (each its own screen or sheet where it grows):
1. **Pairing**: what it is for, "Pair over Wi-Fi" (signed; one tap when the radio is on the same Wi-Fi), "Ask on the radio"
   (approval), "Enter address", "Forget this radio" (unpair + delete token). Shows radio name, key prefix, address, host.
2. **Overview**: from `status`: battery, uptime, clock and its source, Wi-Fi network and signal, uplink state, memory
   (only in a "Details" fold), firmware and board.
3. **Sharing and wardrive**: switches Log what the radio hears (`capture`), Share with MeshSonar (`share`), Wardrive GPS
   points (`wardrive`, needs capture), IATA code field; uplink state line; counters heard / sent / last hour.
4. **Log and backlog**: waiting to upload (`pending`), sent from backlog, oldest accepted age, dropped, logged, log size,
   24-hour bar chart from `hourly`, files with sizes; "Save log to phone" (downloads `log/file` old + current into the
   app's documents and opens the share sheet), "Show on map" (GPS points and probe results from `log/records` drawn with
   the existing small map / `MapPreview`; paged with `off`/`next`). Never upload these records anywhere.
5. **Map pack**: pack name, zooms, tiles, size, free space; "Send a map pack" (pick an `.msmp` file from Files, upload to
   `POST /maps?size=`, progress from `status.maps`), last result text.
6. **Firmware**: running version, board, slot, "Check for update", offer card (version, size, notes, channel), "Install
   over Wi-Fi" (radio downloads it), "Send a firmware file" (pick `.bin`, `POST /update`), Beta channel and Daily check
   switches, Restart with a confirm dialog; pending-verify note ("kept after 1 minute of running").
7. **Lua apps**: installed list (icon text, name, version, source) with Run / Stop / Remove; "Browse catalog" (loads it,
   shows entries with Install / Update / Installed); "Upload an app" (pick `main.lua`, fields id/name/version/icon/
   description, memory, internet access).
8. **Radio screen and sounds**: name, brightness slider, screen timeout picker (the six values), buzzer fitted, volume,
   screen flash, the six event switches (bit mask), quiet hours on/off with start and end; Lock: "Lock now", "Set PIN",
   "Remove PIN" (PIN fields, never stored).
9. **Owner link**: linked state; "Link to my MeshSonar account" lists the person's proven radios (the radio keys the app
   already knows from radio proof / My nodes, excluding this radio's own key) and sends `POST /owner`; "Remove link".
   Explain that MeshSonar then shows the offer under More > Observers (server flag `OWNER_HINTS`; hide the row when
   `capabilities.radioProof` is off).
10. **RF tools**: Spectrum: band presets (US 902-928, around the mesh frequency, EU 863-870), step, duration, Start / Stop,
    a bar chart of `last` with `peak` ticks and the mesh frequency marked; say plainly that mesh receive pauses in short
    bursts while it runs. When `bins_available` is false show "This firmware does not report scan data yet". Signal probe:
    "Probe now", then the newest results from `probes` (answered count, best SNR/RSSI, nodes, repeater ping).
11. **Apps paired with this radio**: `tokens` list, revoke one or all.
All actions show the radio's own error text when it refuses. Every screen works offline from the radio with a clear
"Not on Wi-Fi" state and a retry.

### D. Docs and tests
- PROTOCOL.md: new section "MeshSonar radio local API" (summary + link to the firmware doc), ARCHITECTURE.md (layers,
  token storage, discovery), FEATURES.md (the page), CHANGELOG entry.
- Widget tests: the Radio screen with a stock radio has no MeshSonar row; with a MeshSonar radio it has the row; each
  section renders from fixture JSON (copy the examples in APP-INTEGRATION.md) in light and dark.
- Simulator screenshots per AGENTS.md (iPhone, dark) for the MeshSonar radio page and the pairing sheet, using a fake
  radio (extend `lib/radio/simulator.dart` with a MeshSonar DEVICE_INFO and a fake local API).

## Acceptance tests (Andy runs on a real radio; write them into docs/TESTING.md)
1. Stock MeshCore radio: connect, chat, wardrive as before; no MeshSonar row; no local network prompt; no request to any
   local address (check with the network log).
2. MeshSonar radio over Bluetooth, radio on the same Wi-Fi as the phone: Radio screen shows "MeshSonar radio 0.1.0";
   "Pair over Wi-Fi" finishes in under 10 s with no tap on the radio; the radio's serial console `appapi tokens` lists the app.
3. Two MeshSonar radios on the same Wi-Fi, phone connected to radio A over Bluetooth: pairing always ends on radio A
   (wrong-radio case: point the app at B's address by hand -> "This is not the radio you are connected to").
4. Phone not on Wi-Fi, or radio's web console Off: the page shows "Not on Wi-Fi" within 5 s; Bluetooth chat keeps working.
5. "Ask on the radio" with Bluetooth off: radio shows Allow / No; Allow pairs, No refuses, a locked radio says locked.
6. Sharing / wardrive switches change the radio's own screen (More > Sharing) within 2 s, and back.
7. "Save log to phone" gives two files whose sizes match `log`; "Show on map" draws the GPS points of a short drive.
8. Map pack: send `cmh-20261108.msmp`; progress moves; the radio's map shows the pack after "Done".
9. Firmware: Check shows the offer; "Install over Wi-Fi" downloads and the radio asks to restart; after restart the page
   shows the new version and "kept after 1 minute".
10. Lua apps: load catalog, install one, run it (it opens on the radio), stop, remove.
11. Settings: screen timeout, volume and quiet hours changed in the app show on the radio's Settings pages; Lock now locks
    the radio; Remove PIN with a wrong PIN says "Wrong PIN".
12. Owner link: link to another proven radio; the radio's More > MeshSonar account shows it; remove it.
13. Spectrum: a 10 s US-band scan draws bars and the radio keeps receiving mesh packets afterwards; Probe now shows a
    result within 20 s.
14. Revoke the app's token on the radio (`appapi revoke all`): the next call shows "Pair again" and pairing works again.
15. Phone hotspot: radio joined to the iPhone's Personal Hotspot; discovery and every section work.
16. Full `flutter test` and `flutter analyze` clean; no test removed.

When done, report to Andy: files changed, test counts, simulator screenshots, what was not verified on a real radio.
