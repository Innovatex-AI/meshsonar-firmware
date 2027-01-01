# Repeater stats push

A MeshCore repeater sends its own signed stats packet over LoRa now and then. Observers upload it like any packet;
MeshSonar decodes it and shows it on the repeater's page. No companion login, no Wi-Fi on the repeater.

## Build (any repeater variant)

    ./build.sh <MeshCore dir> <repeater env>          # stock MeshCore or an observer fork

`apply.py` copies five files into `examples/simple_repeater` and adds six small blocks to `MyMesh`, all behind
`WITH_STATS_PUSH`. No `platformio.ini` changes.

## Settings page

Firmware with the observer web page (`start webconfig`, then open the address it prints) gets a **Push** tab with the same
settings as switches. `apply.py` adds it from `webui-panel.html`; it runs the commands below.

## Owner commands (repeater CLI, admin)

| Command | Does | Default |
|---|---|---|
| `get push` | current settings | |
| `push on` / `push off` | all of it | on |
| `push now` | send now (once in 10 minutes) | |
| `set push.fields basic,link,neighbors,radio,regions,sensors,gps,memory,wifi` (or `all`) | what is sent | `basic` |
| `set push.interval 6` | hours (3 to 168; `15m` in test builds) | 6 |
| `set push.neighbors 24` | hours between neighbors, radio and region sections | 24 |
| `set push.alerts on` / `off` | restart, low battery, noise jump (3 an hour at most) | on |
| `set push.path zero` / `a1b2,c3d4` / `flood` | how it travels (flood: once a day at most) | zero |

Never sent: passwords, keys, Wi-Fi name or password, contacts, commands, position.

## Packet

Group datagram on channel `#meshsonar-stats`, data type `0xFF53`, signed with the repeater's key.
Layout: `StatsPushCodec.h`. Shared decoder examples: `test/vectors.json`.

## Tests

    test/run.sh
