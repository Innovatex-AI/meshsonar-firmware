#!/usr/bin/env python3
"""Build and publish a MeshSonar firmware release for every board: bins, ESP Web Tools manifests, update feeds and the
web flasher pages. One command keeps the website's /firmware/ current:

    ~/.venvs/inx/bin/python tools/release.py --channel stable --notes "What changed" \\
        --site ~/MeshSonar/wt/site-firmware/public/firmware

Steps: build each board's PlatformIO env (skip with --no-build), check every app image (ESP32-S3 header, app descriptor,
slot size, the MeshSonar marker carrying the version in platformio.ini), read the partition table, then write
dist/firmware/ (the folder served at <base-url>, https://meshsonar.com/firmware/):

    index.html, ewt/                         landing page: pick a board, install and keep the data, or erase
    shots/                                   screenshots for the "What's on the radio" gallery (web/flasher/shots/)
    <board>/index.html                       the same page for one board (old links: /firmware/heltec-v4-touch/)
    <board>/<channel>.json                   update feed read by the radio (MSOta)
    <board>/<channel>-update.json            ESP Web Tools manifest: bootloader + partitions + boot_app0 + app, never
                                             erases: keeps nvs, spiffs and the map, from MeshSonar or stock MeshCore
    <board>/<channel>-install.json           ESP Web Tools manifest: bootloader + partitions + boot_app0 + app (erases);
                                             the page's area picker rewrites both to add a region's pack
    <board>/partitions.json                  offset and size of the maps partition (for the area picker)
    <board>/<version>/meshsonar-<board>-<version>.bin              app image (the over-the-air file)
    <board>/<version>/meshsonar-<board>-<version>-bootloader.bin
    <board>/<version>/meshsonar-<board>-<version>-partitions.bin
    <board>/<version>/boot_app0.bin, SHA256SUMS, release.json
    maps/<region>-<basemap>.msmp, maps/index.json, maps/index.txt
                                             offline map packs for the US regions (tools/regionpacks.py, --map-dir), shared
                                             by every board: the flasher's area picker and More > Updates > Offline map.
                                             --site does NOT copy maps/: the packs are served from a folder on the server
                                             (meshsonar-infra stack/fwmaps, uploaded by scripts/deploy/fwmaps-sync.sh)

A stable release also becomes a board's beta build when beta has nothing newer, so beta radios never lag stable.
--site DIR copies dist/firmware into DIR: the current files (pages, feeds, manifests, ewt/) are replaced, older version
folders already in DIR are kept. --boards picks the boards of this release (default v4); the other boards' pages and files are not written.
The landing page always lists all boards.
"""
from __future__ import annotations

import argparse
import csv
import datetime as dt
import hashlib
import io
import json
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DEFAULT_BASE = "https://meshsonar.com/firmware/"

