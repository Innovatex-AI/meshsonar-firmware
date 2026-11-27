# Third-party notices

Libraries and data compiled into MeshSonar Firmware, with version, licence and source. Each feature adds its own
section. MeshCore (MIT), LVGL (MIT), LovyanGFX (FreeBSD) and the Barlow fonts (SIL OFL 1.1) are listed in README.md.

## Lua 5.4.9 (app platform)

- Name: Lua, version 5.4.9 (released 2026-08-10)
- Licence: MIT. Copyright (C) 1994-2026 Lua.org, PUC-Rio. Full text: `lib/lua54/LICENSE`.
- Source: https://www.lua.org/ftp/lua-5.4.9.tar.gz, SHA-256
  `2335b6c582a52654f94612bf10d2f4672805d05329aa6568b1d8cd9e5c6fb8e6`, which matches the checksum lua.org publishes
  on https://www.lua.org/ftp/ (checked 2026-11-27).
- Where: `lib/lua54/src/`, the release's `src/` folder unmodified. `lib/lua54/library.json` builds the core and the
  base, string, table, math, utf8 and coroutine libraries only (no `lua.c`, `luac.c`, io, os, package or debug
  library), with `LUAI_MAXCCALLS=24` (real apps need about 14 levels; the host also checks the real stack pointer).
- Used by: `src/lua/` (app host) and `src/ui/MSUIApps.cpp` (app screens).
