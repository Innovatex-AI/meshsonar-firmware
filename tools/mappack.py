#!/usr/bin/env python3
"""Build an offline map pack for MeshSonar Firmware.

Source: MeshSonar's own Protomaps vector tiles (api.meshsonar.com/basemap, OSM data, ODbL).
Each tile is drawn at 256x256 in the MeshSonar dark palette (16 colours, 4 bits per pixel), compressed with raw
deflate (the ESP32-S3 ROM inflates it), and written into one pack that is flashed to the radio's 'maps' partition.

Coverage is filled in priority order until the budget is used: zooms ZMIN..11 over a wide radius, then 12, 13
and 14 outward from the centre.

Two styles (--style): "slim" (default since Dec 5 2026, Andy's pick) draws street-level basics only: roads, water,
state/county lines (every street from zoom 13) and no text (the radio draws town names), about 60% smaller per tile than "full", which adds land
use, parks, buildings, rail, paths and neighbourhood names. Slim region packs (--bbox) cover the whole region at zoom
8-13 (plan_region_whole; build them with --zmax 13); the radio enlarges zoom 13 for 14 and 15. Both keep the palette INDEX meaning of src/ui/MSMvt.cpp (the radio draws online tiles with the
pack's palette), so slim maps the indices it does not draw (park, building, path, rail, built-up) to the land colour.

  mappack.py build --lat 40.08 --lon -82.95 --name "Columbus" --out cmh.msmp
  mappack.py build --lat 40.08 --lon -82.95 --name "Columbus" --tiles-from cmh-old.msmp --out cmh.msmp   (same tiles)
  mappack.py flash cmh.msmp --port /dev/cu.usbmodemXXXX
"""
import argparse, functools, gzip, io, math, os, struct, subprocess, sys, time, zlib

import httpx
import mapbox_vector_tile as mvt
from PIL import Image, ImageDraw, ImageFont

TILE_URL = "https://api.meshsonar.com/basemap/t/na-20261108/{z}/{x}/{y}.bin"
CACHE = os.path.expanduser(os.environ.get("MS_TILECACHE", "~/INX-Work/meshsonar-fw/tilecache"))
CACHE_MAXZ = int(os.environ.get("MS_TILECACHE_MAXZ", "14"))   # tiles above this zoom are not kept on disk (region builds)
HERE = os.path.dirname(os.path.abspath(__file__))
FONT = os.path.join(HERE, "..", "assets", "fonts", "Barlow-SemiBold.ttf")
def _maps_partition():
    """Offset and size of the 'maps' partition, read from the partition table this firmware is built with."""
    csv = os.path.join(HERE, "..", "partitions_meshsonar_16MB.csv")
    for line in open(csv):
        f = [x.strip() for x in line.split("#")[0].split(",")]
        if len(f) >= 5 and f[0] == "maps":
            return int(f[3], 16), int(f[4], 16)
    raise SystemExit("no maps partition in " + csv)
MAPS_OFFSET, MAPS_SIZE = _maps_partition()   # v2: 0x590000, 5.5 MiB (0.4 and 0.3.1: 0x610000, 6.5 MB)

# MeshSonar dark map palette (index -> RGB)
PAL = [
    (0x0D, 0x1B, 0x26),  # 0 land (mapBg)
    (0x0A, 0x2A, 0x3E),  # 1 water
    (0x10, 0x2A, 0x24),  # 2 park / forest
    (0x16, 0x26, 0x31),  # 3 building
    (0x1C, 0x2E, 0x3A),  # 4 path / track
    (0x26, 0x3D, 0x4E),  # 5 minor road
    (0x35, 0x52, 0x66),  # 6 major road
    (0x4A, 0x6E, 0x84),  # 7 highway
    (0x22, 0x31, 0x3D),  # 8 rail
    (0x50, 0x60, 0x6C),  # 9 boundary
    (0x13, 0x3E, 0x58),  # 10 river / stream line
    (0x9F, 0xB6, 0xC2),  # 11 label
    (0xE8, 0xF1, 0xF4),  # 12 label (city)
    (0x0A, 0x16, 0x20),  # 13 label halo
    (0x11, 0x21, 0x2D),  # 14 built-up area
    (0x4C, 0x5E, 0x6A),  # 15 label edge (anti-aliasing mid-tone)
]
GREEN = {"park", "forest", "wood", "nature_reserve", "grass", "meadow", "golf_course", "cemetery", "garden",
         "recreation_ground", "scrub", "farmland", "orchard", "playground", "pitch", "village_green", "allotments"}
