#!/usr/bin/env python3
"""Build src/ui/MSPlacesData.h: a compact list of US and Canadian places for the Home page's "near <city>, <state>".

Source: GeoNames cities15000 (every place with 15,000+ people), CC BY 4.0, https://download.geonames.org/export/dump/
Download cities15000.zip (or the unzipped cities15000.txt) and run:

    python3 tools/places_gen.py cities15000.zip src/ui/MSPlacesData.h

Only rows with country code US or CA are kept, without the neighborhoods of Canadian cities. Each place is stored as latitude and longitude in 1/100 degree (int16, about
1 km) and an index into the state code table (the two-letter postal code: GeoNames' admin1 code for the US, looked up in
CA_PROVINCE for Canada). Rows are sorted by latitude so the radio can search only a band around its own position.

The names (GeoNames' asciiname column) are packed: a byte of 128 or more stands for two others (MS_PLACE_PAIR, which may
be pairs again), a 0 ends a name, and MS_PLACE_BLOCK has the start of every 16th name. src/ui/MSPlaceNames.h unpacks one.

    python3 tools/places_gen.py --check src/ui/MSPlacesData.h      every name unpacks and packs to the same bytes
"""
import io
import re
import sys
import zipfile

# GeoNames admin1 codes of Canada's provinces and territories
CA_PROVINCE = {"01": "AB", "02": "BC", "03": "MB", "04": "NB", "05": "NL", "07": "NS", "08": "ON", "09": "PE",
               "10": "QC", "11": "SK", "12": "YT", "13": "NT", "14": "NU"}


def read_rows(path):
    if path.endswith(".zip"):
        with zipfile.ZipFile(path) as z:
            name = next(n for n in z.namelist() if n.endswith(".txt"))
            data = z.read(name).decode("utf-8")
    else:
        with open(path, encoding="utf-8") as f:
            data = f.read()
    for line in io.StringIO(data):
        cols = line.rstrip("\n").split("\t")
        if len(cols) < 15:
            continue
        yield cols


def c_string(s):
    out = []
    for ch in s:
        o = ord(ch)
        if ch in '"\\':
            out.append("\\" + ch)
        elif 32 <= o < 127:
            out.append(ch)
        # anything else is dropped (asciiname is plain ASCII already)
    return "".join(out)


BLOCK = 16
SIZED = ("MS_PLACE_BLOCK", "MS_PLACE_PAIR", "MS_PLACE_NAMES")


def pack_names(names):
    """Byte pair coding: the most common pair of neighbours gets a byte of its own, 128 times over."""
    seqs = [list(n.encode("ascii")) for n in names]
    pairs = []
    for code in range(128, 256):
        count = {}
        for q in seqs:
            for a in zip(q, q[1:]):
                count[a] = count.get(a, 0) + 1
        best = max(sorted(count), key=lambda a: count[a], default=None)
        if best is None or count[best] < 3:
            break
        pairs.append(best)
        for k, q in enumerate(seqs):
            out, i = [], 0
            while i < len(q):
                if i + 1 < len(q) and (q[i], q[i + 1]) == best:
                    out.append(code)
                    i += 2
                else:
                    out.append(q[i])
                    i += 1
            seqs[k] = out
    blob, blocks = [], []
    for k, q in enumerate(seqs):
        if k % BLOCK == 0:
            blocks.append(len(blob))
        blob += q + [0]
    return pairs, blob, blocks


def unpack_names(pairs, blob):
    def ex(b):
        return ex(pairs[b - 128][0]) + ex(pairs[b - 128][1]) if b >= 128 else chr(b)
    out, cur = [], ""
    for b in blob:
        if b == 0:
            out.append(cur)
            cur = ""
        else:
            cur += ex(b)
    return out