# Every board MeshSonar publishes. slug = folder on the site; env = PlatformIO env. marker = the board id the firmware
# embeds (src/net/MSOta.cpp ms_fw_marker, set per board by MS_FW_BOARD in platformio.ini).
BOARDS = [
    {
        "key": "v4", "slug": "heltec-v4-touch", "env": "meshsonar_heltec_v4_touch", "marker": "heltec_v4_touch",
        "name": "Heltec V4 + Expansion Kit (Touch)",
        "hw": "Heltec WiFi LoRa 32 V4 (ESP32-S3, 16 MB flash, 2 MB PSRAM) in the Heltec Expansion Kit with the touch screen.",
        "note": "",
    },
    {
        "key": "r8", "slug": "heltec-v4-r8-touch", "env": "meshsonar_heltec_v4_r8_touch", "marker": "heltec_v4_r8_touch",
        "name": "Heltec V4-R8 + Expansion Kit V2",
        "hw": "Heltec WiFi LoRa 32 V4-R8 (ESP32-S3R8, 16 MB flash, 8 MB octal PSRAM) in the Expansion Kit V2 (2.8\" touch, microSD, GNSS, buzzer).",
        "note": "Built for the R8's display, GPS and sound. From version 0.3.1, update once over USB.",
    },
    {
        "key": "tdeck", "slug": "lilygo-tdeck", "env": "meshsonar_lilygo_tdeck", "marker": "lilygo_tdeck", "test": True, "ran": "It runs on a real T-Deck Plus.",
        "usb": 0x303A, "names": ["t-deck", "tdeck", "t_deck"],   # its USB vendor id, and what firmware for it calls it
        "name": "LilyGo T-Deck and T-Deck Plus", "short": "T-Deck", "keys": "touch, keyboard, trackball",
        "facts": ["T-Deck", "T-Deck Plus", "MeshCore v1.19.0", "Not for the T-Deck Pro, Max or V2"],
        "connect": "Slide the power switch on and plug in a USB-C data cable. Hold the trackball down, press and release the "
                   "reset button on the side, then let go of the ball: the screen stays dark. Press Connect and choose "
                   "\"USB JTAG/serial debug unit\" in the list.",
        "missing": "Hold the trackball down, press and release reset, let go of the ball, and press the button again. "
                   "If the radio is not in the list, use another cable: some only charge.",
        "start": "It starts by itself. If the screen stays dark, press the reset button on the side.",
        "after": ["Pair your phone over Bluetooth. The PIN is 000000 until you change it in Settings > Phone and Wi-Fi. If the "
                  "phone knew this radio before, forget it in the phone's Bluetooth settings first.",
                  "Roll the ball to move, click it to open, hold it for more. Touch works everywhere too.",
                  "Settings > Device > Hardware check shows what the radio found: touch, keyboard, trackball, GPS, card and radio.",
                  "On Wi-Fi the radio updates itself from Settings > Device > Updates."],
        "pictures": [["home.png", "Home: clock, messages, drive"],
                     ["setup.png", "First start: country, name, path bytes, basics"],
                     ["chats.png", "Chats"],
                     ["person.png", "Message or add anyone in a channel"],
                     ["contacts.png", "Contacts and who was heard"],
                     ["map.png", "Map that fills the screen"],
                     ["packs.png", "Map packs over Wi-Fi"],
                     ["drive.png", "Wardrive without a phone"],
                     ["analyze.png", "Analyze what the radio heard"],
                     ["tools.png", "Radio tools"],
                     ["shortcuts.png", "Alt + letter shortcuts"]],
    },
    {
        "key": "m9", "slug": "thinknode-m9", "env": "meshsonar_thinknode_m9", "marker": "thinknode_m9", "test": True, "ran": "It runs on one real ThinkNode M9 so far.",
        "usb": 0x1A86, "names": ["thinknode"],
        "name": "Elecrow ThinkNode M9", "short": "ThinkNode M9", "keys": "keyboard",
        "facts": ["ThinkNode M9", "Both hardware versions", "MeshCore v1.19.0"],
        "connect": "Slide the power switch on and plug in a USB-C data cable. There is no button to hold, and the memory card can "
                   "stay in. Press Connect and choose \"USB Serial\" or \"CH340\" in the list.",
        "missing": "Windows and some Macs need the CH340 driver from the chip's maker, WCH (wch-ic.com). Install it, plug the "
                   "radio in again and press the button once more. Still not there: plug it straight into the computer, without "
                   "a hub, and try another cable: some only charge.",
        "start": "It starts by itself. If the screen stays dark, slide the power switch off and on.",
        "after": ["Pair your phone over Bluetooth. The PIN is 000000 until you change it in Settings > Phone and Wi-Fi. If the "
                  "phone knew this radio before, forget it in the phone's Bluetooth settings first.",
                  "The arrows move the orange outline, OK opens, Back goes back. The @ key opens more, like the menu of a message.",
                  "In a chat just start typing. OK sends.",
                  "Settings > Device > Hardware check shows what the radio found: keyboard, version, GPS, card and radio.",
                  "On Wi-Fi the radio updates itself from Settings > Device > Updates."],
        "pictures": [["home.png", "Lock screen"], ["write.png", "Words come up as you type"], ["map.png", "Offline map and drives"],
                     ["nodes.png", "Repeaters and rooms"], ["paths.png", "Every path a message took"], ["chats.png", "Chats"],
                     ["tools.png", "Radio tools"], ["packets.png", "Every packet it hears"], ["settings.png", "Settings"]],
    },
]

