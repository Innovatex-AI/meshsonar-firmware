#!/usr/bin/env python3
"""The memory card pack: every map pack in the folders the T-Deck reads, as one zip.

    python3 tools/cardpack.py OUT.zip [--dir FOLDER]

Takes the maps the website serves now (index.json), checks each against its SHA-256, writes the zip, opens it again and
compares every file. --dir keeps the maps between runs. The same maps give the same bytes. Run it after every new map set
and put the zip in a GitHub release. The radio finds maps by themselves; index.txt beside them holds the exact area of each.
"""
import argparse, concurrent.futures as cf, hashlib, json, tempfile, time, urllib.request, zipfile
from pathlib import Path

SITE = "https://meshsonar.com/firmware/maps/"
README = '''MESHSONAR MEMORY CARD PACK
All 211 offline maps for the LilyGo T-Deck and T-Deck Plus with MeshSonar firmware 2.5.0 or newer.

1. Use a microSD card in FAT32 format. Cards of 32 GB and smaller usually are. Needs 1 GB free.
2. Unzip this file on your computer.
3. Copy the folder "meshsonar" to the top level of the card, not into another folder.
   A "meshsonar" folder is already on the card? Then copy only the files inside "maps" into its
   "maps" folder. On a Mac never choose Replace for the whole folder: it deletes your saved drives.
4. Check the path. One map must sit exactly here:
      Windows   E:\\meshsonar\\maps\\cmh-20261108-slim.msmp     (E: is your card)
      Mac       /Volumes/YOUR CARD/meshsonar/maps/cmh-20261108-slim.msmp
5. Eject the card. Turn the T-Deck off, put the card in, turn it on.
6. Open Map > layers > Map packs. Every map is listed. Leave "Choose by where you are" on and
   the T-Deck opens the right map as you travel, with no Wi-Fi.

Do not rename the map files, and keep index.txt beside them: it holds the area of each map. 
Newer maps come over Wi-Fi: Map packs > Update.

The T-Deck makes these folders itself when it needs them:
   meshsonar/drives     your drives, CSV and GPX
   meshsonar/messages   messages, when switched on in Tools > Files
   meshsonar/packets    packets heard, when switched on in Tools > Files
   meshsonar/backup     settings, contacts and channels. Channel keys are in it: keep the card
                        private. The radio's own private key is not in it.
   meshsonar/voice      voice notes
   meshsonar/shots      screenshots

Map data (c) OpenStreetMap contributors, ODbL. https://www.openstreetmap.org/copyright
Help: https://meshsonar.com/support
'''


def get(url: str) -> bytes:
    for n in range(4):
        try:
            with urllib.request.urlopen(urllib.request.Request(url, headers={"User-Agent": "curl/8"}), timeout=60) as r:
                return r.read()
        except OSError:
            if n == 3:
                raise
            time.sleep(2 ** n)


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("out")
    ap.add_argument("--dir")
    a = ap.parse_args()
    d = Path(a.dir or tempfile.mkdtemp())
    d.mkdir(parents=True, exist_ok=True)
    idx = json.loads(get(SITE + "index.json"))
    packs = sorted(idx["regions"], key=lambda r: r["file"])

    def fetch(r: dict) -> None:
        p = d / r["file"]
        if p.exists() and hashlib.sha256(p.read_bytes()).hexdigest() == r["sha256"]:
            return
        b = get(SITE + r["file"])
        if hashlib.sha256(b).hexdigest() != r["sha256"]:
            raise SystemExit(f"{r['file']}: SHA-256 differs")
        p.write_bytes(b)

    with cf.ThreadPoolExecutor(8) as ex:
        list(ex.map(fetch, packs))
    day = idx["basemap"]
    when = (int(day[:4]), int(day[4:6]), int(day[6:]), 12, 0, 0)
    readme = README.replace("211", str(len(packs))).replace("cmh-20261108-slim.msmp", next(r["file"] for r in packs if r["slug"] == "cmh"))
    with zipfile.ZipFile(a.out, "w", zipfile.ZIP_STORED) as z:          # the maps are packed already
        def put(name: str, data: bytes) -> None:
            i = zipfile.ZipInfo(name, when)
            i.external_attr, i.create_system = 0o644 << 16, 3
            z.writestr(i, data)
        put("READ ME FIRST.txt", readme.replace("\n", "\r\n").encode())
        put("meshsonar/maps/index.txt", get(SITE + "index.txt"))
        for r in packs:
            put("meshsonar/maps/" + r["file"], (d / r["file"]).read_bytes())
    with zipfile.ZipFile(a.out) as z:
        for r in packs:
            if hashlib.sha256(z.read("meshsonar/maps/" + r["file"])).hexdigest() != r["sha256"]:
                raise SystemExit(f"{r['file']}: wrong in the zip")
    p = Path(a.out)
    print(f"{p}  {len(packs)} maps  {p.stat().st_size} bytes  sha256 {hashlib.sha256(p.read_bytes()).hexdigest()}")


if __name__ == "__main__":
    main()
