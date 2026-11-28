# MeshSonar apps (Lua)

Small Lua 5.4 programs that run on the radio: Tools > Apps. One app runs at a time. Apps read mesh data, draw a
simple screen and can fetch small web pages; they can never transmit on the radio. The API below is MeshSonar's own.

## Files

An app is a folder with two files (on the radio: SPIFFS `/apps/<id>/`):

- `main.lua`: the program, text only, 32 KB at most.
- `app.json`:

```json
{"name": "Airtime", "version": "1.0.0", "icon": "AT", "description": "One line shown in the list",
 "permissions": {"http": false}, "memory_kb": 48}
```

`id` is the folder name: 1-10 characters `a-z`, `0-9`, `_`. `icon` is 1-3 characters for the tile. `memory_kb` is the
app's memory (16-96, default 64). `permissions.http` must be true to use `http.get`.

Ways to install:

1. **Built in.** `apps/<id>/` in this repo with `"src": "builtin"` in app.json. `python3 tools/apps_build.py` compiles
   them into `src/lua/MSBuiltinApps.inc`. The radio installs them on first boot and again when the firmware carries a
   new version (a copy the user installed from the catalog or uploaded is kept).
2. **MeshSonar catalog** (Wi-Fi): Tools > Apps > Get more. The radio reads `https://meshsonar.com/firmware/apps/catalog.json`
   (`app catalog <url>` on the console changes it), downloads `main.lua` and installs it only if its size and SHA-256
   match the catalog. `tools/apps_build.py` writes `catalog/` (every app in `apps/`); that folder is published as
   `public/firmware/apps/` in meshcore-insights.
3. **Upload from a computer:** `http://<radio address>/apps` on the same Wi-Fi, with the 6-digit code shown in
   Tools > Apps (the same code as the map upload). Choose `main.lua` (and `app.json` to fill the fields in).

## How an app runs

`main.lua` runs once when the app opens: it builds the screen and starts timers. After that the app only runs when
something calls it: a button, a list tap, a timer, a web reply, a prompt. Each of those calls has a budget of 250 ms
(1.5 s for `main.lua` itself) or 3 million Lua steps; a call over budget stops the app. `pcall` cannot catch that.

Back arrow on the app screen: closes the app (`on_close()` runs if the app defines it) and frees all its memory.
**Hide**: keeps it running in the background (its timers go on, and its `home.set` line shows on the home screen);
tap it in the app list to return. The radio's IO button from the app screen goes home and keeps the app running too.
Hold an app in the list to stop or remove it.

When an app fails, its screen shows the line and the message (`Line 12: attempt to index a nil value`), the last
`print` lines, and **Run again**. The radio carries on normally.

## Sandbox

Available: the base library (without `dofile`, `loadfile`), `string` (without `string.dump`), `table`, `math`,
`utf8`, `coroutine`. `load(text [, name [, mode [, env]]])` compiles text only (never bytecode).
`collectgarbage` accepts only `"collect"`, `"count"`, `"step"` and `"isrunning"`. Not available: `io`, `os`,
`package`/`require`, `debug`.

Pattern functions (`string.find`, `match`, `gmatch`, `gsub`) run in C; the radio's copy of Lua's string library
(`src/lua/ms_lstrlib.c`) checks the same time budget on every pattern step, so any pattern on any text runs normally,
and only a truly runaway match (for example `.-.-.-x` on thousands of characters) is stopped like a runaway loop.
`json.decode` / `json.encode` check the budget too.

## API

### ui: the app's screen

Widgets are laid out in order, left to right, wrapping; `width = "full"` (default), `"half"` or `"third"`.
Colours: `"text"`, `"muted"`, `"accent"`, `"warn"`, `"danger"`. Sizes: `"small"`, `"normal"`, `"big"`, `"huge"`.
At most 40 widgets on a screen.

