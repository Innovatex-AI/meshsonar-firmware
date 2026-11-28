# MeshSonar firmware: brief for parallel feature agents (Nov 27 2026)

RULE ZERO (Andy): do not stop at a report. Every feature you own is built completely, compiled and checked. Nothing
half-built, no "left for later". If something truly cannot work on this hardware, say exactly why in your report
and in docs/FEATURES.md, and build the nearest thing that does work.

## What this is
MeshSonar touch firmware for the Heltec V4 + Expansion Kit (touch): closed MeshSonar UI on UNMODIFIED official
MeshCore companion-v1.18.0 (git submodule `core/MeshCore`, MIT). Plan: Claude outputs/INX-AI-01/2026-11-27_INX-AI-01_meshsonar-firmware-plan.md
(in `~/Library/CloudStorage/OneDrive-InnovateXITServices/InnoKnowledge - Documents/`). Build notes: same folder,
`2026-11-27_INX-AI-01_meshsonar-firmware-build-0.1.0/BUILD-NOTE.md`.

## Hard rules
1. Never edit anything under `core/MeshCore` (no patches). Talk to MeshCore through `MSCmd` (companion command frames,
   see `src/ui/MSCmd.*` and `core/MeshCore/examples/companion_radio/MyMesh.cpp` for codes), the `UITask` listener
   hooks, `the_mesh` public methods, or `T->prefs()` / `T->sensors()` / `T->board()`.
2. Clean room: no wadamesh code or assets. Libraries must be MIT/BSD/Apache/zlib-style, never GPL/LGPL. Record every new
   library or data set (name, version, licence, URL) in `THIRD_PARTY_NOTICES.md` (create the section if missing).
3. Memory is tight: internal RAM is ~10 KB free with Wi-Fi + TLS + Bluetooth running. Put every buffer/table > 256 B in
   PSRAM (`heap_caps_malloc(..., MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)`); no big stack arrays in tasks; no new FreeRTOS
   task with a stack > 4 KB unless it is created only while needed. PSRAM free is ~150-220 KB: be frugal there too.
4. You do NOT have the radio. Never open /dev/cu.* or flash. The integrator flashes and tests on the device. Make your
   feature testable from the serial console: add console commands in `src/ui/MSConsole.cpp` where useful, and give the
   exact test steps in your report.
5. Work only in your own git worktree and branch (given in your prompt). Commit there (author "Andy Lamb", message ends
   with `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>`). Never touch the main checkout
   `~/MeshSonar/meshsonar-firmware` or other worktrees. The remote is GitHub `Innovatex-AI/meshsonar-firmware` (private); push only your own branch.
6. Keep shared-file edits small (merge conflicts): own your new files; in shared files (MSUI.cpp, MSUIPriv.h, MSUI.h,
   MSConsole.cpp, platformio.ini) add only the hooks you need. Page slots, tiles and placeholder files already exist for
   every feature (see `src/ui/MSUI.h` Page enum: P_SPECTRUM, P_PROBE, P_NOTIFY, P_APPS, P_APP, P_UPDATE, P_WEBCON,
   P_LINK); replace the placeholder file you own entirely.
7. UI style: use the helpers in `src/ui/MSUIPriv.h` (box, card, label, button, header, scroll_list, list_row, toast,
   promptText, askYesNo) and the palette there. Pages must work in landscape 320x240 AND portrait 240x320 (SW/SH),
   be finger-sized (>= 30 px targets), and use plain English labels.
8. Build: `cd <your worktree> && ~/.venvs/inx/bin/pio run -e meshsonar_heltec_v4_touch` must end in SUCCESS before you
   report. Report flash/RAM numbers from the build.

## Code map
- `src/ui/MSUI.cpp` core: chrome, compose keyboard (`promptText`), home, map, more, info, wifi, sonar pages, rotation,
  calibration, toast, `onIncoming`, button, screenshot, yes/no dialog.
- `src/ui/MSUIChat.cpp` chats/thread/new chat; `MSUINodes.cpp` nodes/contact/discover; `MSUITools.cpp` tools hub,
  RF monitor, radio; `MSUISettings.cpp` settings, GPS, sensors, terminal, lock, mute.
- `src/ui/UITask.*` message store, conversations, unread, sends, trace, discovery, raw RX hook.
- `src/ui/MSCmd.*` local companion client. `src/ui/MSConsole.cpp` serial console. `src/ui/MSMapPack.*` offline tiles.
- `src/net/MSWifi.*` Wi-Fi + NTP; `MSWeb.cpp` web page (WebServer, port 80, own task); `MSOta.*` update hook;
  `MSUplink.*` MeshSonar MQTT uplink, RF ring, log, backlog.
- `tools/devconsole.py` (integrator only), `tools/mappack.py`.

## Worktree setup (already done for you)
Your worktree has the submodule initialised. If `core/MeshCore` is empty run
`git submodule update --init --reference ~/MeshSonar/meshsonar-firmware/core/MeshCore`.
