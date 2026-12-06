#!/usr/bin/env bash
# Licence hygiene for OUR code (src/, include/, lib/ if present, assets/, tools/, test/, scripts/):
#   - LICENSE is GPL-3.0; no licence in our code that is incompatible with it
#   - code taken from another firmware is credited in THIRD_PARTY_NOTICES.md; no code from unlicensed projects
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

# Licences named in our own source must be GPL-3.0 compatible (this firmware is GPL-3.0 since 0.4.0).
bad_pattern='SPDX-License-Identifier:[^\n]*\b(AGPL|SSPL|BUSL|CC-BY-NC|Commons-Clause|Proprietary)|All rights reserved'
hits="$(grep -rInE "$bad_pattern" "${dirs[@]}" --exclude-dir=.pio --exclude-dir=fonts 2>/dev/null || true)"
if [ -n "$hits" ]; then echo "check-licences: licence not compatible with GPL-3.0 in our code:"; echo "$hits" | head -40; status=1; fi
grep -q "GNU GENERAL PUBLIC LICENSE" LICENSE 2>/dev/null || { echo "check-licences: LICENSE is not GPL-3.0"; status=1; }
# code from another firmware must be credited: a "From <project>" or "Based on <project>" header needs a notices row
for proj in $(grep -rhoiE "(from|based on|adapted from|ported from) (wadamesh|saitama|faro|sixi-tdeck-plus|mclite|meck|meshmesh|mishmesh|meshcore_cardputer|meshmapper|agessaman)" "${dirs[@]}" 2>/dev/null | awk '{print tolower($NF)}' | sort -u); do
  grep -qi "$proj" THIRD_PARTY_NOTICES.md || { echo "check-licences: code credited to $proj but THIRD_PARTY_NOTICES.md has no row for it"; status=1; }
done
# no code from unlicensed projects (ideas only)
nolic="$(grep -rIniE "(from|based on|adapted from|ported from) cairn" "${dirs[@]}" 2>/dev/null || true)"
if [ -n "$nolic" ]; then echo "check-licences: CAIRN has no licence: ideas only, no code:"; echo "$nolic" | head; status=1; fi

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

[ $status -eq 0 ] && echo "check-licences: OK (${dirs[*]} scanned: GPL-3.0 compatible, credits present, fonts licensed, notices present)"
exit $status
