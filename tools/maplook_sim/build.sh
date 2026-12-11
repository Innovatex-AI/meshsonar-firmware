#!/usr/bin/env bash
# Renders the map look (src/ui/MSMapLook.cpp, unchanged) with LVGL 9.2.2 on a computer, so icon and name changes can be checked
# without a radio: every set at S/M/L/XL and nine name looks on a fake 320 x 240 map, drawn in 40-line strips like the radio.
#   tools/maplook_sim/build.sh OUTDIR        (needs git, gcc, g++, python3 with Pillow)
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd); fw=$(cd "$here/../.." && pwd); out=${1:-/tmp/maplook}
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
git clone -q --depth 1 --branch v9.2.2 https://github.com/lvgl/lvgl.git "$work/lvgl"
mkdir -p "$work/src" "$work/obj" "$out"
sed -e 's/#define LV_USE_STDLIB_MALLOC .*/#define LV_USE_STDLIB_MALLOC LV_STDLIB_BUILTIN\n#define LV_MEM_SIZE (8*1024*1024)/' \
    -e 's/#define LV_COLOR_DEPTH 16/#define LV_COLOR_DEPTH 32/' -e '/LV_USE_QRCODE/d' "$fw/include/lv_conf.h" > "$work/lv_conf.h"
cp "$fw"/src/ui/MSMapLook.* "$fw/src/ui/MSThemePal.h" "$work/src/"
inc=(-I"$here/stub" -I"$work/lvgl" -I"$work" -I"$work/src" -DLV_CONF_INCLUDE_SIMPLE -DLV_LVGL_H_INCLUDE_SIMPLE)
n=0; while IFS= read -r f; do gcc -O1 -c "${inc[@]}" "$f" -o "$work/obj/$((n++)).o"; done < <(find "$work/lvgl/src" -name '*.c')
for f in "$fw"/src/fonts/ms_plex_*.c "$fw"/src/fonts/ms_font_{11,13,15b}.c; do gcc -O1 -c "${inc[@]}" "$f" -o "$work/obj/font_$(basename "$f" .c).o"; done
g++ -O1 -std=gnu++17 "${inc[@]}" "$here/main.cpp" "$work/src/MSMapLook.cpp" "$work"/obj/*.o -lm -o "$work/sim"
(cd "$work" && mkdir -p out && ./sim)
python3 -c "
import glob, os, sys
from PIL import Image
for f in glob.glob('$work/out/*.ppm'):
    im = Image.open(f); im.resize((im.width * 2, im.height * 2), Image.NEAREST).save(os.path.join('$out', os.path.basename(f)[:-4] + '.png'))"
echo "renders in $out"
