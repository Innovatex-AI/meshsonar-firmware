#!/usr/bin/env bash
# Licence hygiene for OUR code (src/, include/, lib/ if present, assets/, tools/, test/, scripts/):
#   - no GPL or LGPL licence text or SPDX tag (libraries we add must be MIT/BSD/Apache/zlib/OFL style)
#   - no wadamesh code, names or strings (clean-room rule)
#   - every font file in assets/fonts has its licence file next to it
#   - THIRD_PARTY_NOTICES.md exists and lists LVGL, LovyanGFX, MeshCore
# Third-party code that is downloaded at build time (.pio/) and the MeshCore submodule are not scanned here; their licences
# are recorded in THIRD_PARTY_NOTICES.md.
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
status=0
dirs=()
for d in src include lib assets tools test; do [ -d "$d" ] && dirs+=("$d"); done

gpl_pattern='GNU (Lesser |Library )?General Public License|SPDX-License-Identifier:[^\n]*\bL?GPL|\bLGPL-?[23]|\bGPL-?[23](\.0)?\b|GPLv[23]|www\.gnu\.org/licenses'
hits="$(grep -rInE "$gpl_pattern" "${dirs[@]}" --exclude-dir=.pio 2>/dev/null || true)"
if [ -n "$hits" ]; then echo "check-licences: GPL/LGPL text found in our code:"; echo "$hits" | head -40; status=1; fi

wada="$(grep -rIni "wadamesh\|wada-mesh\|wada_mesh" "${dirs[@]}" scripts .github 2>/dev/null | grep -v "^scripts/check-licences.sh:" || true)"
if [ -n "$wada" ]; then echo "check-licences: wadamesh strings found:"; echo "$wada" | head -40; status=1; fi
# file names too
wfiles="$(find "${dirs[@]}" -iname '*wada*' 2>/dev/null || true)"
if [ -n "$wfiles" ]; then echo "check-licences: wadamesh file names: $wfiles"; status=1; fi

if [ -d assets/fonts ]; then
  for f in assets/fonts/*.ttf assets/fonts/*.otf; do
    [ -e "$f" ] || continue
    fam="$(basename "$f" | sed -E 's/(SemiCondensed)?-.*//; s/\..*//')"
    ls assets/fonts | grep -qiE "^${fam}.*(OFL|LICEN[CS]E)" || { echo "check-licences: no licence file for font $f"; status=1; }
  done
fi

if [ -f THIRD_PARTY_NOTICES.md ]; then
  for c in "LVGL" "LovyanGFX" "MeshCore" "Barlow"; do grep -q "$c" THIRD_PARTY_NOTICES.md || { echo "check-licences: THIRD_PARTY_NOTICES.md does not mention $c"; status=1; }; done
else
  echo "check-licences: THIRD_PARTY_NOTICES.md missing"; status=1
fi

[ $status -eq 0 ] && echo "check-licences: OK (${dirs[*]} scanned: no GPL/LGPL text, no wadamesh strings, fonts licensed, notices present)"
exit $status
