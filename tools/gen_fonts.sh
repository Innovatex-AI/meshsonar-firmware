#!/usr/bin/env bash
# Regenerates the touch UI fonts in src/fonts (same file and C symbol names as before):
#   text  Montserrat Medium (12/14 px) and SemiBold (16/20 px; 44 px clock digits in ms_font_52c), SIL OFL 1.1, v7.222
#   icons Lucide 1.52.0 (lucide-static), ISC (+ MIT for icons taken from Feather)
# The text fonts carry Lucide line icons on LVGL's LV_SYMBOL_* codepoints (the wadamesh method), so the
# symbols drawn in our labels match the icon fonts; ms_icons_14/22 carry Lucide on the Tabler codepoints that
# src/ui/MSIcons.h already uses, so no call site changes.
#
# usage: tools/gen_fonts.sh [font source dir]
#   The source dir (default: a new temp dir) gets the downloaded fonts; each file is SHA-256 checked.
#   Needs node/npx (lv_font_conv 1.5.3), curl, tar, python3.
set -euo pipefail

repo=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
out=${MS_FONTS_OUT:-$repo/src/fonts}
src=${1:-$(mktemp -d "${TMPDIR:-/tmp}/ms-fontsrc.XXXXXX")}
mkdir -p "$src"
src=$(cd "$src" && pwd)
work=$(mktemp -d "${TMPDIR:-/tmp}/ms-fonts.XXXXXX")
trap 'rm -rf "$work"' EXIT

sha() { if command -v shasum >/dev/null; then shasum -a 256 "$1" | awk '{print $1}'; else sha256sum "$1" | awk '{print $1}'; fi; }
fetch() {  # url file sha256
  [[ -f "$src/$2" ]] || curl -fsSL --retry 3 "$1" -o "$src/$2"
  [[ $(sha "$src/$2") == "$3" ]] || { echo "SHA-256 mismatch: $src/$2" >&2; exit 1; }
}
mont=https://raw.githubusercontent.com/JulietaUla/Montserrat/v7.222/fonts/ttf
fetch "$mont/Montserrat-Medium.ttf"   Montserrat-Medium.ttf   7ce96811837174f00c087b73332aed3f04a19069248ab46213d9ea05ff879cbc
fetch "$mont/Montserrat-SemiBold.ttf" Montserrat-SemiBold.ttf 49fbfce003ad1692d7c9a6502791577088c12c50088d4caa27dbbfe540ad9d13
fetch https://registry.npmjs.org/lucide-static/-/lucide-static-1.52.0.tgz lucide-static-1.52.0.tgz \
  4d2aa079171e4eba4c704844b8b0c9edb6e4cfb2fb8bd86f7b14353994f04a87
tar -xzf "$src/lucide-static-1.52.0.tgz" -C "$work" package/font/lucide.ttf package/font/codepoints.json
lucide="$work/package/font/lucide.ttf"; cps="$work/package/font/codepoints.json"
[[ $(sha "$lucide") == 124ecc64b91a158fc519eefdaaead89a2d9e2c39b6f9c8429c5584c93a0be451 ]] || { echo "lucide.ttf mismatch" >&2; exit 1; }

conv=(npx --yes lv_font_conv@1.5.3)
TEXT=0x20-0x7E,0xB0,0xB7,0x2013,0x2014,0x2026   # the glyph set the Barlow files had
TEXT_SYM=$TEXT,0x2022                            # + LV_SYMBOL_BULLET

cat > "$work/lucide.py" <<'PY'
import json, re, sys
# LVGL 9.2 LV_SYMBOL_* codepoint -> Lucide icon. Not mapped, so not drawn: 0xF7C2 SD_CARD (Lucide has no SD card).
LV = {0xF001:"music",0xF008:"video",0xF00B:"list",0xF00C:"check",0xF00D:"x",0xF011:"power",0xF013:"settings",
  0xF015:"house",0xF019:"download",0xF01C:"hard-drive",0xF021:"refresh-cw",0xF026:"volume-x",0xF027:"volume-1",
  0xF028:"volume-2",0xF03E:"image",0xF043:"droplet",0xF048:"skip-back",0xF04B:"play",0xF04C:"pause",0xF04D:"square",
  0xF051:"skip-forward",0xF052:"eject",0xF053:"chevron-left",0xF054:"chevron-right",0xF067:"plus",0xF068:"minus",
  0xF06E:"eye",0xF070:"eye-off",0xF071:"triangle-alert",0xF074:"shuffle",0xF077:"chevron-up",0xF078:"chevron-down",
  0xF079:"repeat",0xF07B:"folder",0xF093:"upload",0xF095:"phone",0xF0C4:"scissors",0xF0C5:"copy",0xF0C7:"save",
  0xF0C9:"menu",0xF0E0:"mail",0xF0E7:"zap",0xF0EA:"clipboard",0xF0F3:"bell",0xF11C:"keyboard",0xF124:"navigation",
  0xF158:"file",0xF1EB:"wifi",0xF240:"battery-full",0xF241:"battery-medium",0xF242:"battery-medium",
  0xF243:"battery-low",0xF244:"battery",0xF287:"usb",0xF293:"bluetooth",0xF2ED:"trash-2",0xF304:"pencil",
  0xF55A:"delete",0xF8A2:"corner-down-left"}