# Slim style: same index meaning as PAL (MSMvt.cpp draws online tiles with these indices), roads a step brighter for
# contrast on the small screen; what slim does not draw (2 park, 3 building, 4 path, 8 rail, 14 built-up) is land.
LAND = PAL[0]
PAL_SLIM = [
    LAND,                # 0 land (same as full, so trails, pings and markers look the same)
    (0x0E, 0x33, 0x4D),  # 1 water
    LAND,                # 2 park / forest: not drawn
    LAND,                # 3 building: not drawn
    LAND,                # 4 path / track: not drawn
    (0x33, 0x4B, 0x5C),  # 5 minor road
    (0x5A, 0x7A, 0x8E),  # 6 major road
    (0x9C, 0xB9, 0xC9),  # 7 highway
    LAND,                # 8 rail: not drawn
    (0x48, 0x57, 0x63),  # 9 state / county line
    (0x17, 0x44, 0x63),  # 10 river / stream line
    (0x9F, 0xB6, 0xC2),  # 11 label (unused)
    (0xE8, 0xF1, 0xF4),  # 12 town label
    (0x0A, 0x16, 0x20),  # 13 label halo
    LAND,                # 14 built-up area: not drawn
    (0x6E, 0x82, 0x8E),  # 15 label edge
]
BUILT = {"residential", "commercial", "industrial", "retail", "school", "university", "college", "hospital",
         "railway", "military", "aerodrome", "airfield"}


def tile_xy(lat, lon, z):
    n = 2 ** z
    x = (lon + 180.0) / 360.0 * n
    y = (1.0 - math.asinh(math.tan(math.radians(lat))) / math.pi) / 2.0 * n
    return x, y


def km_per_tile(lat, z):
    return 40075.0 * math.cos(math.radians(lat)) / (2 ** z)


_client = None


_mem = {}


def fetch(z, x, y):
    if (z, x, y) in _mem:
        return _mem[(z, x, y)]
    data = _fetch(z, x, y)
    if z > CACHE_MAXZ:
        if len(_mem) > 6000:   # one region's tiles and their neighbours; then start over
            _mem.clear()
        _mem[(z, x, y)] = data
    return data


def _fetch(z, x, y):
    path = os.path.join(CACHE, str(z), str(x), f"{y}.mvt")
    if os.path.exists(path):
        with open(path, "rb") as f:
            return f.read()
    global _client
    if _client is None:
        _client = httpx.Client(headers={"User-Agent": "MeshSonar-pack-builder/0.1"}, timeout=30)
    for attempt in range(4):
        try:
            r = _client.get(TILE_URL.format(z=z, x=x, y=y))
            if r.status_code == 204:
                data = b""
                break
            r.raise_for_status()
            data = r.content
            if data[:2] == b"\x1f\x8b":
                data = gzip.decompress(data)
            break
        except Exception:
            if attempt == 3:
                raise
            time.sleep(1 + attempt)
    if z <= CACHE_MAXZ:
        os.makedirs(os.path.dirname(path), exist_ok=True)
        tmp = f"{path}.{os.getpid()}"
        with open(tmp, "wb") as f:
            f.write(data)
        os.replace(tmp, path)   # parallel region builds share the cache
    time.sleep(0.03)
    return data


def road_style(kind, z):
    # (palette index, width px) or None
    if kind == "highway":
        return 7, (1 if z < 9 else 2 if z < 12 else 3 if z < 14 else 4)
    if kind == "major_road":
        return (6, 1 if z < 12 else 2 if z < 14 else 3) if z >= 9 else None
    if kind == "minor_road":
        return (5, 1 if z < 14 else 2) if z >= 12 else None
    if kind == "path":
        return (4, 1) if z >= 14 else None
    if kind == "rail":
        return (8, 1) if z >= 11 else None
    return None