# Boards with "test" are test builds. "ran" says on both pages what real radio it has run on: keep it true. Their page (web/flasher/board.html) copies the whole radio
# before it installs, and asks for feedback. The landing page names them in its own part, "Test builds", without an install
# button: they are installed from their own page only. tools/verify_site.py checks that.
# Once a board is proven, remove "test": it then gets the same page as the Heltecs.

# ESP32-S3 flash map (partitions_meshsonar_16MB.csv): bootloader 0x0, table 0x8000; otadata and the app come from the table
OFF_BOOTLOADER, OFF_PARTITIONS = 0x0, 0x8000

# gallery screenshots: web/flasher/shots/*.png|jpg|webp, published once at /firmware/shots/ (landing and board pages)
SHOT_TYPES = {".png", ".jpg", ".jpeg", ".webp"}


def shot_files(web: Path) -> list[Path]:
    d = web / "shots"
    return sorted(p for p in d.iterdir() if p.is_file() and p.suffix.lower() in SHOT_TYPES) if d.is_dir() else []


def die(msg: str) -> None:
    print(f"release.py: {msg}", file=sys.stderr)
    sys.exit(1)


def fw_version() -> str:
    ini = (ROOT / "platformio.ini").read_text()
    found = set(re.findall(r"-D\s*MS_FW_VERSION='\"([^\"]+)\"'", ini))
    if len(found) != 1:
        die(f"expected one MS_FW_VERSION in platformio.ini, found {sorted(found)}")
    return found.pop()


def vkey(v: str):
    m = re.match(r"^(\d+)\.(\d+)\.(\d+)(?:-([A-Za-z]+)\.?(\d+)?)?$", v)
    if not m:
        die(f"version {v!r} is not X.Y.Z or X.Y.Z-tag.N")
    a, b, c, tag, n = m.groups()
    return (int(a), int(b), int(c), 1 if tag is None else 0, tag or "", int(n or 0))


def sha256(p: Path) -> str:
    h = hashlib.sha256()
    with p.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 16), b""):
            h.update(chunk)
    return h.hexdigest()


def pio_exe() -> str:
    cand = Path(sys.executable).with_name("pio")
    if cand.exists():
        return str(cand)
    found = shutil.which("pio") or shutil.which("platformio")
    if not found:
        die("PlatformIO (pio) not found; run with ~/.venvs/inx/bin/python")
    return found


def framework_dir() -> Path:
    core = Path(os.environ.get("PLATFORMIO_CORE_DIR", Path.home() / ".platformio"))
    return core / "packages" / "framework-arduinoespressif32"


def boot_app0() -> Path:
    p = framework_dir() / "tools" / "partitions" / "boot_app0.bin"
    if not p.exists():
        die(f"boot_app0.bin not found at {p}")
    return p


def partition_table(parts_bin: Path) -> dict:
    """Read the built partition table with the framework's gen_esp32part.py: name -> (offset, size)."""
    tool = framework_dir() / "tools" / "gen_esp32part.py"
    out = subprocess.run([sys.executable, str(tool), "-q", str(parts_bin)], capture_output=True, text=True)
    if out.returncode != 0:
        die(f"cannot read {parts_bin}: {out.stderr.strip()}")
    table = {}
    for row in csv.reader(io.StringIO(out.stdout)):
        if not row or row[0].strip().startswith("#") or len(row) < 5:
            continue
        name, _t, _s, off, size = [x.strip() for x in row[:5]]

        def num(x: str) -> int:
            x = x.upper()
            if x.endswith("K"):
                return int(x[:-1], 0) * 1024
            if x.endswith("M"):
                return int(x[:-1], 0) * 1024 * 1024
            return int(x, 0)
        table[name] = (num(off), num(size))
    for need in ("otadata", "app0", "app1"):
        if need not in table:
            die(f"{parts_bin}: no '{need}' partition")
    return table


