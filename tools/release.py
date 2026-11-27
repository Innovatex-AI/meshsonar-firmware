#!/usr/bin/env python3
"""Build a MeshSonar firmware release: bins, ESP Web Tools manifests, the update feed and the web flasher.

    ~/.venvs/inx/bin/python tools/release.py --channel beta --notes "What changed"
    ~/.venvs/inx/bin/python tools/release.py --channel stable --notes-file notes.txt --site ~/MeshSonar/<site worktree>/public/firmware/heltec-v4-touch

Steps: build with PlatformIO (skip with --no-build), check the firmware carries the MeshSonar marker for the version in
platformio.ini, then write dist/heltec-v4-touch/ (the folder that is served at <base-url>):

    index.html, ewt/                         web flasher (web/flasher) + ESP Web Tools
    <channel>.json                           update feed read by the radio (MSOta)
    <channel>-update.json                    ESP Web Tools manifest: boot_app0 + app (keeps nvs, spiffs, maps)
    <channel>-install.json                   ESP Web Tools manifest: bootloader + partitions + boot_app0 + app (erases)
    <version>/meshsonar-heltec-v4-touch-<version>.bin            app image (the OTA file)
    <version>/meshsonar-heltec-v4-touch-<version>-bootloader.bin
    <version>/meshsonar-heltec-v4-touch-<version>-partitions.bin
    <version>/boot_app0.bin
    <version>/SHA256SUMS, <version>/release.json

A stable release also becomes the beta channel's build when beta has nothing newer, so beta radios never lag stable.
--site DIR copies the served folder into DIR (older version folders there are kept).
"""
from __future__ import annotations

import argparse
import datetime as dt
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
ENV = "meshsonar_heltec_v4_touch"
BOARD = "heltec_v4_touch"
SLUG = "heltec-v4-touch"
DEFAULT_BASE = f"https://meshsonar.com/firmware/{SLUG}/"
# ESP32-S3 flash map (partitions_meshsonar_16MB.csv): bootloader 0x0, table 0x8000, otadata 0xe000, app0 0x10000
OFF_BOOTLOADER, OFF_PARTITIONS, OFF_OTADATA, OFF_APP = 0x0, 0x8000, 0xE000, 0x10000
APP_SLOT_SIZE = 0x300000


def die(msg: str) -> None:
    print(f"release.py: {msg}", file=sys.stderr)
    sys.exit(1)


def fw_version() -> str:
    ini = (ROOT / "platformio.ini").read_text()
    m = re.search(r"-D\s*MS_FW_VERSION='\"([^\"]+)\"'", ini)
    if not m:
        die("MS_FW_VERSION not found in platformio.ini")
    return m.group(1)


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


def boot_app0() -> Path:
    core = Path(os.environ.get("PLATFORMIO_CORE_DIR", Path.home() / ".platformio"))
    p = core / "packages" / "framework-arduinoespressif32" / "tools" / "partitions" / "boot_app0.bin"
    if not p.exists():
        die(f"boot_app0.bin not found at {p}")
    return p


def check_image(app: Path, version: str) -> None:
    data = app.read_bytes()
    if len(data) < 64 or data[0] != 0xE9:
        die(f"{app} is not an ESP32 app image")
    if int.from_bytes(data[12:14], "little") != 0x0009:
        die(f"{app} is not an ESP32-S3 image")
    if int.from_bytes(data[32:36], "little") != 0xABCD5432:
        die(f"{app} has no app descriptor")
    if len(data) > APP_SLOT_SIZE:
        die(f"{app} is {len(data)} bytes, larger than the 3 MB app slot")
    markers = re.findall(rb"MSFW-ID:" + BOARD.encode() + rb":([!-:<-~]{1,23});", data)
    if markers != [version.encode()]:
        die(f"firmware marker {markers!r} does not match version {version} (rebuild after changing platformio.ini)")


def manifest(version: str, channel: str, parts: list[tuple[str, int]], erase_prompt: bool) -> dict:
    m = {
        "name": "MeshSonar firmware (Heltec V4 touch)",
        "version": version,
        "new_install_improv_wait_time": 0,
        "builds": [{"chipFamily": "ESP32-S3", "parts": [{"path": p, "offset": o} for p, o in parts]}],
    }
    # update: ESP Web Tools asks "Erase device?" (unticked = keep data); fresh install: always erases
    if erase_prompt:
        m["new_install_prompt_erase"] = True
    return m