def render(z, x, y, font_cache):
    data = fetch(z, x, y)
    SS = 1   # geometry drawn crisp (compresses well); text is still anti-aliased by the RGB canvas
    img = Image.new("RGB", (256 * SS, 256 * SS), PAL[0])
    if not data:
        return to_palette(img)
    layers = mvt.decode(data, default_options={"y_coord_down": True})
    d = ImageDraw.Draw(img)

    def scale(ext):
        s = 256.0 * SS / ext
        return lambda pt: (pt[0] * s, pt[1] * s)

    def polys(geom):
        t = geom["type"]
        if t == "Polygon":
            yield geom["coordinates"]
        elif t == "MultiPolygon":
            for p in geom["coordinates"]:
                yield p

    def lines(geom):
        t = geom["type"]
        if t == "LineString":
            yield geom["coordinates"]
        elif t == "MultiLineString":
            for l in geom["coordinates"]:
                yield l
        elif t in ("Polygon", "MultiPolygon"):
            for p in polys(geom):
                for ring in p:
                    yield ring

    def fill_poly(layer, idx, pred=lambda f: True):
        if layer not in layers:
            return
        sc = scale(layers[layer]["extent"])
        for f in layers[layer]["features"]:
            if not pred(f):
                continue
            for p in polys(f["geometry"]):
                outer = [sc(pt) for pt in p[0]]
                if len(outer) >= 3:
                    d.polygon(outer, fill=PAL[idx])
                for hole in p[1:]:
                    h = [sc(pt) for pt in hole]
                    if len(h) >= 3:
                        d.polygon(h, fill=PAL[0])

    # land use first, then water over it
    fill_poly("landuse", 14, lambda f: f["properties"].get("kind") in BUILT and z >= 11)
    fill_poly("landuse", 2, lambda f: f["properties"].get("kind") in GREEN)
    fill_poly("landcover", 2, lambda f: f["properties"].get("kind") in ("forest", "wood", "grassland", "scrub"))
    fill_poly("water", 1, lambda f: f["geometry"]["type"] in ("Polygon", "MultiPolygon"))
    if "water" in layers:
        sc = scale(layers["water"]["extent"])
        for f in layers["water"]["features"]:
            if f["geometry"]["type"] in ("LineString", "MultiLineString") and z >= 11:
                w = 2 if f["properties"].get("kind") == "river" else 1
                for l in lines(f["geometry"]):
                    d.line([sc(pt) for pt in l], fill=PAL[10], width=w * SS)
    if z >= 14:
        fill_poly("buildings", 3)
    if "boundaries" in layers:
        sc = scale(layers["boundaries"]["extent"])
        for f in layers["boundaries"]["features"]:
            if f["properties"].get("kind") in ("country", "region", "county") or (z >= 12 and f["properties"].get("kind") == "locality"):
                for l in lines(f["geometry"]):
                    d.line([sc(pt) for pt in l], fill=PAL[9], width=SS)
    if "roads" in layers:
        sc = scale(layers["roads"]["extent"])
        feats = layers["roads"]["features"]
        order = {"path": 0, "rail": 1, "minor_road": 2, "major_road": 3, "highway": 4}
        for f in sorted(feats, key=lambda f: order.get(f["properties"].get("kind"), -1)):
            st = road_style(f["properties"].get("kind"), z)
            if not st:
                continue
            for l in lines(f["geometry"]):
                pts = [sc(pt) for pt in l]
                if len(pts) >= 2:
                    d.line(pts, fill=PAL[st[0]], width=st[1] * SS, joint="curve")
    # place names
    if "places" in layers:
        sc = scale(layers["places"]["extent"])
        for f in layers["places"]["features"]:
            p = f["properties"]
            kind = p.get("kind")
            name = p.get("name")
            if not name or f["geometry"]["type"] != "Point":
                continue
            if kind == "locality":
                rank = p.get("min_zoom", 0) or 0
                if z < 10 and p.get("population_rank", 0) and p.get("population_rank", 0) < 9:
                    continue
                size, idx = (14 if z <= 11 else 13), 12
            elif kind == "neighbourhood" and z >= 14:
                size, idx = 11, 11
            else:
                continue
            key = (size,)
            if key not in font_cache:
                font_cache[key] = ImageFont.truetype(FONT, size * SS)
            fnt = font_cache[key]
            px, py = sc(f["geometry"]["coordinates"])
            w = d.textlength(name, font=fnt)
            d.text((px - w / 2, py - size * SS / 2), name, font=fnt, fill=PAL[idx], stroke_width=2 * SS, stroke_fill=PAL[13])
    return to_palette(img)


# ---- slim style ----------------------------------------------------------------------------------------------------