def check(path):
    text = open(path, encoding="ascii").read()

    def nums(name):
        body = re.search(name + r"\[[^=]*\] = \{(.*?)\};", text, re.S).group(1)
        return [int(x) for x in re.findall(r"\d+", body)]
    flat, blob, blocks = nums("MS_PLACE_PAIR"), nums("MS_PLACE_NAMES"), nums("MS_PLACE_BLOCK")
    pairs = list(zip(flat[::2], flat[1::2]))
    names = unpack_names(pairs, blob)
    ok = len(names) == int(re.search(r"MS_PLACES_COUNT (\d+)", text).group(1)) and pack_names(names) == (pairs, blob, blocks)
    print(f"{path}: {len(names)} names, {len(blob)} bytes, {'ok' if ok else 'DOES NOT MATCH'}")
    sys.exit(0 if ok else 1)


def main():
    if len(sys.argv) == 3 and sys.argv[1] == "--check":
        check(sys.argv[2])
    if len(sys.argv) != 3:
        print(__doc__)
        sys.exit(2)
    src, dst = sys.argv[1], sys.argv[2]
    places = []
    for c in read_rows(src):
        if c[8] not in ("US", "CA"):
            continue
        # GeoNames editors sometimes leave a note in the name ("Redford DUPLICATE OF https://...")
        name = re.sub(r"\s+DUPLICATE OF .*", "", c_string(c[2] or c[1])).strip()
        state = c[10].strip().upper()
        if c[8] == "CA":
            state = CA_PROVINCE.get(state, "")
            if c[7] == "PPLX":   # a part of a city: "near Ottawa", not "near Centretown"
                continue
        if not name or len(state) != 2:
            continue
        lat, lon = float(c[4]), float(c[5])
        pop = int(c[14] or 0)
        places.append((round(lat * 100), round(lon * 100), name, state, pop))
    # one entry per (name, state, rounded position): GeoNames has a few duplicates
    seen, uniq = set(), []
    for p in sorted(places, key=lambda p: (-p[4], p[2])):
        k = (p[2], p[3], p[0] // 5, p[1] // 5)
        if k in seen:
            continue
        seen.add(k)
        uniq.append(p)
    uniq.sort(key=lambda p: (p[0], p[1]))
    write(dst, uniq)


def write(dst, uniq):
    states = sorted({p[3] for p in uniq})
    names = [p[2] for p in uniq]
    pairs, blob, blocks = pack_names(names)
    assert unpack_names(pairs, blob) == names
    if len(blob) >= 65536:
        sys.exit("name blob too large for 16-bit offsets")

    o = io.StringIO()
    o.write("// Generated by tools/places_gen.py from GeoNames cities15000 (CC BY 4.0, https://www.geonames.org/).\n")
    o.write("// US and Canadian places with 15,000+ people, sorted by latitude. Do not edit by hand.\n")
    o.write("#pragma once\n#include <stdint.h>\n\n")
    o.write(f"#define MS_PLACES_COUNT {len(uniq)}\n#define MS_PLACES_STATES {len(states)}\n\n")
    o.write("static const char MS_PLACE_STATE[MS_PLACES_STATES][3] = {")
    o.write(", ".join(f'"{s}"' for s in states))
    o.write("};\n\n")

    def arr(ctype, name, vals, per=16):
        o.write(f"static const {ctype} {name}[{len(vals) if name in SIZED else 'MS_PLACES_COUNT'}] = {{\n")
        for i in range(0, len(vals), per):
            o.write("  " + ", ".join(str(v) for v in vals[i:i + per]) + ",\n")
        o.write("};\n\n")

    arr("int16_t", "MS_PLACE_LAT", [p[0] for p in uniq])
    arr("int16_t", "MS_PLACE_LON", [p[1] for p in uniq])
    arr("uint8_t", "MS_PLACE_ST", [states.index(p[3]) for p in uniq], 32)
    arr("uint16_t", "MS_PLACE_BLOCK", blocks)
    arr("uint8_t", "MS_PLACE_PAIR", [b for p in pairs for b in p], 32)
    arr("uint8_t", "MS_PLACE_NAMES", blob, 32)
    with open(dst, "w", encoding="ascii") as f:
        f.write(o.getvalue())
    print(f"{len(uniq)} places, {len(states)} states, names {len(blob)} bytes -> {dst}")


if __name__ == "__main__":
    main()