def write_json(p: Path, obj: dict) -> None:
    p.write_text(json.dumps(obj, indent=2) + "\n")


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--channel", choices=["stable", "beta"], default="beta")
    ap.add_argument("--notes", default="")
    ap.add_argument("--notes-file")
    ap.add_argument("--min-version", default="", help="oldest firmware that may update to this one over Wi-Fi")
    ap.add_argument("--build", type=int, help="build number (default: previous build in this channel + 1)")
    ap.add_argument("--no-build", action="store_true", help="use the existing .pio build")
    ap.add_argument("--base-url", default=DEFAULT_BASE)
    ap.add_argument("--dist", default=str(ROOT / "dist"))
    ap.add_argument("--site", help="copy the served folder here (e.g. <website>/public/firmware/heltec-v4-touch)")
    a = ap.parse_args()

    version = fw_version()
    vkey(version)
    base = a.base_url if a.base_url.endswith("/") else a.base_url + "/"
    notes = Path(a.notes_file).read_text().strip() if a.notes_file else a.notes.strip()
    if a.min_version:
        vkey(a.min_version)

    if not a.no_build:
        print(f"== building {ENV} ({version})")
        r = subprocess.run([pio_exe(), "run", "-e", ENV], cwd=ROOT)
        if r.returncode != 0:
            die("build failed")

    build_dir = ROOT / ".pio" / "build" / ENV
    app, boot, parts = build_dir / "firmware.bin", build_dir / "bootloader.bin", build_dir / "partitions.bin"
    for p in (app, boot, parts):
        if not p.exists():
            die(f"missing {p} (build first)")
    check_image(app, version)

    out = Path(a.dist) / SLUG
    vdir = out / version
    vdir.mkdir(parents=True, exist_ok=True)
    stem = f"meshsonar-{SLUG}-{version}"
    files = {
        f"{stem}.bin": app,
        f"{stem}-bootloader.bin": boot,
        f"{stem}-partitions.bin": parts,
        "boot_app0.bin": boot_app0(),
    }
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
    build = a.build if a.build is not None else prev_build + 1
    released = dt.datetime.now(dt.timezone.utc).replace(microsecond=0).isoformat().replace("+00:00", "Z")
    app_name = f"{stem}.bin"
    feed = {
        "channel": a.channel,
        "version": version,
        "build": build,
        "board": BOARD,
        "url": f"{base}{version}/{app_name}",
        "size": (vdir / app_name).stat().st_size,
        "sha256": sums[app_name],
        "notes": notes,
        "min_version": a.min_version,
        "released": released,
        "flasher": base,
    }
    write_json(vdir / "release.json", {**feed, "files": {n: {"size": (vdir / n).stat().st_size, "sha256": h} for n, h in sums.items()}})

    def publish(channel: str) -> None:
        f = {**feed, "channel": channel}
        write_json(out / f"{channel}.json", f)
        write_json(out / f"{channel}-update.json",
                   manifest(version, channel, [(f"{version}/boot_app0.bin", OFF_OTADATA), (f"{version}/{app_name}", OFF_APP)], True))
        write_json(out / f"{channel}-install.json",
                   manifest(version, channel, [(f"{version}/{stem}-bootloader.bin", OFF_BOOTLOADER),
                                               (f"{version}/{stem}-partitions.bin", OFF_PARTITIONS),
                                               (f"{version}/boot_app0.bin", OFF_OTADATA),
                                               (f"{version}/{app_name}", OFF_APP)], False))
        print(f"== {channel}: {version} build {f['build']}")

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
    elif not (out / "stable.json").exists():
        print("== note: no stable release yet; the flasher's Stable choice shows 'No stable release yet'")

    # web flasher
    web = ROOT / "web" / "flasher"
    shutil.copyfile(web / "index.html", out / "index.html")
    if (out / "ewt").exists():
        shutil.rmtree(out / "ewt")
    shutil.copytree(web / "ewt", out / "ewt")

    print(f"== wrote {out}")
    print(f"   feed  {base}{a.channel}.json")
    print(f"   app   {feed['url']}  {feed['size']} bytes  sha256 {feed['sha256']}")

    if a.site:
        site = Path(a.site).expanduser()
        site.mkdir(parents=True, exist_ok=True)
        for item in out.iterdir():
            dst = site / item.name
            if item.is_dir():
                if dst.exists():
                    shutil.rmtree(dst)
                shutil.copytree(item, dst)
            else:
                shutil.copyfile(item, dst)
        print(f"== copied to {site}")


if __name__ == "__main__":
    main()
