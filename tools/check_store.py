#!/usr/bin/env python3
"""Check that our contact and settings store still reads and writes what MeshCore's does.

src/board/MSDataStore.cpp is a copy of MeshCore's examples/companion_radio/DataStore.cpp plus blocks inside
#ifdef MS_ASYNC_STORE (the same bytes, written in the background). A radio can move between the two firmwares and keep its
identity, contacts, channels and settings only while everything else is identical. Run it after every MeshCore update:

    python3 tools/check_store.py
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
OURS = ROOT / "src/board/MSDataStore.cpp"
CORE = ROOT / "core/MeshCore/examples/companion_radio/DataStore.cpp"
CSV = ROOT / "partitions_meshsonar_16MB.csv"
# Arduino-ESP32's default_16MB.csv, the table stock MeshCore uses on the V4: the partitions that hold the radio's data
STOCK = {"nvs": (0x9000, 0x5000), "otadata": (0xE000, 0x2000), "app0": (0x10000, None), "spiffs": (0xC90000, 0x360000)}


def without_async(text: str) -> str:
    out, depth = [], 0
    for line in text.splitlines():
        s = line.strip()
        if depth:
            depth += bool(re.match(r"#\s*if", s)) - bool(re.match(r"#\s*endif", s))
            continue
        if s == "#ifdef MS_ASYNC_STORE":
            depth = 1
            continue
        out.append(line.rstrip())
    return "\n".join(out)


def main() -> int:
    ours, core = OURS.read_text(), CORE.read_text()
    # our header: the licence comment and the block that defines MS_ASYNC_STORE
    ours = re.sub(r"\A(//[^\n]*\n)+", "", ours)
    ours = re.sub(r"#if defined\(ESP32\)[^\n]*\n\s*#define MS_ASYNC_STORE 1\n.*?#endif\n", "", ours, count=1, flags=re.S)
    norm = lambda t: [x.rstrip() for x in t.splitlines() if x.strip()]
    a, b = norm(without_async(ours)), norm(core)
    bad = 0
    if a != b:
        bad = 1
        import difflib
        print("\n".join(difflib.unified_diff(b, a, "MeshCore", "ours", lineterm="", n=1)))
        print("MSDataStore.cpp differs from MeshCore outside MS_ASYNC_STORE")
    table = {}
    for line in CSV.read_text().splitlines():
        c = [x.strip() for x in line.split("#")[0].split(",")]
        if len(c) >= 5:
            table[c[0]] = (int(c[3], 0), int(c[4], 0))
    for name, (off, size) in STOCK.items():
        got = table.get(name)
        if not got or got[0] != off or (size and got[1] != size):
            bad = 1
            print(f"partition {name}: {got}, stock MeshCore has offset {off:#x}" + (f" size {size:#x}" if size else ""))
    print("storage differs from MeshCore" if bad else "storage matches MeshCore: same code, same flash addresses")
    return bad


if __name__ == "__main__":
    sys.exit(main())
