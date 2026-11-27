#!/bin/sh
# Native (computer) test of the app host: the real src/lua/MSLuaHost.cpp and MSJson.cpp with the vendored Lua,
# firmware APIs stubbed (stub/). Checks the sandbox (no io/os/require/bytecode), the time budget (plain, pcall,
# xpcall and coroutine loops), the memory cap, error lines, JSON, the mesh API shapes, timers, and runs every app
# in apps/ for six seconds of timers with a stand-in ui library. Memory figures are for a 64-bit computer: on the
# radio (32-bit) they are smaller; `app mem` on the radio gives the real ones.
# Usage: sh tools/lua_host_test/run.sh   (from the repo root; needs cc/c++)
set -e
R=$(cd "$(dirname "$0")/../.." && pwd)
T=$(mktemp -d)
L=$R/lib/lua54/src
for f in "$L"/*.c; do
  b=$(basename "$f" .c)
  case $b in lua|luac|liolib|loslib|loadlib|ldblib|linit|lstrlib) continue;; esac
  cc -O1 -w -DLUAI_MAXCCALLS=24 -c "$f" -o "$T/$b.o"
done
cc -O1 -w -I "$L" -c "$R/src/lua/ms_lstrlib.c" -o "$T/lstrlib_ms.o"   # the budgeted copy, as on the radio
I="-DFIXTURES=\"$R/tools/lua_host_test/fixtures\" -I $R/tools/lua_host_test/stub -I $R/src/lua -I $L"
c++ -std=gnu++17 -O1 -g -w $I -include "$R/tools/lua_host_test/stub/Arduino.h" -c "$R/src/lua/MSLuaHost.cpp" -o "$T/host.o"
c++ -std=gnu++17 -O1 -w $I -c "$R/src/lua/MSJson.cpp" -o "$T/json.o"
c++ -std=gnu++17 -O1 -g -w $I -include "$R/tools/lua_host_test/stub/Arduino.h" "$R/tools/lua_host_test/test_host.cpp" "$T"/*.o -o "$T/test_host"
c++ -std=gnu++17 -O1 -w $I "$R/tools/lua_host_test/test_json.cpp" "$T/json.o" $(ls "$T"/l*.o) -o "$T/test_json"
"$T/test_json" "$R/catalog/catalog.json"
"$T/test_host" "$R"/apps/*/main.lua | grep -v '^APP\|^stack traceback\|^	'