| Call | What it does |
|---|---|
| `ui.title(text)` | The title in the bar (default: the app's name). |
| `ui.label(text [, {size, color, width}])` | Text, wrapped. `w:set(text)`. |
| `ui.button(text, fn [, {color, width}])` | `fn()` on a tap. `color = "accent"` or `"danger"` fills it. `w:set(text)`. |
| `ui.bar(caption, value, max [, {color, width}])` | A progress bar with the value at the right. `w:set(value [, max [, caption]])`. |
| `ui.chart(values [, {caption, height, max, line, color, width}])` | Bars (or a line with `line = true`), up to 120 values; `max = 0` scales to the data. `w:set(values [, caption])`. |
| `ui.list([{height, items, empty, on_tap}])` | A scrolling list, up to 60 rows. Items are strings or `{title, sub, right, tag, color}`. `w:set(items)`, `w:on_tap(function(index) end)`. |
| `ui.prompt(title, initial, fn)` | The keyboard; `fn(text)` when the user taps OK (not called on cancel). |
| `ui.confirm(title, text, fn)` | Yes / No; `fn(true or false)`. |
| `ui.toast(text [, title])` | A short banner. |
| `ui.clear()` | Removes every widget (old handles then raise an error). |
| `ui.width()`, `ui.portrait()` | Usable width in pixels; whether the screen is upright. |

Every widget also has `w:color(name)`, `w:visible(bool)`; buttons and lists have `w:on_tap(fn)`.

### mesh: read-only radio data

| Call | Returns |
|---|---|
| `mesh.self()` | `{name, key, freq, bw, sf, cr, tx_power, airtime_factor}` |
| `mesh.contacts([max = 30, up to 100])` | Newest heard first: `{name, type, key, heard, age, lat, lon, hops, favourite}`; `type` is `"companion"`, `"repeater"`, `"room"`, `"sensor"`; `heard` is a Unix time, `age` seconds; `lat`/`lon`/`hops` only when known. |
| `mesh.contact_count()` | Number of contacts. |
| `mesh.packets([max = 20, up to 48])` | Packets heard, newest first: `{time, age, ms, snr, rssi, len, type, kind, route, hops, last_hop}`; `kind` is `"advert"`, `"text"`, `"channel"`, `"path"`, `"ack"`, ...; `age` in seconds is right even before the clock is set. Needs Tools > MeshSonar > "Log what this radio hears". |
| `mesh.packets_seen()` | Packets heard since start. |
| `mesh.logging()` | Whether that logging is on. |
| `mesh.stats()` | `{uptime, noise_floor, rssi, snr, tx_air_s, rx_air_s, recv, sent, recv_flood, recv_direct, sent_flood, sent_direct, recv_errors, radio_age, packets_age}` or `nil` until the radio first answers (asked at most every 5 s; this is a local query, nothing is sent on air). |
| `mesh.hourly()` | Packets heard per hour, 24 values, oldest first. |
| `mesh.repeaters_heard([seconds = 3600])` | Distinct last-hop repeaters heard in that time. |
| `mesh.uplink()` | MeshSonar sharing: `{state, sharing, connected, heard_total, heard_hour, sent_total, sent_hour, to_upload, best_snr, iata}` |

### gps, sys

| Call | Returns |
|---|---|
| `gps.position()` | `lat, lon` (GPS, or the position set on the radio), or `nil`. |
| `gps.info()` | `{enabled, valid, sats, lat, lon, alt}` |
| `sys.millis()`, `sys.uptime()` | Milliseconds / seconds since start. |
| `sys.time()` | Unix time, or 0 when the clock is not set yet. |
| `sys.clock([t])`, `sys.date([t])` | `"14:05"`, `"2026-11-27 14:05"` in the radio's time zone. |
| `sys.battery()` | `millivolts, percent` |
| `sys.wifi()` | `true, ssid` when Wi-Fi is connected, else `false`. |
| `sys.firmware()` | Firmware version. |

### timer

`timer.every(ms, fn)` and `timer.after(ms, fn)` return an id; `timer.cancel(id)`. At least 100 ms, at most 8 timers.

### store: small saved values

`store.set(name, value)` (string or number, 2 KB at most, `nil` removes; returns `true` or `false, why`),
`store.get(name)` (string or `nil`), `store.remove(name)`, `store.list()`. Names: 1-10 characters `a-z 0-9 _`;
8 values per app. Kept across restarts in `/apps/<id>/`; removing the app deletes them.

### http (permission `http`)

`http.get(url, function(status, body, err) end)` returns `true`, or `false, why` (no Wi-Fi, another request running,
not enough memory). One request at a time, replies up to 16 KB, 10 s timeout, https certificates checked.

### json, home, app, print

- `json.decode(text)`, `json.encode(value)` (JSON `null` becomes `nil`).
- `home.set(text)`, `home.clear()`: one line on the home screen, shown in turn with the radio settings while the app runs.
- `app.id`, `app.name`, `app.version`, `app.exit()`, `app.memory()` (`used, cap` in bytes).
- `print(...)`: the app's log (the last lines show when it fails; `app log` on the console; Serial `APP> ...`).
- Define `function on_close() end` to save something when the app is closed.

## Example

```lua
ui.title("Hello")
local n = 0
local l = ui.label("Tapped 0 times", { size = "big" })
ui.button("Tap", function() n = n + 1; l:set("Tapped " .. n .. " times") end, { color = "accent" })
timer.every(5000, function() home.set(mesh.packets_seen() .. " packets heard") end)
```

## Console (serial, 115200)

`app list`, `app run <id>`, `app stop`, `app mem`, `app log`, `app error`, `app catalog [url | default]`,
`app install <id>` (after `app catalog`), `app note`, `app remove <id>`.

## Limits on this radio

- Memory: each app's arena is taken from PSRAM when it opens and needs that much plus 24 KB free; with Wi-Fi, TLS
  and the map cache running, PSRAM free is about 150-220 KB, so the 96 KB maximum may not always fit. The app says so.
- Web requests run in their own task at the idle task's priority (the TLS handshake is seconds of crypto at 80 MHz
  and must not starve core 0's idle task, which the task watchdog watches); the UI loop only checks for the reply.
- A web request needs about 13 KB of internal RAM free (a 4.5 KB task while it runs) and 48 KB of PSRAM beyond the
  reply; when the radio is short (Bluetooth, Wi-Fi, MeshSonar upload all running) `http.get` returns `false` with why.
- Native test of the host (sandbox, budget, memory cap, every app): `sh tools/lua_host_test/run.sh`.
