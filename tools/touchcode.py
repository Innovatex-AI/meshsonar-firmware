#!/usr/bin/env python3
"""Reads the square code on the last page of the V4-R8's touch test (src/ui/MSTapTest.h, src/board/MSTouchSense.h).

touchcode.py PHOTO      prints the presses, the sensors and the touch controller's settings (needs: pip install zxing-cpp pillow)
touchcode.py CODE.bin   the same from the bytes of the code; --json for a machine
"""
import json
import sys


def crc(d):
    c = 0xFFFF
    for v in d:
        c ^= v << 8
        for _ in range(8):
            c = (c << 1 ^ 0x1021 if c & 0x8000 else c << 1) & 0xFFFF
    return c


def target(i, rot):
    w, h = (240, 320) if rot & 1 else (320, 240)
    if i >= 15:
        return (w // 4 if i == 18 else w * 3 // 4), (9 if i == 15 else 42 if i == 16 else h - 10)
    k = (7, 0, 1, 2, 3, 4, 5, 6, 8, 9, 10, 11, 12, 13, 14)[i]
    return (12, w // 2, w - 13)[k % 3], (9, 42, h // 2, h - 43, h - 10)[k // 3]


def read(d):
    if d[:3] != b"MT\x01" or crc(d):
        raise ValueError("not a whole touch test code")
    n, rot, settings = d[7], d[6], d[10:214]
    out = {"firmware": "%d.%d.%d" % tuple(d[3:6]), "rotation": rot, "chip_version": "%04x" % (d[8] | d[9] << 8),
           "panel": "%d.%d" % (settings[0], settings[1]), "settings_version": settings[3] >> 2, "settings": settings.hex(), "presses": []}
    for i in range(n):
        v = int.from_bytes(d[214 + 23 * i:237 + 23 * i], "big")
        take = lambda at, k: v >> (184 - at - k) & ((1 << k) - 1)
        s = [take(40 + 12 * k, 12) for k in range(12)]
        out["presses"].append({"target": target(i, rot), "landed": (take(0, 9), take(9, 9)), "panel": (take(18, 9), take(27, 9)),
                               "read": bool(take(36, 1)), "sensors": [(x - 4096 if x > 2047 else x) * 4 for x in s]})
    return out


def main():
    path = [a for a in sys.argv[1:] if a != "--json"][0]
    data = open(path, "rb").read()
    if data[:2] != b"MT":
        import zxingcpp
        from PIL import Image
        im = Image.open(path).convert("L")
        found = [r.bytes for s in (1, 2, 3) for r in zxingcpp.read_barcodes(im.resize((im.width * s, im.height * s)))]
        data = next((b for b in found if b[:2] == b"MT"), None)
        if data is None:
            sys.exit("no touch test code found in this picture")
    r = read(bytes(data))
    if "--json" in sys.argv:
        print(json.dumps(r))
        return
    print("firmware %(firmware)s, rotation %(rotation)s, chip %(chip_version)s, panel %(panel)s, settings version %(settings_version)s" % r)
    print("settings", r["settings"])
    for p in r["presses"]:
        print("cross %3d,%3d landed %3d,%3d panel %3d,%3d %s" % (*p["target"], *p["landed"], *p["panel"], " ".join("%5d" % s for s in p["sensors"]) if p["read"] else "not read"))


if __name__ == "__main__":
    main()