def _slim_road(kind, det, z):
    """(palette index, width px) or None. Every street from z13; no paths, service roads, rail."""
    det = det or ""
    if kind == "highway":
        if det.endswith("_link"):
            return (6, 1) if z >= 12 else None
        return 7, (1 if z < 10 else 2 if z < 13 else 3)
    if kind == "major_road":
        if det.startswith(("primary", "trunk")):
            return (6, 1 if z < 13 else 2) if z >= 9 else None
        if det.startswith("secondary"):
            return (6, 1 if z < 14 else 2) if z >= 11 else None
        return (6, 1) if z >= 12 else None            # tertiary
    if kind == "minor_road":
        return None if det == "service" else ((5, 1) if z >= 13 else None)
    if kind == "other" and det == "living_street":
        return (5, 1) if z >= 14 else None
    return None


_SLIM_ORDER = {"minor_road": 0, "other": 0, "major_road": 1, "highway": 2}


@functools.lru_cache(maxsize=64)
def _decoded(z, x, y):
    data = fetch(z, x, y)
    return mvt.decode(data, default_options={"y_coord_down": True}) if data else {}


def _slim_places(z, x, y):
    """Town names from this tile and its 8 neighbours, in this tile's pixels, so a name is never cut at a tile edge
    (each tile draws the same names its neighbours draw)."""
    out = []
    for dx in (-1, 0, 1):
        for dy in (-1, 0, 1):
            if not (0 <= y + dy < 2 ** z):
                continue
            L = _decoded(z, (x + dx) % (2 ** z), y + dy)
            if "places" not in L:
                continue
            s = 256.0 / L["places"]["extent"]
            for f in L["places"]["features"]:
                p = f["properties"]
                nm = p.get("name")
                if not nm or f["geometry"]["type"] != "Point" or p.get("kind") != "locality":
                    continue
                det = p.get("kind_detail")
                pr = p.get("population_rank", 0) or 0
                if z <= 9 and det != "city" and pr < 10:
                    continue
                if z == 10 and det not in ("city", "town"):
                    continue
                if z == 11 and det not in ("city", "town", "village"):
                    continue
                if z >= 12 and det in ("hamlet", "isolated_dwelling", "locality", "farm"):
                    continue
                if z >= 14 and det not in ("city", "town"):
                    continue
                px, py = f["geometry"]["coordinates"]
                big = det == "city"
                out.append((-(pr * 10 + (5 if big else 0)), nm, px * s + 256 * dx, py * s + 256 * dy, 14 if big else 12))
    out.sort(key=lambda c: (c[0], c[1], round(c[2]), round(c[3])))
    return out


def render_slim(z, x, y, font_cache, labels=False):
    """labels=False (default): no text in the tiles. The radio draws town names itself (crisp at every zoom); text baked
    into a tile is blown up 2-4x where the radio enlarges the top zoom (field test on the V4, Dec 5 2026)."""
    img = Image.new("RGB", (256, 256), PAL_SLIM[0])
    L = _decoded(z, x, y)
    if not L:
        return to_palette(img, PAL_SLIM)
    d = ImageDraw.Draw(img)
    P = PAL_SLIM

    def sc(layer):
        s = 256.0 / L[layer]["extent"]
        return lambda pt: (pt[0] * s, pt[1] * s)

    def lines(g):
        if g["type"] == "LineString":
            yield g["coordinates"]
        elif g["type"] == "MultiLineString":
            yield from g["coordinates"]

    def polys(g):
        if g["type"] == "Polygon":
            yield g["coordinates"]
        elif g["type"] == "MultiPolygon":
            yield from g["coordinates"]

    if "water" in L:
        f_ = sc("water")
        for f in L["water"]["features"]:
            pr, g = f["properties"], f["geometry"]
            if g["type"] in ("Polygon", "MultiPolygon"):
                if pr.get("kind") in ("swimming_pool", "fountain"):
                    continue
                for p in polys(g):
                    o = [f_(q) for q in p[0]]
                    if len(o) >= 3:
                        d.polygon(o, fill=P[1])
                    for h in p[1:]:
                        hh = [f_(q) for q in h]
                        if len(hh) >= 3:
                            d.polygon(hh, fill=P[0])
            elif (z >= 12 and pr.get("kind") in ("river", "canal")) or (z >= 14 and pr.get("kind") == "stream"):
                for ln in lines(g):
                    d.line([f_(q) for q in ln], fill=P[10], width=2 if pr.get("kind") == "river" else 1)
    if "boundaries" in L and z <= 12:
        f_ = sc("boundaries")
        for f in L["boundaries"]["features"]:
            k = f["properties"].get("kind")
            if k in ("country", "region") or (k == "county" and z >= 9):
                for ln in lines(f["geometry"]):
                    d.line([f_(q) for q in ln], fill=P[9], width=1)
    if "roads" in L:
        f_ = sc("roads")
        rs = []
        for f in L["roads"]["features"]:
            st = _slim_road(f["properties"].get("kind"), f["properties"].get("kind_detail"), z)
            if st:
                rs.append((_SLIM_ORDER.get(f["properties"].get("kind"), 0), st, f))
        rs.sort(key=lambda r: r[0])
        for _, st, f in rs:
            for ln in lines(f["geometry"]):
                pts = [f_(q) for q in ln]
                if len(pts) >= 2:
                    d.line(pts, fill=P[st[0]], width=st[1], joint="curve" if st[1] > 1 else None)
    boxes = []
    for _, nm, px, py, size in (_slim_places(z, x, y) if labels else []):
        if size not in font_cache:
            font_cache[size] = ImageFont.truetype(FONT, size)
        fnt = font_cache[size]
        w = d.textlength(nm, font=fnt)
        bx = (px - w / 2 - 3, py - size / 2 - 3, px + w / 2 + 3, py + size / 2 + 3)
        if any(not (bx[2] < b[0] or bx[0] > b[2] or bx[3] < b[1] or bx[1] > b[3]) for b in boxes):
            continue
        boxes.append(bx)
        if bx[2] < 0 or bx[0] > 256 or bx[3] < 0 or bx[1] > 256:
            continue
        d.text((px - w / 2, py - size / 2 - 1), nm, font=fnt, fill=P[12], stroke_width=2, stroke_fill=P[13])
    return to_palette(img, PAL_SLIM)