# Tabler codepoint used in src/ui/MSIcons.h (tabler name) -> Lucide icon
MSI = {0xEAED:"message-circle",0xEBF2:"users",0xEAE7:"map",0xF017:"radar",0xEF40:"list",0xEB17:"route",
  0xEF2D:"radio-receiver",0xEA59:"chart-column",0xEAE8:"map-pin",0xEB38:"thermometer",0xEA75:"cloud-upload",
  0xEB52:"wifi",0xEA96:"download",0xEB20:"settings",0xED61:"megaphone",0xF1E9:"radio",0xEB0D:"power",
  0xEA37:"bluetooth",0xEB30:"sun",0xEAC5:"info",0xEB16:"rotate-cw",0xEE94:"pointer",0xEAC1:"house",0xEBBB:"car",
  0xEBCA:"wrench",0xF094:"antenna",0xED23:"activity",0xEF8B:"globe",0xEAE2:"lock",0xEA35:"bell",0xEF8E:"cpu",
  0xEA70:"clock",0xEB4D:"user",0xF4BE:"radio-tower",0xEBAA:"check-check",0xEA5E:"check",0xEB13:"refresh-cw",
  0xEB1E:"send",0xED7A:"satellite",0xEA95:"ellipsis",0xEA5C:"chart-line",0xEB2E:"star",0xEA06:"triangle-alert",
  0xEA32:"battery-full",0xED45:"pause",0xED46:"play"}
SET22 = [0xEAED,0xEBF2,0xEAE7,0xF017,0xEF40,0xEB17,0xEF2D,0xEA59,0xEAE8,0xEB38,0xEA75,0xEB52,0xEA96,0xEB20,0xED61,
  0xF1E9,0xEB0D,0xEA37,0xEB30,0xEAC5,0xEB16,0xEE94,0xEAC1,0xEBBB,0xEBCA,0xF094,0xED23,0xEF8B,0xEAE2,0xEA35,0xEF8E,
  0xEA70,0xEB4D,0xF4BE,0xEBAA,0xEA5E,0xEB13,0xEB1E,0xED7A,0xEA95,0xEA5C,0xEB2E,0xEA06,0xEA32]
SETS = {"lv": LV, "icons22": {k: MSI[k] for k in SET22}, "icons14": MSI}

def entries(src):
  s = src.index("glyph_dsc[] = {"); e = src.index("};", s)
  return s, e, list(re.finditer(r"\{\.bitmap_index = [^}]*\}", src[s:e]))

cmd = sys.argv[1]
if cmd == "ranges":                     # ranges <codepoints.json> <set>
  cp = json.load(open(sys.argv[2]))
  for t, n in sorted(SETS[sys.argv[3]].items()):
    print("-r"); print(f"0x{cp[n]:X}=>0x{t:X}")
elif cmd == "count":
  print(len(SETS[sys.argv[2]]))
elif cmd == "metrics":                  # metrics <text-only.c>: line_height base_line cap_height(H)
  src = open(sys.argv[2]).read()
  lh = re.search(r"\.line_height = (\d+),", src).group(1); bl = re.search(r"\.base_line = (-?\d+),", src).group(1)
  m = re.search(r"\.range_start = 32, \.range_length = (\d+), \.glyph_id_start = (\d+)", src)
  _, _, ents = entries(src)
  print(lh, bl, re.search(r"\.box_h = (\d+)", ents[int(m.group(2)) + ord("H") - 32].group(0)).group(1))
elif cmd == "patch":                    # patch <font.c> <icons> <line_height> <base_line> <cap>
  path, n, lh, bl, cap = sys.argv[2], *map(int, sys.argv[3:7])
  src = open(path).read(); s, e, ents = entries(src); body = src[s:e]; out, last = [], 0
  for m in ents[len(ents) - n:]:        # icons are the highest codepoints = the last glyph ids
    g = m.group(0); bh = int(re.search(r"\.box_h = (\d+)", g).group(1))
    out += [body[last:m.start()], re.sub(r"\.ofs_y = -?\d+", f".ofs_y = {(cap - bh) // 2}", g)]; last = m.end()
  out.append(body[last:]); src = src[:s] + "".join(out) + src[e:]
  src = re.sub(r"\.line_height = \d+,", f".line_height = {lh},", src, count=1)
  src = re.sub(r"\.base_line = -?\d+,", f".base_line = {bl},", src, count=1)
  open(path, "w").write(src)
