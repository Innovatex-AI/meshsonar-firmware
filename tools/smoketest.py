#!/usr/bin/env python3
"""Smoke test on the connected radio: opens every page, screenshots it, and checks the radio did not reboot and that
memory stays above the limits. Usage: smoketest.py PORT OUTDIR [--pages a,b,c] [--rot 0|1|2|3]
--rot locks that rotation for the run (0/2 landscape, 1/3 portrait) and puts it back to auto at the end."""
import re
import subprocess
import sys
import time

import serial

HERE = __file__.rsplit("/", 1)[0]
PAGES = ["home", "chats", "nodes", "map", "more", "info", "wifi", "sonar", "newchat", "tools", "rfmon", "radio",
         "discover", "settings", "gps", "sensors", "notify", "update", "link"]
MIN_HEAP = 7000      # internal RAM bytes
MIN_PSRAM = 60000


def cmd(s, c, wait=1.2):
    s.reset_input_buffer()
    s.write((c + "\n").encode())
    time.sleep(wait)
    return s.read(65536).decode(errors="replace")


def stats(s):
    for _ in range(3):   # USB on the S3 drops a reply now and then; a missing reply is a fault only if it repeats
        out = cmd(s, "stats", 1.5)
        m = re.search(r"up=(\d+)s heap=(\d+) psram=(\d+).*?minheap=(\d+)", out)
        if m:
            return tuple(int(x) for x in m.groups())
    return None


def main():
    port, outdir = sys.argv[1], sys.argv[2]
    pages = PAGES
    if "--pages" in sys.argv:
        pages = sys.argv[sys.argv.index("--pages") + 1].split(",")
    s = serial.Serial(port, 115200, timeout=0.3)
    rot = sys.argv[sys.argv.index("--rot") + 1] if "--rot" in sys.argv else None
    if rot is not None:
        cmd(s, "rot " + rot, 1.5)
    first = stats(s)
    print("start", first)
    failures = []
    for p in pages:
        r = cmd(s, "page " + p, 1.5)
        if "OK" not in r:
            failures.append(f"page {p}: {r.strip()[:60]}")
            continue
        s.close()
        for _ in range(2):   # one retry: a frame can arrive a few bytes short over USB
            rc = subprocess.run([sys.executable, "-I", f"{HERE}/devconsole.py", port, "shot", f"{outdir}/{p}.png"],
                                capture_output=True, text=True)
            if rc.returncode == 0:
                break
            time.sleep(1)
        s.open()
        if rc.returncode != 0:
            failures.append(f"shot {p}: {rc.stderr.strip()[-80:]}")
        st = stats(s)
        if st is None:
            failures.append(f"after {p}: no stats reply")
            continue
        up, heap, psram, minheap = st
        if first and up < first[0]:
            failures.append(f"after {p}: REBOOTED (uptime {up}s)")
        if heap < MIN_HEAP or psram < MIN_PSRAM:
            failures.append(f"after {p}: low memory heap={heap} psram={psram}")
        print(f"{p:10s} heap={heap} psram={psram} minheap={minheap}", flush=True)
    cmd(s, "page home")
    if rot is not None:
        cmd(s, "rot auto")
    print("RESULT", "PASS" if not failures else "FAIL")
    for f in failures:
        print("  -", f)
    sys.exit(1 if failures else 0)


if __name__ == "__main__":
    main()
