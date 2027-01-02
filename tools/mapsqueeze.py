#!/usr/bin/env python3
"""Makes map packs smaller without changing a pixel of a tile, so that every region fits every radio without a card.

    mapsqueeze.py IN_DIR OUT_DIR --limit 4980736 [--jobs 4]

The maps partition is 5,767,168 bytes on the V4, V4-R8 and M9 and 4,980,736 on the T-Deck (2.5.0 and newer), so the T-Deck's is the
limit for a pack. The tiles stay raw deflate, as every firmware reads them; only the search for the shortest stream is better than
zlib's (libdeflate 12, about 12 percent), and equal tiles are stored once. A pack still over the limit loses the outermost tiles of
its deepest zoom. Every tile is unpacked again and compared. Needs: pip install deflate"""
import argparse, math, struct, sys, zlib
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path

LIMIT = 0x4C0000


def assemble(hdr, keys, blobs):
    n = len(keys); data_off = 256 + 12 * n
    index, data, at = bytearray(), bytearray(), {}
    for k, b in zip(keys, blobs):
        if b and b in at:
            off = at[b]
        else:
            off = data_off + len(data)
            at[b] = off
            data += b
        index += struct.pack("<III", k, off, len(b))
    h = bytearray(hdr)
    struct.pack_into("<III", h, 12, n, 256, data_off)
    struct.pack_into("<I", h, 60, data_off + len(data))
    return bytes(h) + bytes(index) + bytes(data)


def squeeze(job):
    import deflate
    src, dst, limit = job
    d = Path(src).read_bytes()
    assert d[:4] == b"MSMP"
    n, io = struct.unpack_from("<II", d, 12)
    rows = [struct.unpack_from("<III", d, io + 12 * i) for i in range(n)]
    raw = [zlib.decompress(d[o:o + l], -15) if l else b"" for _, o, l in rows]
    keys = [k for k, _, _ in rows]
    blobs = []
    for (_, o, l), r in zip(rows, raw):
        c = bytes(deflate.deflate_compress(r, 12)) if l else b""
        blobs.append(c if len(c) < l else d[o:o + l])
    out = assemble(d[:256], keys, blobs)
    cut = 0
    if len(out) > limit - 4096:   # a little over: the outermost tiles of the deepest zoom go; the zoom above still covers them
        lat, lon = struct.unpack_from("<ii", d, 24)
        z = d[9]
        cx, cy = ((lon / 1e6 + 180) / 360 * 2 ** z, (1 - math.asinh(math.tan(math.radians(lat / 1e6))) / math.pi) / 2 * 2 ** z)
        far = sorted((i for i in range(n) if keys[i] >> 28 == z and blobs[i]), key=lambda i: -math.hypot((keys[i] >> 14 & 0x3FFF) + .5 - cx, (keys[i] & 0x3FFF) + .5 - cy))
        over, gone = len(out) - (limit - 4096), set()
        for i in far:
            if over <= 0:
                break
            gone.add(i)
            over -= len(blobs[i]) + 12
        cut = len(gone)
        keys, blobs, raw = ([v for i, v in enumerate(a) if i not in gone] for a in (keys, blobs, raw))
        n = len(keys)
        out = assemble(d[:256], keys, blobs)
    for i in range(n):   # as the radio reads it
        k, o, l = struct.unpack_from("<III", out, 256 + 12 * i)
        assert k == keys[i] and (zlib.decompress(out[o:o + l], -15) if l else b"") == raw[i]
    Path(dst).write_bytes(out)
    return Path(src).name, len(d), len(out), cut


def main():
    a = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    a.add_argument("src"); a.add_argument("dst"); a.add_argument("--limit", type=int, default=LIMIT); a.add_argument("--jobs", type=int, default=4)
    a = a.parse_args()
    Path(a.dst).mkdir(parents=True, exist_ok=True)
    jobs = [(str(p), str(Path(a.dst) / p.name), a.limit) for p in sorted(Path(a.src).glob("*.msmp")) if not (Path(a.dst) / p.name).exists()]
    over = 0
    with ProcessPoolExecutor(a.jobs) as ex:
        for nm, was, now, cut in ex.map(squeeze, jobs):
            bad = now > a.limit; over += bad
            print(f"{nm} {was} -> {now} ({100 - 100 * now / was:.1f}% smaller, {cut} tiles of the rim cut){' OVER' if bad else ''}", flush=True)
    sys.exit(f"{over} packs are still over the limit" if over else 0)


if __name__ == "__main__":
    main()