def check_image(app: Path, version: str, marker: str, slot_size: int) -> None:
    data = app.read_bytes()
    if len(data) < 64 or data[0] != 0xE9:
        die(f"{app} is not an ESP32 app image")
    if int.from_bytes(data[12:14], "little") != 0x0009:
        die(f"{app} is not an ESP32-S3 image")
    if int.from_bytes(data[32:36], "little") != 0xABCD5432:
        die(f"{app} has no app descriptor")
    if len(data) > slot_size:
        die(f"{app} is {len(data)} bytes, larger than the {slot_size} byte app slot")
    found = re.findall(rb"MSFW-ID:([a-z0-9_]+):([!-:<-~]{1,23});", data)
    if found != [(marker.encode(), version.encode())]:
        die(f"{app}: firmware marker {found!r} is not ({marker}, {version}) (rebuild after changing platformio.ini)")


def manifest(name: str, version: str, parts: list[tuple[str, int]], keep_data: bool) -> dict:
    m = {
        "name": f"MeshSonar firmware ({name})",
        "version": version,
        "new_install_improv_wait_time": 0,
        "builds": [{"chipFamily": "ESP32-S3", "parts": [{"path": p, "offset": o} for p, o in parts]}],
    }
    # keep_data is ours (web/flasher/ewt/README.md): never erase, never ask. An installer still cached from before it falls
    # back to new_install_prompt_erase and asks, with "Erase device" unticked. Without either: always erases.
    if keep_data:
        m["keep_data"] = True
        m["new_install_prompt_erase"] = True
    return m


def write_json(p: Path, obj: dict) -> None:
    p.write_text(json.dumps(obj, indent=2) + "\n")


def page(template: str, base: str, only: bool, boards: list[dict], shots: list[str]) -> str:
    tests = [] if only else [{k: b[k] for k in ("slug", "name", "short", "ran", "facts")} for b in BOARDS if b.get("test")]
    cfg = {"base": base, "only": only,
           "boards": [{k: b[k] for k in ("slug", "name", "hw", "note")} for b in boards],
           "tests": tests, "shots": shots}
    out = template.replace('/*MS_CONFIG*/{"base":"./","only":false,"boards":[],"tests":[]}', json.dumps(cfg))
    out = out.replace("/*MS_EWT*/", base)
    if "/*MS_" in out:
        die("web/flasher/index.html placeholders changed; update page() in release.py")
    return out


def test_page(template: str, b: dict) -> str:
    keys = ("usb", "names", "slug", "name", "short", "ran", "keys", "facts", "connect", "missing", "start", "after", "pictures")
    cfg = json.dumps({"base": "../", "board": {k: b[k] for k in keys}}).replace("</", "<\\/")
    if template.count("/*MS_BOARD*/{}") != 1:
        die("web/flasher/board.html changed; update test_page() in release.py")
    return template.replace("/*MS_BOARD*/{}", cfg)