PY
py() { python3 "$work/lucide.py" "$@"; }

finish() {  # raw.c name writable?  -> src/fonts/name.c
  local raw=$1 name=$2 writable=${3:-0}
  # Opts line: show the font file names, not this machine's paths
  perl -pi -e "s#\Q$src/\E##g; s#\Q$work/package/font/\E##g; s#\Q$work/\E#src/fonts/#g" "$raw"
  if [[ $writable == 1 ]]; then
    NAME=$name perl -0pi -e 's/#if LVGL_VERSION_MAJOR >= 8\nconst lv_font_t (\w+) = \{\n#else\nlv_font_t \1 = \{\n#endif\n/\/* MeshSonar: writable (not const) so Settings > Font size can swap in the Large glyph set at run time\n * (MSUISettings.cpp fonts_apply copies $ENV{NAME}_l over it); the glyph data stays in flash. *\/\nlv_font_t \1 = {\n/' "$raw"
    grep -q "^lv_font_t $name = {" "$raw" || { echo "writable patch failed: $name" >&2; exit 1; }
  fi
  cp "$raw" "$out/$name.c"
}

text_font() {  # name size ttf fallback writable
  local name=$1 size=$2 ttf=$src/$3 fb=$4 wr=${5:-0} metrics n
  local -a icons=()
  "${conv[@]}" --no-compress --bpp 4 --size "$size" --font "$ttf" -r "$TEXT_SYM" --format lvgl \
    --lv-include lvgl.h -o "$work/${name}_text.c" --lv-font-name "$name" >/dev/null
  metrics=$(py metrics "$work/${name}_text.c")
  while IFS= read -r a; do icons+=("$a"); done < <(py ranges "$cps" lv)
  n=$(py count lv)
  "${conv[@]}" --no-compress --bpp 4 --size "$size" --font "$ttf" -r "$TEXT_SYM" --font "$lucide" "${icons[@]}" \
    --format lvgl --lv-include lvgl.h --lv-fallback "$fb" -o "$work/$name.c" --lv-font-name "$name" >/dev/null
  # shellcheck disable=SC2086
  py patch "$work/$name.c" "$n" $metrics   # icons centred on the capitals; line metrics of the text alone
  finish "$work/$name.c" "$name" "$wr"
}

twin() {  # name alias: a const font object over name's letters
  NAME=$1 ALIAS=$2 python3 - "$out/$1.c" <<'PY'
import os, re, sys
p, name, alias = sys.argv[1], os.environ["NAME"], os.environ["ALIAS"]
s = open(p).read()
body = re.search(r"^lv_font_t " + name + r" = \{\n(?:#endif\n)?(.*?^\};)", s, re.S | re.M).group(1)
note = f"/* The Large text set (Settings > Text size) needs the same letters: {alias} shares them (tools/gen_fonts.sh, twin) */"
pub = f"{note}\n#if LVGL_VERSION_MAJOR >= 8\nconst lv_font_t {alias} = {{\n#else\nlv_font_t {alias} = {{\n#endif\n{body}"
k = s.rindex("#endif /*#if MS_FONT")
open(p, "w").write(s[:k].rstrip() + "\n\n" + pub + "\n\n\n" + s[k:])
PY
}

icon_font() {  # name size set
  local name=$1 size=$2 set=$3; local -a icons=()
  while IFS= read -r a; do icons+=("$a"); done < <(py ranges "$cps" "$set")
  "${conv[@]}" --no-compress --bpp 4 --size "$size" --font "$lucide" "${icons[@]}" --format lvgl \
    --lv-include lvgl.h -o "$work/$name.c" --lv-font-name "$name" >/dev/null
  finish "$work/$name.c" "$name"
}

