#!/usr/bin/env bash
# Diff the MeshCore files this firmware depends on between two refs of core/MeshCore.
#   scripts/diff-companion.sh                      # working tree vs the pinned tag: must be empty (core never patched)
#   scripts/diff-companion.sh companion-v1.18.0 companion-v1.19.0    # what changed in a release we may move to
#   scripts/diff-companion.sh --stat OLD NEW       # only the file list
# Exit 0 when there is no difference, 1 when there is (so CI can use the no-argument form as a check).
# For a NEW tag that is not fetched yet: git -C core/MeshCore fetch --tags origin
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
CORE="$ROOT/core/MeshCore"
STAT=""
if [ "${1:-}" = "--stat" ]; then STAT="--stat"; shift; fi

# What MeshSonar uses: the companion example (MyMesh command codes, main.cpp interface wiring, UITask interface, prefs,
# data store), the interfaces we plug into, the identity / signing code, and the two board variants we build.
PATHS=(
  examples/companion_radio
  src/helpers/BaseSerialInterface.h
  src/helpers/MultiSerialInterface.h
  src/helpers/esp32/SerialBLEInterface.cpp src/helpers/esp32/SerialBLEInterface.h
  src/helpers/wifi
  src/helpers/ui/DisplayDriver.h
  src/helpers/SensorManager.h src/helpers/sensors
  src/helpers/BaseChatMesh.cpp src/helpers/BaseChatMesh.h
  src/helpers/ContactInfo.h src/helpers/ChannelDetails.h
  src/helpers/AdvertDataHelpers.h src/helpers/TxtDataHelpers.h
  src/Identity.cpp src/Identity.h src/Mesh.cpp src/Mesh.h src/Packet.h src/MeshCore.h
  lib/ed25519
  variants/heltec_v4 variants/heltec_v4_r8
  boards/heltec_v4.json boards/heltec_v4_r8.json
  # not built, but the T-Deck and the ThinkNode M9 follow them (src/variant): a change there is worth a look
  variants/lilygo_tdeck variants/thinknode_m9 boards/t-deck.json
  build_as_lib.py library.json
)
existing=()
for p in "${PATHS[@]}"; do [ -e "$CORE/$p" ] && existing+=("$p"); done

if [ $# -eq 0 ]; then
  PIN="$(git -C "$CORE" tag --points-at HEAD | grep -E '^companion-v' | head -1)"
  [ -n "$PIN" ] || PIN="$(git -C "$ROOT" ls-tree HEAD core/MeshCore | awk '{print $3}')"
  echo "diff-companion: working tree of core/MeshCore vs $PIN (must be empty)"
  if git -C "$CORE" diff --exit-code $STAT "$PIN" -- "${existing[@]}"; then echo "diff-companion: no differences"; exit 0; fi
  exit 1
fi
OLD="$1"; NEW="${2:-HEAD}"
git -C "$CORE" rev-parse -q --verify "$OLD^{commit}" >/dev/null || { echo "unknown ref $OLD (git -C core/MeshCore fetch --tags origin)" >&2; exit 2; }
git -C "$CORE" rev-parse -q --verify "$NEW^{commit}" >/dev/null || { echo "unknown ref $NEW (git -C core/MeshCore fetch --tags origin)" >&2; exit 2; }
echo "diff-companion: $OLD .. $NEW"
if git -C "$CORE" diff --exit-code $STAT "$OLD" "$NEW" -- "${existing[@]}"; then echo "diff-companion: no differences"; exit 0; fi
exit 1