def release_board(b: dict, a, version: str, notes: str, base: str, out_root: Path, released: str) -> None:
    build_dir = ROOT / ".pio" / "build" / b["env"]
    app, boot, parts = build_dir / "firmware.bin", build_dir / "bootloader.bin", build_dir / "partitions.bin"
    for p in (app, boot, parts):
        if not p.exists():
            die(f"missing {p} (build {b['env']} first)")
    table = partition_table(parts)
    off_otadata, off_app = table["otadata"][0], table["app0"][0]
    check_image(app, version, b["marker"], min(table["app0"][1], table["app1"][1]))

    out = out_root / b["slug"]
    vdir = out / version
    vdir.mkdir(parents=True, exist_ok=True)
    stem = f"meshsonar-{b['slug']}-{version}"
    app_name = f"{stem}.bin"
    files = {app_name: app, f"{stem}-bootloader.bin": boot, f"{stem}-partitions.bin": parts, "boot_app0.bin": boot_app0()}
    for name, src in files.items():
        shutil.copyfile(src, vdir / name)
    sums = {name: sha256(vdir / name) for name in files}
    (vdir / "SHA256SUMS").write_text("".join(f"{h}  {n}\n" for n, h in sums.items()))

    feed_path = out / f"{a.channel}.json"
    prev_build = 0
    if feed_path.exists():
        try:
            prev_build = int(json.loads(feed_path.read_text()).get("build", 0))
        except (ValueError, json.JSONDecodeError):
            prev_build = 0
    feed = {
        "channel": a.channel,
        "version": version,
        "build": a.build if a.build is not None else prev_build + 1,
        "board": b["slug"].replace("-", "_"),
        "url": f"{base}{b['slug']}/{version}/{app_name}",
        "size": (vdir / app_name).stat().st_size,
        "sha256": sums[app_name],
        "notes": notes,
        "min_version": a.min_version,
        "released": released,
        "flasher": f"{base}{b['slug']}/",
    }
    write_json(vdir / "release.json", {**feed, "env": b["env"],
                                       "partitions": {k: {"offset": hex(v[0]), "size": hex(v[1])} for k, v in table.items()},
                                       "files": {n: {"size": (vdir / n).stat().st_size, "sha256": h} for n, h in sums.items()}})

    # offline base map (MSMP pack) written into the 'maps' partition by the static manifests (no area picked on the
    # page, or a page without scripts), so the map works on first boot without Wi-Fi. The pack is in the shared
    # /firmware/maps/ folder (publish_maps); the page's area picker swaps it for the owner's region.
    map_parts = []
    mp = a.default_pack
    if mp:
        if "maps" not in table:
            die(f"{b['env']}: partition table has no 'maps' partition")
        if mp.stat().st_size > table["maps"][1]:
            die(f"{mp}: {mp.stat().st_size} bytes does not fit the maps partition ({table['maps'][1]})")
        map_parts = [(f"../maps/{mp.name}", table["maps"][0])]
        print(f"== {b['slug']}: default map pack {mp.name} ({mp.stat().st_size} bytes) at {hex(table['maps'][0])}")
    write_json(out / "partitions.json", {"maps": {"offset": table["maps"][0], "size": table["maps"][1]}} if "maps" in table else {})

    def publish(channel: str) -> None:
        write_json(out / f"{channel}.json", {**feed, "channel": channel})
        # Keeping the data writes the same firmware parts as a fresh install, without the erase: nvs and spiffs are at the
        # same offsets in MeshSonar and stock MeshCore (tools/check_store.py), so the identity, contacts, channels and
        # settings stay whichever of the two the radio runs. --layout-update (a release that moves the maps partition) also
        # writes the default map pack.
        upd = [(f"{version}/{stem}-bootloader.bin", OFF_BOOTLOADER), (f"{version}/{stem}-partitions.bin", OFF_PARTITIONS),
               (f"{version}/boot_app0.bin", off_otadata), (f"{version}/{app_name}", off_app)] + \
              (map_parts if a.layout_update else [])
        write_json(out / f"{channel}-update.json", manifest(b["name"], version, upd, True))
        write_json(out / f"{channel}-install.json",
                   manifest(b["name"], version, [(f"{version}/{stem}-bootloader.bin", OFF_BOOTLOADER),
                                                 (f"{version}/{stem}-partitions.bin", OFF_PARTITIONS),
                                                 (f"{version}/boot_app0.bin", off_otadata),
                                                 (f"{version}/{app_name}", off_app)] + map_parts, False))
        print(f"== {b['slug']} {channel}: {version} build {feed['build']}  {feed['size']} bytes  sha256 {feed['sha256']}")

    publish(a.channel)
    if a.channel == "stable":
        beta = out / "beta.json"
        bv = None
        if beta.exists():
            try:
                bv = json.loads(beta.read_text()).get("version")
            except json.JSONDecodeError:
                bv = None
        if not bv or vkey(bv) <= vkey(version):
            publish("beta")


