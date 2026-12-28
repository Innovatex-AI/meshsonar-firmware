#!/usr/bin/env python3
"""Reads the two square codes at the end of the V4-R8's touch test (src/ui/MSTapTest.h, src/board/MSTouchSense.h).

touchcode.py PHOTO [PHOTO]   prints the presses, the sensors and the touch controller's settings (needs: pip install zxing-cpp pillow)
                             With one of the two pages it prints what that page holds. --json for a machine.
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


WHOLE, HALF = 653, 327


def join(parts):
    """The bytes of the test from its pages {1: bytes, 2: bytes}, and which of them are known."""
    d, have = bytearray(WHOLE), bytearray(WHOLE)
    for page, at in ((1, 0), (2, HALF)):
        if page in parts:
            d[at:at + len(parts[page])] = parts[page]
            have[at:at + len(parts[page])] = b"\1" * len(parts[page])
    if len(d) != WHOLE or all(have) and (d[:3] != b"MT\x01" or crc(d)):
        raise ValueError("these two pages are not from the same touch test")
    return bytes(d), have


def read(d, have):
    n, rot, settings = d[7] or 19, d[6] if have[0] else 3, d[10:214]   # page 2 alone: taken as upright
    out = {"firmware": "%d.%d.%d" % tuple(d[3:6]), "rotation": rot, "chip_version": "%04x" % (d[8] | d[9] << 8),
           "panel": "%d.%d" % (settings[0], settings[1]), "settings_version": settings[3] >> 2, "settings": settings.hex(), "presses": []}
    for i in range(n):
        if not all(have[214 + 23 * i:237 + 23 * i]):
            continue
        v = int.from_bytes(d[214 + 23 * i:237 + 23 * i], "big")
        take = lambda at, k: v >> (184 - at - k) & ((1 << k) - 1)
        s = [take(40 + 12 * k, 12) for k in range(12)]
        out["presses"].append({"target": target(i, rot), "landed": (take(0, 9), take(9, 9)), "panel": (take(18, 9), take(27, 9)),
                               "read": bool(take(36, 1)), "sensors": [(x - 4096 if x > 2047 else x) * 4 for x in s]})
    return out


def main():
    import zxingcpp
    from PIL import Image, ImageFilter
    parts = {}
    for path in [a for a in sys.argv[1:] if a != "--json"]:
        im = Image.open(path).convert("L")
        for s in (1, 2, 0.5, 0.7, 1.5, 3):
            big = im.resize((int(im.width * s), int(im.height * s)))
            found = [bytes(r.bytes) for v in (big, big.filter(ImageFilter.GaussianBlur(1))) for r in zxingcpp.read_barcodes(v)]
            found = [b for b in found if b[:2] == b"MT" and b[2] in (0x21, 0x22)]
            if found:
                parts[found[0][2] & 3] = found[0][3:]
                break
        else:
            print("no touch test code found in", path, file=sys.stderr)
    if not parts:
        sys.exit(1)
    if len(parts) == 1:
        print("only page %d of 2" % min(parts), file=sys.stderr)
    r = read(*join(parts))
    if "--json" in sys.argv:
        print(json.dumps(r))
        return
    print("firmware %(firmware)s, rotation %(rotation)s, chip %(chip_version)s, panel %(panel)s, settings version %(settings_version)s" % r)
    print("settings", r["settings"])
    for p in r["presses"]:
        print("cross %3d,%3d landed %3d,%3d panel %3d,%3d %s" % (*p["target"], *p["landed"], *p["panel"], " ".join("%5d" % s for s in p["sensors"]) if p["read"] else "not read"))


if __name__ == "__main__":
    main()