# scale 12 / 14 / 16 / 20; the _l (Large text) set is one step up
text_font ms_font_11    12 Montserrat-Medium.ttf   ms_latin_12 1
text_font ms_font_13    14 Montserrat-Medium.ttf   ms_latin_14 1
text_font ms_font_13_l  16 Montserrat-Medium.ttf   ms_latin_16
text_font ms_font_15b   16 Montserrat-SemiBold.ttf ms_latin_16b 1
text_font ms_font_22c   20 Montserrat-SemiBold.ttf ms_latin_20
# the same size and face twice: a second font object in the same file, one copy of the letters in flash (2.4.19)
twin ms_font_13  ms_font_11_l
twin ms_font_22c ms_font_15b_l
# Letters beyond ASCII (accents, curly quotes, currency, arrows, signs), 2 bpp, behind the text fonts at the same sizes
MORE=0xA1-0x17F,0x192,0x218-0x21B,0x2010-0x2015,0x2018-0x201E,0x2020-0x2021,0x2030,0x2032-0x2033,0x2039-0x203A,0x20AC,0x2116,0x2122,0x2190-0x2193,0x2212,0x221E,0x2248,0x2260,0x2264-0x2265
for f in "12 Medium" "14 Medium" "16 Medium" "16 SemiBold" "20 SemiBold"; do
  set -- $f; name=ms_latin_$1; [[ $1$2 == 16SemiBold ]] && name=ms_latin_16b
  "${conv[@]}" --no-compress --bpp 2 --size "$1" --font "$src/Montserrat-$2.ttf" -r "$MORE" --format lvgl \
    --lv-include lvgl.h --lv-fallback ms_emoji -o "$work/$name.c" --lv-font-name "$name" >/dev/null
  finish "$work/$name.c" "$name"
done
# every emoji of Noto Emoji (one colour), one size for all text; what only changes the emoji before it has no picture
# (src/ui/MSEmoji.cpp)
emoji="$repo/assets/fonts/NotoEmoji-wght.ttf"
"${conv[@]}" --no-compress --bpp 2 --size 15 --font "$emoji" -r "$(cat "$repo/tools/emoji-codepoints.txt")" --format lvgl \
  --lv-include lvgl.h -o "$work/ms_emoji_set.c" --lv-font-name ms_emoji_set >/dev/null
perl -pi -e "s#\Q$repo/\E##g" "$work/ms_emoji_set.c"
finish "$work/ms_emoji_set.c" ms_emoji_set
# big clock: digits and colon only, as before; 44 px keeps "00:00" about as wide as the old 52 px condensed face
"${conv[@]}" --no-compress --bpp 4 --size 44 --font "$src/Montserrat-SemiBold.ttf" -r 0x20,0x30-0x3A --format lvgl \
  --lv-include lvgl.h -o "$work/ms_font_52c.c" --lv-font-name ms_font_52c >/dev/null
finish "$work/ms_font_52c.c" ms_font_52c
# the lock screen's clock, held sideways
"${conv[@]}" --no-compress --bpp 4 --size 64 --font "$src/Montserrat-SemiBold.ttf" -r 0x2D,0x30-0x3A --format lvgl \
  --lv-include lvgl.h -o "$work/ms_font_64c.c" --lv-font-name ms_font_64c >/dev/null
finish "$work/ms_font_64c.c" ms_font_64c
icon_font ms_icons_14 14 icons14
icon_font ms_icons_22 22 icons22
# Map names (Map look, Dec 11 2026; the website's Style tab and the apps): IBM Plex Sans SemiBold and Plex Mono Medium (OFL,
# src/fonts/IBMPlex-OFL.txt), the same files the app bundles (meshsonar repo assets/fonts). Set PLEX_DIR to that folder.
if [[ -n ${PLEX_DIR:-} ]]; then
  [[ $(sha "$PLEX_DIR/IBMPlexSans-SemiBold.ttf") == c51119b25f4a296da2b66edf3201b9aa1735091ed7efc1fca0313346f3851a4d ]] || { echo "Plex Sans mismatch" >&2; exit 1; }
  [[ $(sha "$PLEX_DIR/IBMPlexMono-Medium.ttf") == 98fbd727aae340b236955879dabed4d991aac9e8e90b3b2a67ce4a59221cc97c ]] || { echo "Plex Mono mismatch" >&2; exit 1; }
  for size in 11 13 15; do
    for face in "sans IBMPlexSans-SemiBold" "mono IBMPlexMono-Medium"; do
      set -- $face
      "${conv[@]}" --no-compress --bpp 4 --size "$size" --font "$PLEX_DIR/$2.ttf" -r "$TEXT,0x2212" --format lvgl \
        --lv-include lvgl.h -o "$work/ms_plex_$1_$size.c" --lv-font-name "ms_plex_$1_$size" >/dev/null
      perl -pi -e "s#\Q$PLEX_DIR/\E##g; s#\Q$work/\E##g" "$work/ms_plex_$1_$size.c"
      cp "$work/ms_plex_$1_$size.c" "$out/"
    done
  done
fi
echo "fonts written to $out (sources in $src)"
