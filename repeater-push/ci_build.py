#!/usr/bin/env python3
"""Build repeater firmware with stats push for every board in a MeshCore source tree, one shard of it, and pack what
meshsonar.com/firmware/repeater/ needs. Runs in .github/workflows/repeaters.yml.

    ci_build.py list  <meshcore-dir> <repeater|observer>
    ci_build.py build <meshcore-dir> <repeater|observer> <version> <shard> <shards> <out-dir>

Per env: out/<env>/build.json and the files it names. ESP32: bootloader, partitions, boot_app0 and app, each with its
offset, so the page can install without touching the settings. nRF52: the DFU .zip and the .uf2. Others: .uf2, .bin, .hex.
A board that does not build is left out and named in failed-<flavor>-<shard>.txt."""
import csv
import datetime
import hashlib
import io
import json
import os
import pathlib
import re
import shutil
import subprocess
import sys

# CFG_DEBUG stays: the nRF52 framework does not compile without it, and its boards set it to 0
UNDEBUG = ("MESH_DEBUG BLE_DEBUG_LOGGING WIFI_DEBUG_LOGGING BRIDGE_DEBUG GPS_NMEA_DEBUG CORE_DEBUG_LEVEL ESPNOW_DEBUG_LOGGING "
           "DEBUG_RP2040_WIRE DEBUG_RP2040_SPI DEBUG_RP2040_CORE DEBUG_RP2040_PORT RADIOLIB_DEBUG_SPI "
           "RADIOLIB_DEBUG_BASIC RADIOLIB_DEBUG_PROTOCOL").split()
WANT = {"repeater": re.compile(r"repeater(_ethernet)?$", re.I), "observer": re.compile(r"repeater_observer_mqtt$", re.I)}


def config(src):
    return {s[4:]: dict(o) for s, o in json.loads(subprocess.check_output(["pio", "project", "config", "--json-output"], cwd=src)) if s.startswith("env:")}


def platform(opts):
    m = re.search(r"(ESP32|NRF52|STM32|RP2040)_PLATFORM", " ".join(map(str, opts.get("build_flags", []))))
    return m.group(1).lower() if m else "unknown"


def envs(cfg, flavor):
    return sorted((e for e in cfg if WANT[flavor].search(e) and "logging" not in e), key=str.lower)


def partitions(path, tool):
    out = subprocess.check_output([sys.executable, str(tool), "-q", str(path)], text=True)
    unit = lambda x: int(x[:-1], 0) * (1024 if x[-1] in "Kk" else 1048576) if x[-1] in "KkMm" else int(x, 0)
    return {r[0].strip(): [unit(r[3].strip()), unit(r[4].strip())] for r in csv.reader(io.StringIO(out)) if len(r) > 4 and not r[0].startswith("#")}


def pack(src, env, opts, version, flavor, commit, out):
    b, plat, core = src / ".pio/build" / env, platform(opts), pathlib.Path.home() / ".platformio/packages"
    dst = out / env
    dst.mkdir(parents=True, exist_ok=True)
    stem = f"{env}-{version}"
    files = []

    def add(p, name, kind, offset=None):
        shutil.copyfile(p, dst / name)
        d = (dst / name).read_bytes()
        files.append({"kind": kind, "name": name, "size": len(d), "sha256": hashlib.sha256(d).hexdigest(), **({} if offset is None else {"offset": offset})})

    info = {"env": env, "flavor": flavor, "platform": plat, "version": version, "meshcore": commit, "board": opts.get("board", "")}
    if plat == "esp32":
        fw = next(p for p in core.glob("framework-arduinoespressif32*") if (p / "tools/partitions/boot_app0.bin").exists())
        table = partitions(b / "partitions.bin", fw / "tools/gen_esp32part.py")
        # the chip id in the image header: 0 ESP32, 2 S2, 5 C3, 9 S3, 13 C6
        chip = int.from_bytes((b / "firmware.bin").read_bytes()[12:14], "little")
        info |= {"chip": {0: "ESP32", 2: "ESP32-S2", 5: "ESP32-C3", 9: "ESP32-S3", 13: "ESP32-C6"}[chip], "partitions": table}
        add(b / "bootloader.bin", f"{stem}-bootloader.bin", "bootloader", 0x1000 if chip in (0, 2) else 0)
        add(b / "partitions.bin", f"{stem}-partitions.bin", "partitions", 0x8000)
        if "otadata" in table:
            add(fw / "tools/partitions/boot_app0.bin", f"{stem}-boot_app0.bin", "otadata", table["otadata"][0])
        app = next(v for k, v in table.items() if k in ("app0", "factory", "ota_0"))
        size = (b / "firmware.bin").stat().st_size
        if size > app[1]:
            raise RuntimeError(f"{size} bytes does not fit the {app[1]} byte app slot")
        add(b / "firmware.bin", f"{stem}.bin", "app", app[0])
    elif plat == "nrf52":
        subprocess.run([sys.executable, "bin/uf2conv/uf2conv.py", str(b / "firmware.hex"), "-c", "-o", str(b / "firmware.uf2"), "-f", "0xADA52840"], cwd=src, check=True, stdout=subprocess.DEVNULL)
        add(b / "firmware.zip", f"{stem}.zip", "dfu")
        add(b / "firmware.uf2", f"{stem}.uf2", "uf2")
    else:
        for ext in ("uf2", "bin", "hex"):
            if (b / f"firmware.{ext}").exists():
                add(b / f"firmware.{ext}", f"{stem}.{ext}", ext)
    if not files:
        raise RuntimeError("no files")
    info["files"] = files
    (dst / "build.json").write_text(json.dumps(info, indent=1) + "\n")


def main():
    cmd, src, flavor = sys.argv[1], pathlib.Path(sys.argv[2]).resolve(), sys.argv[3]
    cfg = config(src)
    todo = envs(cfg, flavor)
    if cmd == "list":
        return print("\n".join(todo))
    version, shard, shards, out = sys.argv[4], int(sys.argv[5]), int(sys.argv[6]), pathlib.Path(sys.argv[7]).resolve()
    out.mkdir(parents=True, exist_ok=True)
    todo.sort(key=lambda e: (platform(cfg[e]), e.lower()))          # one shard, as few toolchains as possible
    size = -(-len(todo) // shards)
    commit = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=src, text=True).strip()
    date = datetime.date.today().strftime("%d-%b-%Y")
    os.environ["PLATFORMIO_BUILD_FLAGS"] = " ".join(["-D WITH_STATS_PUSH", f"-DFIRMWARE_BUILD_DATE='\"{date}\"'", f"-DFIRMWARE_VERSION='\"{version}\"'"] + [f"-U{d}" for d in UNDEBUG])
    failed = []
    for env in todo[shard * size:(shard + 1) * size]:
        print(f"::group::{env}", flush=True)
        try:
            log = subprocess.run(["pio", "run", "-e", env], cwd=src, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
            print(log.stdout[-3000:])
            log.check_returncode()
            pack(src, env, cfg[env], version, flavor, commit, out)
        except Exception as e:
            failed.append(f"{env}: {e}")
        print("::endgroup::", flush=True)
        shutil.rmtree(src / ".pio/build" / env, ignore_errors=True)
        if failed and failed[-1].startswith(env + ":"):
            print(f"::warning::{failed[-1]}")
    if failed:
        (out / f"failed-{flavor}-{shard}.txt").write_text("\n".join(failed) + "\n")


if __name__ == "__main__":
    main()