def pack_tiles(path):
    """(z, x, y) of every tile in an existing pack, in key order: --tiles-from builds the same coverage again."""
    with open(path, "rb") as f:
        b = f.read()
    if b[:4] != b"MSMP":
        raise ValueError(f"{path}: not an MSMP pack")
    n, io_ = struct.unpack_from("<II", b, 12)
    keys = [struct.unpack_from("<I", b, io_ + 12 * i)[0] for i in range(n)]
    return [(k >> 28, (k >> 14) & 0x3FFF, k & 0x3FFF) for k in keys]


_PALIMG = {}


def to_palette(img, pal=None):
    pal = pal or PAL
    key = tuple(pal)
    if key not in _PALIMG:
        _PALIMG[key] = Image.new("P", (1, 1))
        _PALIMG[key].putpalette([c for rgb in pal for c in rgb] + list(pal[0]) * (256 - len(pal)))
    if img.size != (256, 256):
        img = img.resize((256, 256), Image.LANCZOS)
    q = img.quantize(palette=_PALIMG[key], dither=Image.Dither.NONE)
    return q.point(lambda i: i if i < 16 else 0)   # padding entries repeat colour 0


def encode(img):
    px = img.tobytes()  # one palette index per pixel
    packed = bytearray(len(px) // 2)
    for i in range(0, len(px), 2):
        packed[i // 2] = (px[i] << 4) | (px[i + 1] & 0x0F)  # LVGL I4: left pixel in the high nibble
    c = zlib.compressobj(9, zlib.DEFLATED, -15)
    return c.compress(bytes(packed)) + c.flush()


def plan(lat, lon, zmin, zmax):
    """Tiles in priority order: (z, x, y)."""
    out = []
    # km radius per zoom: each level covers at least the area of the next one down
    radius = {6: 400, 7: 300, 8: 200, 9: 150, 10: 100, 11: 60, 12: 40, 13: 32, 14: 40}
    for z in range(zmin, zmax + 1):
        cx, cy = tile_xy(lat, lon, z)
        r_tiles = radius.get(z, 30) / km_per_tile(lat, z)
        ring = []
        for x in range(int(cx - r_tiles), int(cx + r_tiles) + 1):
            for y in range(int(cy - r_tiles), int(cy + r_tiles) + 1):
                dist = math.hypot(x + 0.5 - cx, y + 0.5 - cy)
                if dist <= r_tiles + 0.75:
                    ring.append((dist, z, x, y))
        ring.sort()
        out.extend((z, x, y) for _, z, x, y in ring)
    return out


def plan_region(lat, lon, bbox, zmin=8, zmax=14, margin_km=15.0):
    """Tiles in priority order for a MeshSonar region (bbox = west, south, east, north): zmin..10 over the whole region,
    then 11..14 outward from the centre (the same radii as plan()) but kept inside the region, then 11, 12 and 13 out to
    the rest of the region. build() stops at the first tile that does not fit, so each step is filled from the centre out."""
    w, s, e, n = bbox
    dlat = margin_km / 111.0
    dlon = margin_km / (111.0 * max(0.2, math.cos(math.radians((s + n) / 2))))
    w, s, e, n = w - dlon, max(-85.0, s - dlat), e + dlon, min(85.0, n + dlat)
    radius = {11: 60, 12: 40, 13: 32, 14: 40}
    seen, out = set(), []

    def tiles_in_box(z):
        x0, y0 = tile_xy(n, w, z)
        x1, y1 = tile_xy(s, e, z)
        cx, cy = tile_xy(lat, lon, z)
        ring = [(math.hypot(x + 0.5 - cx, y + 0.5 - cy), x, y)
                for x in range(int(x0), int(x1) + 1) for y in range(int(y0), int(y1) + 1)]
        ring.sort()
        return ring

    def add(z, r_km=None):
        rt = None if r_km is None else r_km / km_per_tile(lat, z)
        for dist, x, y in tiles_in_box(z):
            if rt is not None and dist > rt + 0.75:
                continue
            if (z, x, y) not in seen:
                seen.add((z, x, y))
                out.append((z, x, y))

    for z in range(zmin, min(10, zmax) + 1):
        add(z)
    for z in range(max(11, zmin), zmax + 1):
        add(z, radius.get(z, 30))
    for z in range(max(11, zmin), min(13, zmax) + 1):
        add(z)
    return out


def plan_region_whole(lat, lon, bbox, zmin=8, zmax=13, margin_km=15.0):
    """Slim region plan (Andy, Dec 5 2026: "slim whole region"): every zoom up to zmax over the whole region (its box plus
    margin_km), zoom by zoom, each from the centre out. build() stops at the first tile over budget, so a region too big
    for the partition gets all of its lower zooms and its top zoom from the centre out. The radio enlarges the top zoom
    two more levels."""
    w, s, e, n = bbox
    dlat = margin_km / 111.0
    dlon = margin_km / (111.0 * max(0.2, math.cos(math.radians((s + n) / 2))))
    w, s, e, n = w - dlon, max(-85.0, s - dlat), e + dlon, min(85.0, n + dlat)
    out = []
    for z in range(zmin, zmax + 1):
        x0, y0 = tile_xy(n, w, z)
        x1, y1 = tile_xy(s, e, z)
        cx, cy = tile_xy(lat, lon, z)
        ring = sorted((math.hypot(x + 0.5 - cx, y + 0.5 - cy), x, y)
                      for x in range(int(x0), int(x1) + 1) for y in range(int(y0), int(y1) + 1))
        out.extend((z, x, y) for _, x, y in ring)
    return out


def pack_bytes(entries, blobs, zmin, zmax, lat, lon, default_zoom, name, pal=None):
    """The MSMP pack (format 1): 256-byte header, index sorted by key, tile data. entries[i] = (key, length) for blobs[i].
    Read on the radio by src/ui/MSMapIndex.cpp + MSMapPack.cpp; test/fixtures/make_msmp_fixture.py builds the unit-test
    fixture with this same function."""
    order = sorted(range(len(entries)), key=lambda k: entries[k][0])
    n = len(entries)
    index_off = 256
    data_off = index_off + 12 * n
    index = bytearray()
    data = bytearray()
    for k in order:
        key, ln = entries[k]
        index += struct.pack("<III", key, data_off + len(data), ln)
        data += blobs[k]
    total = data_off + len(data)
    hdr = bytearray(256)
    struct.pack_into("<4sHHBBBBIIIiiB", hdr, 0, b"MSMP", 1, 256, zmin, zmax, 1, 0, n, index_off, data_off,
                     int(lat * 1e6), int(lon * 1e6), default_zoom)
    nm = name.encode()[:23]
    hdr[36:36 + len(nm)] = nm
    struct.pack_into("<I", hdr, 60, total)
    for i, (r, g, b) in enumerate(pal or PAL):
        struct.pack_into("<BBBB", hdr, 64 + 4 * i, b, g, r, 0xFF)   # lv_color32_t: blue, green, red, alpha
    return bytes(hdr) + bytes(index) + bytes(data)


def build(args):
    budget = int(args.budget_mb * 1024 * 1024)
    slim = getattr(args, "style", "slim") == "slim"
    pal = PAL_SLIM if slim else PAL
    if getattr(args, "tiles_from", None):
        tiles = sorted(pack_tiles(args.tiles_from))   # zoom by zoom, the same tiles as that pack
    elif getattr(args, "bbox", None) and slim:
        tiles = plan_region_whole(args.lat, args.lon, args.bbox, args.zmin, args.zmax)
    elif getattr(args, "bbox", None):
        tiles = plan_region(args.lat, args.lon, args.bbox, args.zmin, args.zmax)
    else:
        tiles = plan(args.lat, args.lon, args.zmin, args.zmax)
    header_and_index_max = 256 + 12 * len(tiles)
    entries, blobs, used = [], [], header_and_index_max
    fonts = {}
    per_zoom = {}
    t0 = time.time()
    for i, (z, x, y) in enumerate(tiles):
        img = render_slim(z, x, y, fonts) if slim else render(z, x, y, fonts)
        if img.getextrema() == (0, 0):
            blob = b""   # empty land tile: stored as zero length, drawn as background
        else:
            blob = encode(img)
        if used + len(blob) > budget:
            print(f"budget reached at tile {i} of {len(tiles)} (z{z})")
            break
        entries.append(((z << 28) | (x << 14) | y, len(blob)))
        blobs.append(blob)
        used += len(blob)
        per_zoom[z] = per_zoom.get(z, 0) + 1
        if i % 200 == 0 and not getattr(args, "quiet", False):
            print(f"  {i}/{len(tiles)} z{z} {used/1048576:.2f} MB {time.time()-t0:.0f}s", flush=True)
        if args.preview and z == args.preview_zoom and len(blobs) <= 1:
            img.convert("RGB").save(args.preview)

    pack = pack_bytes(entries, blobs, min(per_zoom), max(per_zoom), args.lat, args.lon,
                      min(args.default_zoom, max(per_zoom)), args.name, pal)
    n = len(entries)
    with open(args.out, "wb") as f:
        f.write(pack)
    print(f"wrote {args.out}: {n} tiles, {len(pack)/1048576:.2f} MB, zooms {dict(sorted(per_zoom.items()))}", flush=True)
    if not getattr(args, "quiet", False):
        for z in sorted(per_zoom):
            print(f"  z{z}: {per_zoom[z]} tiles, ~{km_per_tile(args.lat, z) * math.sqrt(per_zoom[z]):.0f} km across")
    return {"tiles": n, "bytes": len(pack), "zooms": {str(z): c for z, c in sorted(per_zoom.items())}}


def flash(args):
    size = os.path.getsize(args.pack)
    if size > MAPS_SIZE:
        sys.exit("pack is larger than the maps partition")
    esptool = os.path.join(os.path.dirname(sys.executable), "esptool")
    subprocess.check_call([esptool, "--port", args.port, "-b", "921600", "write-flash", hex(MAPS_OFFSET), args.pack])


def main():
    ap = argparse.ArgumentParser()
    sp = ap.add_subparsers(dest="cmd", required=True)
    b = sp.add_parser("build")
    b.add_argument("--lat", type=float, required=True)
    b.add_argument("--lon", type=float, required=True)
    b.add_argument("--name", default="Map")
    b.add_argument("--zmin", type=int, default=8)
    b.add_argument("--zmax", type=int, default=14)
    b.add_argument("--default-zoom", type=int, default=13)
    b.add_argument("--budget-mb", type=float, default=6.45)
    b.add_argument("--bbox", type=lambda v: [float(t) for t in v.split(",")], help="west,south,east,north: region plan")
    b.add_argument("--style", choices=("slim", "full"), default="slim",
                   help="slim: roads, water, town names, state/county lines (default); full: also land use, buildings, rail")
    b.add_argument("--tiles-from", help="an existing .msmp: build exactly its tiles (same coverage, new style)")
    b.add_argument("--out", required=True)
    b.add_argument("--preview")
    b.add_argument("--preview-zoom", type=int, default=13)
    f = sp.add_parser("flash")
    f.add_argument("pack")
    f.add_argument("--port", required=True)
    a = ap.parse_args()
    build(a) if a.cmd == "build" else flash(a)


if __name__ == "__main__":
    main()
