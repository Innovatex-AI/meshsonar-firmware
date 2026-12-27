#!/usr/bin/env python3
"""Offline map packs for every MeshSonar region in the USA (docs/map-packs.md).

    regionpacks.py regions                      refresh tools/maps/us-regions.json from https://meshsonar.com/v1/regions
    regionpacks.py build --out dist/maps        build <slug>-<basemap>.msmp for every region, then the catalog
    regionpacks.py build --out dist/maps --only cmh,day,cvg
    regionpacks.py build --out dist/maps-slim --jobs 6                 slim style, whole region at zoom 8-13
    regionpacks.py catalog --out dist/maps      rewrite index.json / index.txt from the packs already in --out
    regionpacks.py trim --out dist/maps-slim  cut built slim packs to --budget-mb (default BUDGET_MB) in build order
    regionpacks.py report --out dist/maps       write regions.md (the region table) next to index.json

Style (--style, default slim; Andy, Dec 5 2026, "slim whole region"): slim packs carry roads, water and state/county
lines only (no text: the radio draws town names), over the WHOLE region at zoom 8-13 (every street; mappack.plan_region_whole, centre out until
the budget if a region is too big), and are named <slug>-<basemap>-slim.msmp; full-style packs keep the old name <slug>-<basemap>.msmp. The names differ
because packs are cached for a year by name, so a rebuilt pack must never reuse an old pack's name.

Each pack is made by tools/mappack.py (plan_region): zooms 8-10 over the whole region, 11-14 outward from the region's
centre, then 11-13 out to the rest of the region, until the budget (the 'maps' partition, 5.5 MB) is used. Packs that
already exist in --out are kept (delete one to rebuild it). Only tiles up to zoom 10 are cached on disk (shared by
neighbouring regions); zoom 11-14 tiles are fetched, drawn and dropped, so the cache stays small.

The catalog in --out is what release.py publishes at /firmware/maps/:
    index.json   the web flasher's region picker (name, centre, bbox, file, size, sha256)
    index.txt    the radio's list (More > Updates > Offline map), one region per line, fields split by '|':
                 slug|name|lat|lon|west|south|east|north|size|sha256|file
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import sys
import time
from concurrent.futures import ProcessPoolExecutor, as_completed
from pathlib import Path

HERE = Path(__file__).resolve().parent
REGIONS = HERE / "maps" / "us-regions.json"
REGIONS_URL = "https://meshsonar.com/v1/regions"
BASEMAP = "20261108"                      # the basemap build in mappack.TILE_URL (na-20261108)
MAPS_PARTITION = 0x580000                 # V4 flash layout from Dec 6 2026: maps 0x590000 +0x580000 (5.5 MiB); was 0x680000
MAX_COMPRESSED = 40000                    # MSMapPack.cpp: largest tile the reader takes
MAX_TILES = 200000                        # MSMapIndex.h
BUDGET_MB = 5.45                          # the maps partition is 5.5 MB (0x580000); leave room for the index


# Region names that two areas share: the picker and the radio's list show one line per area, so each needs its own name.
OWN_NAMES = {"roc": "Rochester, NY", "rst": "Rochester, MN", "sgf": "Springfield, MO", "spi": "Springfield, IL", "flo": "Florence, SC"}


def name_apart(rows: list[dict]) -> None:
    """Give every row its own name: OWN_NAMES first, the region code for any name that is still there twice."""
    for x in rows:
        x["name"] = OWN_NAMES.get(x["slug"], x["name"])
    seen: dict = {}
    for x in rows:
        seen.setdefault(x["name"].lower(), []).append(x)
    for same in seen.values():
        if len(same) > 1:
            for x in same:
                x["name"] = f"{x['name'][:20]} ({x['code']})"   # index.txt holds 27 characters


def index_line(x: dict) -> str:
    nm = x["name"].replace("|", "/")[:27]
    w, s, e, n = x["bbox"]
    return f"{x['slug']}|{nm}|{x['lat']:.4f}|{x['lon']:.4f}|{w:.3f}|{s:.3f}|{e:.3f}|{n:.3f}|{x['size']}|{x['sha256']}|{x['file']}\n"


def is_us(r: dict) -> bool:
    return r.get("name", "").endswith(", US") and r.get("status") == "active"


def short_name(r: dict) -> str:
    """Header name (23 bytes): 'Columbus (CMH)'."""
    name = r["name"]
    while name.endswith(", US"):
        name = name[:-4]
    code = r.get("code") or r["slug"].upper()
    room = 23 - len(code) - 3
    if len(name.encode()) > room:
        name = name.encode()[:room].decode(errors="ignore").rstrip(" ,/-")
    return f"{name} ({code})"


def cmd_regions(a) -> None:
    import httpx
    r = httpx.get(REGIONS_URL, timeout=30, headers={"User-Agent": "MeshSonar-pack-builder/0.2"})
    r.raise_for_status()
    rows = []
    for g in r.json()["regions"]:
        if not is_us(g):
            continue
        v = g.get("default_view") or g.get("centroid") or {}
        rows.append({"slug": g["slug"], "code": g.get("code") or g["slug"].upper(), "name": g["name"],
                     "lat": round(float(v.get("lat", g["centroid"]["lat"])), 5),
                     "lon": round(float(v.get("lon", g["centroid"]["lon"])), 5),
                     "bbox": [round(float(x), 5) for x in g["bbox"]]})
    rows.sort(key=lambda x: x["slug"])
    REGIONS.parent.mkdir(parents=True, exist_ok=True)
    REGIONS.write_text(json.dumps({"source": REGIONS_URL, "fetched": time.strftime("%Y-%m-%d"), "regions": rows}, indent=1) + "\n")
    print(f"{len(rows)} US regions -> {REGIONS}")


def load_regions(only: str | None) -> list[dict]:
    rows = json.loads(REGIONS.read_text())["regions"]
    if only:
        want = {s.strip().lower() for s in only.split(",") if s.strip()}
        rows = [r for r in rows if r["slug"] in want]
        missing = want - {r["slug"] for r in rows}
        if missing:
            sys.exit(f"not a US region: {', '.join(sorted(missing))}")
    return rows


STYLE = "slim"                            # set from --style


def pack_name(r: dict, style: str | None = None) -> str:
    style = style or STYLE
    return f"{r['slug']}-{BASEMAP}.msmp" if style == "full" else f"{r['slug']}-{BASEMAP}-{style}.msmp"


def build_one(r: dict, out: str, budget_mb: float, style: str = "slim",
              tiles_from: str | None = None) -> tuple[str, dict | None, str]:
    os.environ.setdefault("MS_TILECACHE_MAXZ", "10")
    sys.path.insert(0, str(HERE))
    import mappack  # noqa: E402  (per process; reads the cache settings above)
    dst = Path(out) / pack_name(r, style)
    tmp = dst.with_suffix(".part")
    src = None
    if tiles_from:
        src = Path(tiles_from) / pack_name(r, "full")
        if not src.exists():
            return r["slug"], None, f"no {src} to take the tiles from"
    args = argparse.Namespace(lat=r["lat"], lon=r["lon"], bbox=r["bbox"], name=short_name(r), zmin=8,
                              zmax=13 if style == "slim" else 14,
                              default_zoom=12, budget_mb=budget_mb, out=str(tmp), preview=None, preview_zoom=13, quiet=True,
                              style=style, tiles_from=str(src) if src else None)
    t0 = time.time()
    try:
        info = mappack.build(args)
    except Exception as e:  # one bad region must not stop the rest
        tmp.unlink(missing_ok=True)
        return r["slug"], None, f"{type(e).__name__}: {e}"
    os.replace(tmp, dst)
    return r["slug"], info, f"{time.time() - t0:.0f}s"


def header_info(p: Path) -> dict:
    import struct
    d = p.read_bytes()
    if d[:4] != b"MSMP":
        raise ValueError(f"{p}: not an MSMP pack")
    _m, _v, _ts, zmin, zmax, _f, _r, n, io, _do, lat, lon, dz = struct.unpack_from("<4sHHBBBBIIIiiB", d, 0)
    # the radio's limits (src/ui/MSMapPack.cpp, MSMapIndex.h): partition size, largest compressed tile, tile count
    big = max((struct.unpack_from("<I", d, io + 12 * i + 8)[0] for i in range(n)), default=0)
    if len(d) > MAPS_PARTITION or big > MAX_COMPRESSED or n > MAX_TILES:
        raise ValueError(f"{p}: does not fit the radio ({len(d)} bytes, largest tile {big}, {n} tiles)")
    return {"zmin": zmin, "zmax": zmax, "tiles": n, "size": len(d), "sha256": hashlib.sha256(d).hexdigest(),
            "header_name": d[36:60].split(b"\0")[0].decode(errors="replace")}


def cmd_catalog(a) -> None:
    out = Path(a.out)
    rows = []
    for r in load_regions(None):
        p = out / pack_name(r)
        if not p.exists():
            continue
        h = header_info(p)
        name = r["name"][:-4] if r["name"].endswith(", US") else r["name"]
        rows.append({"slug": r["slug"], "code": r["code"], "name": name, "lat": r["lat"], "lon": r["lon"], "bbox": r["bbox"],
                     "file": p.name, **h})
    name_apart(rows)
    rows.sort(key=lambda x: x["name"].lower())
    (out / "index.json").write_text(json.dumps({"basemap": BASEMAP, "style": STYLE, "attribution": "Map data (c) OpenStreetMap contributors, ODbL",
                                                "regions": rows}, indent=1) + "\n")
    with (out / "index.txt").open("w") as f:
        for x in rows:
            f.write(index_line(x))
    total = sum(x["size"] for x in rows)
    print(f"catalog: {len(rows)} packs, {total / 1048576:.0f} MB -> {out}/index.json, index.txt")


def zoom_counts(p: Path) -> dict:
    import struct
    d = p.read_bytes()
    n, io = struct.unpack_from("<II", d, 12)
    c: dict = {}
    for i in range(n):
        z = struct.unpack_from("<I", d, io + 12 * i)[0] >> 28
        c[z] = c.get(z, 0) + 1
    return c


def cmd_report(a) -> None:
    out = Path(a.out)
    cat = json.loads((out / "index.json").read_text())["regions"]
    want = {r["slug"] for r in load_regions(None)}
    lines = ["# US region map packs", "",
             f"Generated by `tools/regionpacks.py report` from `index.json` ({len(cat)} of {len(want)} regions built). "
             "Size is the pack file (the maps partition holds 5.5 MB). Zoom 14 tiles is how much street-level detail the "
             "pack carries around the region's centre.", "",
             "| Code | Region | Size MB | Tiles | Zooms | z13 | z14 | File |", "| --- | --- | ---: | ---: | --- | ---: | ---: | --- |"]
    total = 0
    for r in sorted(cat, key=lambda x: x["code"]):
        c = zoom_counts(out / r["file"])
        total += r["size"]
        lines.append(f"| {r['code']} | {r['name']} | {r['size'] / 1048576:.2f} | {r['tiles']} | {r['zmin']}-{r['zmax']} | "
                     f"{c.get(13, 0)} | {c.get(14, 0)} | `{r['file']}` |")
    missing = sorted(want - {r["slug"] for r in cat})
    lines += ["", f"Total: {total / 1048576:.0f} MB in {len(cat)} packs."]
    if missing:
        lines += ["", "Not built yet: " + ", ".join(missing) + "."]
    dst = out / "regions.md"
    dst.write_text("\n".join(lines) + "\n")
    print(f"report: {len(cat)} regions, {total / 1048576:.0f} MB -> {dst}")


def cmd_trim(a) -> None:
    """Cut slim packs already in --out down to --budget-mb, keeping exactly the tiles a fresh build with that budget would
    keep (mappack.plan_region_whole order, stop at the first tile over budget). No tile is fetched or drawn again."""
    import struct
    sys.path.insert(0, str(HERE))
    import mappack
    out = Path(a.out)
    budget = int(a.budget_mb * 1024 * 1024)
    n_cut = 0
    for r in load_regions(a.only):
        p = out / pack_name(r, "slim")
        if not p.exists():
            continue
        d = p.read_bytes()
        if len(d) <= budget:
            continue
        n, io = struct.unpack_from("<II", d, 12)
        have = {}
        for i in range(n):
            k, off, ln = struct.unpack_from("<III", d, io + 12 * i)
            have[k] = d[off:off + ln]
        plan = mappack.plan_region_whole(r["lat"], r["lon"], r["bbox"], 8, 13)
        used = 256 + 12 * len(plan)
        entries, blobs, zs = [], [], []
        for z, x, y in plan:
            k = (z << 28) | (x << 14) | y
            if k not in have:
                break                     # the old build stopped here
            b = have[k]
            if used + len(b) > budget:
                break
            entries.append((k, len(b)))
            blobs.append(b)
            zs.append(z)
            used += len(b)
        lat, lon = struct.unpack_from("<ii", d, 24)
        name = d[36:60].split(b"\0")[0].decode()
        pack = mappack.pack_bytes(entries, blobs, min(zs), max(zs), lat / 1e6, lon / 1e6, d[32], name, mappack.PAL_SLIM)
        assert pack[64:128] == d[64:128] and pack[:4] == b"MSMP"
        tmp = p.with_suffix(".part")
        tmp.write_bytes(pack)
        os.replace(tmp, p)
        n_cut += 1
        print(f"{r['slug']}: {len(d) / 1048576:.2f} -> {len(pack) / 1048576:.2f} MB, {n} -> {len(entries)} tiles", flush=True)
    print(f"trimmed {n_cut} packs to {a.budget_mb} MB")
    cmd_catalog(a)


def cmd_build(a) -> None:
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    todo = [r for r in load_regions(a.only) if a.force or not (out / pack_name(r)).exists()]
    print(f"{len(todo)} packs to build -> {out} ({a.jobs} at a time)", flush=True)
    failed = []
    with ProcessPoolExecutor(max_workers=a.jobs) as ex:
        futs = [ex.submit(build_one, r, str(out), a.budget_mb, a.style, a.tiles_from) for r in todo]
        for i, fu in enumerate(as_completed(futs), 1):
            slug, info, msg = fu.result()
            if info is None:
                failed.append(slug)
                print(f"[{i}/{len(todo)}] {slug}: FAILED {msg}", flush=True)
            else:
                print(f"[{i}/{len(todo)}] {slug}: {info['tiles']} tiles {info['bytes'] / 1048576:.2f} MB z{min(map(int, info['zooms']))}-{max(map(int, info['zooms']))} {msg}", flush=True)
    cmd_catalog(a)
    if failed:
        sys.exit(f"failed: {', '.join(failed)} (run build again to retry them)")


def main() -> None:
    global STYLE
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--style", choices=("slim", "full"), default="slim", help="pack style and file names (default slim)")
    sp = ap.add_subparsers(dest="cmd", required=True)
    sp.add_parser("regions")
    b = sp.add_parser("build")
    b.add_argument("--out", required=True)
    b.add_argument("--only")
    b.add_argument("--jobs", type=int, default=3)
    b.add_argument("--budget-mb", type=float, default=BUDGET_MB)
    b.add_argument("--force", action="store_true", help="rebuild packs that already exist")
    b.add_argument("--tiles-from", help="folder of full-style packs: build each region's exact tiles again (same coverage)")
    c = sp.add_parser("catalog")
    c.add_argument("--out", required=True)
    t = sp.add_parser("trim")
    t.add_argument("--out", required=True)
    t.add_argument("--only")
    t.add_argument("--budget-mb", type=float, default=BUDGET_MB)
    r = sp.add_parser("report")
    r.add_argument("--out", required=True)
    a = ap.parse_args()
    STYLE = a.style
    {"regions": cmd_regions, "build": cmd_build, "trim": cmd_trim, "catalog": cmd_catalog, "report": cmd_report}[a.cmd](a)


if __name__ == "__main__":
    main()