def publish_maps(a, out_root: Path) -> Path | None:
    """Copy the region packs and their catalog (tools/regionpacks.py) to <out>/maps/ and return the default pack."""
    maps = out_root / "maps"
    default = None
    if a.map_dir:
        src = Path(a.map_dir).expanduser()
        idx = src / "index.json"
        if not idx.exists() or not (src / "index.txt").exists():
            die(f"{src}: no index.json / index.txt (run tools/regionpacks.py catalog --out {src})")
        cat = json.loads(idx.read_text())
        maps.mkdir(parents=True, exist_ok=True)
        for r in cat["regions"]:
            p = src / r["file"]
            if not p.exists() or p.stat().st_size != r["size"] or sha256(p) != r["sha256"]:
                die(f"{p}: missing or does not match index.json (rerun regionpacks.py catalog)")
            if p.read_bytes()[:4] != b"MSMP":
                die(f"{p}: not a MeshSonar map pack (MSMP header)")
            d = maps / p.name
            if not d.exists() or d.stat().st_size != p.stat().st_size:
                shutil.copyfile(p, d)
        shutil.copyfile(idx, maps / "index.json")
        shutil.copyfile(src / "index.txt", maps / "index.txt")
        mb = sum(r["size"] for r in cat["regions"]) / 1048576
        print(f"== maps: {len(cat['regions'])} region packs ({mb:.0f} MB) -> {maps}")
        hit = [r for r in cat["regions"] if r["slug"] == a.default_region]
        if a.default_region and not hit:
            die(f"--default-region {a.default_region}: no such pack in {src}")
        if hit:
            default = maps / hit[0]["file"]
    if default is None and a.map_pack:
        mp = Path(a.map_pack)
        if mp.read_bytes()[:4] != b"MSMP":
            die(f"{mp}: not a MeshSonar map pack (MSMP header)")
        maps.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(mp, maps / mp.name)
        default = maps / mp.name
    return default


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--channel", choices=["stable", "beta"], default="beta")
    ap.add_argument("--notes", default="")
    ap.add_argument("--notes-file")
    ap.add_argument("--min-version", default="", help="oldest firmware that may update to this one over Wi-Fi")
    ap.add_argument("--layout-update", action="store_true", help="the flash layout changed: Update also writes bootloader, partition table and the default map pack (keeps nvs and spiffs)")
    ap.add_argument("--build", type=int, help="build number (default: previous build in this channel + 1)")
    ap.add_argument("--boards", default="v4", help="comma list of board keys (v4,r8; default %(default)s: the R8 files stay as they are until a build has run on an R8)")
    ap.add_argument("--no-build", action="store_true", help="use the existing .pio builds")
    ap.add_argument("--base-url", default=DEFAULT_BASE, help="where dist/firmware is served (default %(default)s)")
    ap.add_argument("--dist", default=str(ROOT / "dist"))
    ap.add_argument("--map-pack", default="",
                    help="MSMP base map for the static manifests when --map-dir has none (default: none, the page asks for an area)")
    ap.add_argument("--map-dir", default=str(ROOT / "dist" / "maps") if (ROOT / "dist" / "maps" / "index.json").exists() else "",
                    help="region packs + index.json/index.txt from tools/regionpacks.py ('' = none; default %(default)s)")
    ap.add_argument("--default-region", default="", help="region pack in the static manifests (default: none, the page asks for an area)")
    ap.add_argument("--site", help="copy dist/firmware here (the website's public/firmware)")
    a = ap.parse_args()

    keys = [k.strip() for k in a.boards.split(",") if k.strip()]
    chosen = [b for b in BOARDS if b["key"] in keys]
    if len(chosen) != len(keys):
        die(f"unknown board in --boards {a.boards!r}; known: {', '.join(b['key'] for b in BOARDS)}")
    version = fw_version()
    vkey(version)
    if a.min_version:
        vkey(a.min_version)
    base = a.base_url if a.base_url.endswith("/") else a.base_url + "/"
    notes = Path(a.notes_file).read_text().strip() if a.notes_file else a.notes.strip()

    if not a.no_build:
        cmd = [pio_exe(), "run"] + sum((["-e", b["env"]] for b in chosen), [])
        print(f"== building {version}: {' '.join(cmd[1:])}")
        if subprocess.run(cmd, cwd=ROOT).returncode != 0:
            die("build failed")

    out_root = Path(a.dist) / "firmware"
    out_root.mkdir(parents=True, exist_ok=True)
    released = dt.datetime.now(dt.timezone.utc).replace(microsecond=0).isoformat().replace("+00:00", "Z")
    a.default_pack = publish_maps(a, out_root)
    for b in chosen:                               # a board can have its own words: docs/release-notes/<version>-<slug>.txt
        own_notes = ROOT / "docs" / "release-notes" / f"{version}-{b['slug']}.txt"
        release_board(b, a, version, own_notes.read_text().strip() if own_notes.exists() else notes, base, out_root, released)

    # pages: landing (all boards) + one page per board, ESP Web Tools once at /firmware/ewt/
    web = ROOT / "web" / "flasher"
    template = (web / "index.html").read_text()
    shots = shot_files(web)
    names = [p.name for p in shots]
    (out_root / "index.html").write_text(page(template, "", False, [b for b in BOARDS if not b.get("test")], names))
    for b in chosen:                               # a board that is not in this release keeps its live page and files
        (out_root / b["slug"]).mkdir(parents=True, exist_ok=True)
        own = (test_page((web / "board.html").read_text(), b) if b.get("test") else page(template, "../", True, [b], names))
        (out_root / b["slug"] / "index.html").write_text(own)
        pics = web / "shots" / b["slug"]
        if b.get("test"):
            missing = [p[0] for p in b["pictures"] if not (pics / p[0]).exists()]
            if missing:
                die(f"{pics}: no {', '.join(missing)}")
            shutil.copytree(pics, out_root / b["slug"] / "shots", dirs_exist_ok=True)
        stale = out_root / b["slug"] / "ewt"      # the first release kept a copy per board
        if stale.exists():
            shutil.rmtree(stale)
    tools = ["ewt", "esptool", "safe"]             # served once for all boards
    for t in tools:
        if (out_root / t).exists():
            shutil.rmtree(out_root / t)
        shutil.copytree(web / t, out_root / t)
    if (out_root / "shots").exists():
        shutil.rmtree(out_root / "shots")
    if shots:
        (out_root / "shots").mkdir()
        for p in shots:
            shutil.copyfile(p, out_root / "shots" / p.name)
    kb = sum(p.stat().st_size for p in shots) // 1024
    print(f"== gallery: {len(shots)} screenshots ({kb} KB): {', '.join(names) or 'none (the gallery hides itself)'}")
    print(f"== wrote {out_root}  (landing {base})")

    if a.site:
        site = Path(a.site).expanduser()
        site.mkdir(parents=True, exist_ok=True)

        def sync(src: Path, dst: Path) -> None:
            dst.mkdir(parents=True, exist_ok=True)
            for item in src.iterdir():
                d = dst / item.name
                if src == out_root and item.name == "maps":
                    continue                        # map packs live on the server, not in the site repo (Andy, Nov 29 2026)
                if item.is_dir():
                    if item.name in ("ewt", "esptool", "safe", "shots") or re.match(r"^\d+\.\d+\.\d+", item.name):
                        if d.exists():
                            shutil.rmtree(d)        # the current copy of ewt/ or of this version folder
                        shutil.copytree(item, d)
                    else:
                        sync(item, d)               # a board folder: older version folders in DIR stay
                else:
                    shutil.copyfile(item, d)
        sync(out_root, site)
        for b in BOARDS:
            stale = site / b["slug"] / "ewt"
            if stale.exists():
                shutil.rmtree(stale)
        print(f"== copied to {site}")


if __name__ == "__main__":
    main()
