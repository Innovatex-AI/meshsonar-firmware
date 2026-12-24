#!/usr/bin/env python3
"""Real-radio test: does a Heltec V4 keep its identity, contacts, channels and radio settings when it moves between
MeshSonar and stock MeshCore? The radio ends exactly as it started.

    switchtest.py check   --ours DIR --stock-merged BIN --stock-app BIN [--first-copy BIN --first-sha HEX]
    switchtest.py run     PORT --work DIR (the same options)
    switchtest.py restore PORT --work DIR          only if a run was cut off: writes the saved copy back

`check` needs no radio. `run`:
  1. saves the whole 16 MB flash to DIR/before.bin and compares it with the radio
  2. MeshCore merged image, not erased                      (its flasher, first install)
  3. MeshSonar as "Install and keep my data" writes it
  4. MeshCore app image only                                (its flasher, update)
  5. MeshSonar as in 3
  6. writes DIR/before.bin back, whatever happened before, and compares it with the radio
After each of 2 to 5 the firmware starts and answers over USB, then the stored data is read and compared with 1.
MeshCore must be the USB companion build. DIR holds the radio's private key: keep it off shared folders.
--ours is a release folder (<board>/<version>/ from tools/release.py). The radio is only on the air while a firmware is
starting (about two minutes in all) and stays in the bootloader the rest of the time. A message that arrives in those two
minutes is not kept, because the flash goes back to the copy from the start.
"""
import argparse, glob, hashlib, json, os, re, select, shlex, struct, subprocess, sys, termios, time
from pathlib import Path

FLASH = 0x1000000
SPIFFS_OFF, SPIFFS_SIZE = 0xC90000, 0x360000
PAGE, BLOCK = 256, 4096


# ---- stored data
def spiffs_files(img: bytes) -> dict:
    """The files in a SPIFFS partition (ESP-IDF settings: 256-byte pages, 4 KB blocks, 4 metadata bytes)."""
    data, heads = {}, {}
    for p in range(len(img) // PAGE):
        if p % (BLOCK // PAGE) == 0:
            continue                                              # the block's lookup page
        pg = img[p * PAGE:(p + 1) * PAGE]
        oid, span, flags = struct.unpack_from("<HHB", pg)
        if oid in (0, 0xFFFF) or flags & 0x03 or not flags & 0x80:   # free, not finished, or deleted
            continue
        if oid & 0x8000:
            if span == 0 and flags & 0x40:                        # index header of a file that is not being deleted
                size, = struct.unpack_from("<I", pg, 8)
                name = pg[13:45].split(b"\0")[0].decode("utf-8", "replace")
                heads.setdefault(oid & 0x7FFF, []).append((name, 0 if size == 0xFFFFFFFF else size))
        else:
            data.setdefault(oid, {}).setdefault(span, []).append(pg[5:])
    out = {}
    for oid, hs in heads.items():
        if len(hs) != 1:
            raise ValueError(f"file {hs[0][0]} has {len(hs)} headers")
        name, size = hs[0]
        spans, need = data.get(oid, {}), (size + 250) // 251
        if any(len(spans.get(i, [])) != 1 for i in range(need)):
            raise ValueError(f"file {name} is incomplete")
        if name in out:
            raise ValueError(f"file {name} exists twice")
        out[name] = b"".join(spans[i][0] for i in range(need))[:size]
    return out


def settings(b: bytes) -> dict:
    """/prefs.json as MeshCore's ConfigSerializer writes it: JSON with bare keys and bare numbers or words."""
    t = re.sub(r'"(?:[^"\\]|\\.)*"|[A-Za-z0-9_.+-]+', lambda m: m[0] if m[0][0] == '"' else f'"{m[0]}"', b.decode("utf-8", "replace"))
    return flat(json.loads(t, strict=False))


def flat(o, pre=""):
    if isinstance(o, dict):
        return {k2: v2 for k, v in o.items() for k2, v2 in flat(v, f"{pre}{k}.").items()}
    return {pre[:-1]: o}


def stored(spiffs: bytes) -> dict:
    f = spiffs_files(spiffs)
    for n in ("/identity/_main.id", "/contacts3", "/channels2", "/prefs.json"):
        if n not in f:
            raise ValueError(f"{n} is not on the radio")
    ident, c, ch = f["/identity/_main.id"], f["/contacts3"], f["/channels2"]
    if len(ident) < 96 or len(c) % 152 or len(ch) % 68:
        raise ValueError("a stored file has an unexpected length")
    contacts = {}
    for i in range(0, len(c), 152):
        r = c[i:i + 152]
        contacts[r[:32]] = {"name": r[32:64].split(b"\0")[0], "type": r[64], "flags": r[65]}
    chans = [(ch[i + 4:i + 36].split(b"\0")[0], ch[i + 36:i + 68]) for i in range(0, len(ch), 68)]
    while chans and not chans[-1][0] and not any(chans[-1][1]):
        chans.pop()                                               # empty slots at the end
    return {"identity": ident[:96], "contacts": contacts, "channels": chans, "prefs": settings(f["/prefs.json"])}


def compare(a: dict, b: dict) -> tuple[bool, list[str]]:
    """a = before, b = now. Prints counts and field names only, never a key, a name or a value."""
    ok, out = True, []
    def line(good, text):
        nonlocal ok
        ok &= good
        out.append(("  ok    " if good else "  WRONG ") + text)
    line(a["identity"] == b["identity"], "identity key")
    gone = [k for k in a["contacts"] if k not in b["contacts"]]
    odd = [k for k in a["contacts"] if k in b["contacts"] and
           any(a["contacts"][k][x] != b["contacts"][k][x] for x in ("type", "flags"))]
    renamed = sum(a["contacts"][k]["name"] != b["contacts"][k]["name"] for k in a["contacts"] if k in b["contacts"])
    line(not gone and not odd, f"contacts: {len(a['contacts'])} before, {len(gone)} missing, {len(odd)} changed, "
         f"{len(b['contacts']) - len(a['contacts']) + len(gone)} new, {renamed} renamed by their own advert")
    line(a["channels"] == b["channels"], f"channels: {len(a['channels'])} before, {len(b['channels'])} now, same names, keys and order: "
         f"{a['channels'] == b['channels']}")
    lost = [k for k in a["prefs"] if k not in b["prefs"]]
    diff = [k for k in a["prefs"] if k in b["prefs"] and a["prefs"][k] != b["prefs"][k]]
    line(not lost and not diff, f"settings: {len(a['prefs'])} before; missing: {', '.join(lost) or 'none'}; changed: {', '.join(diff) or 'none'}")
    return ok, out


# ---- files
def image_ok(p: Path, what: str, off: int = 0) -> bytes:
    b = p.read_bytes()
    if len(b) <= off or b[off] != 0xE9:
        sys.exit(f"{what}: {p} is not an ESP32 image")
    return b


def our_parts(d: Path) -> list[tuple[int, Path]]:
    def one(pat):
        g = [Path(x) for x in glob.glob(str(d / pat))]
        if len(g) != 1:
            sys.exit(f"{d}: expected one {pat}, found {len(g)}")
        return g[0]
    boot, table, otadata = one("*-bootloader.bin"), one("*-partitions.bin"), one("boot_app0.bin")
    apps = [Path(x) for x in glob.glob(str(d / "meshsonar-*.bin")) if not re.search(r"-(bootloader|partitions)\.bin$", x)]
    if len(apps) != 1:
        sys.exit(f"{d}: expected one app image, found {len(apps)}")
    return [(0x0, boot), (0x8000, table), (0xE000, otadata), (0x10000, apps[0])]


def check(a) -> None:
    parts = our_parts(Path(a.ours))
    image_ok(parts[0][1], "bootloader"); image_ok(parts[3][1], "MeshSonar")
    if len(parts[3][1].read_bytes()) > 0x2C0000:
        sys.exit("MeshSonar does not fit its app slot")
    m = image_ok(Path(a.stock_merged), "MeshCore merged")
    if m[0x10000:0x10001] != b"\xe9" or m[0x8000:0x8002] != b"\xaa\x50":
        sys.exit("MeshCore merged: no partition table or app at the usual addresses")
    if len(m) > SPIFFS_OFF:
        sys.exit("MeshCore merged reaches the stored data")
    s = image_ok(Path(a.stock_app), "MeshCore app")
    if len(s) > 0x2C0000:
        sys.exit("MeshCore app does not fit MeshSonar's app slot")
    if m[0x10000:0x10000 + len(s)] != s:
        print("note: the merged and app-only MeshCore images are different builds")
    if a.first_copy:
        b = Path(a.first_copy).read_bytes()
        if len(b) != FLASH or (a.first_sha and hashlib.sha256(b).hexdigest() != a.first_sha.lower()):
            sys.exit("the first full copy has the wrong size or SHA-256")
        d = stored(b[SPIFFS_OFF:SPIFFS_OFF + SPIFFS_SIZE])
        print(f"first full copy: 16 MB, readable, {len(d['contacts'])} contacts, {len(d['channels'])} channels")
    print("files are fine")


# ---- radio
class Radio:
    def __init__(self, port: str, esptool: str, baud: int):
        self.port, self.tool, self.baud = port, shlex.split(esptool), baud

    def esp(self, *args, after="no_reset") -> None:
        cmd = self.tool + ["--chip", "esp32s3", "--port", self.port, "--baud", str(self.baud),
                           "--before", "default_reset", "--after", after] + [str(x) for x in args]
        for t in range(3):
            self.wait_port()
            r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
            if r.returncode == 0:
                return
            print(f"  esptool {args[0]} failed (try {t + 1} of 3): {r.stdout.strip().splitlines()[-1:]}", flush=True)
            time.sleep(3)
        raise RuntimeError(f"esptool {args[0]} failed three times")

    def wait_port(self, secs=30) -> None:
        end = time.time() + secs
        while not os.path.exists(self.port):
            if time.time() > end:
                raise RuntimeError(f"{self.port} is gone")
            time.sleep(0.3)

    def write(self, parts) -> None:
        flat_parts = [x for off, p in parts for x in (hex(off), p)]
        self.esp("write_flash", *flat_parts)
        self.esp("verify_flash", *flat_parts)

    def read(self, off: int, size: int, to: Path) -> bytes:
        self.esp("read_flash", hex(off), hex(size), to)
        os.chmod(to, 0o600)
        b = to.read_bytes()
        if len(b) != size:
            raise RuntimeError("short read")
        return b

    def boot(self) -> None:
        self.esp("chip_id", after="hard_reset")
        time.sleep(2)

    def open(self) -> int:
        self.wait_port()
        fd = os.open(self.port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
        t = termios.tcgetattr(fd)
        t[0] = t[1] = t[3] = 0; t[4] = t[5] = termios.B115200
        termios.tcsetattr(fd, termios.TCSANOW, t)
        return fd

    def ask(self, send: bytes, done, secs: float):
        """Send until done(bytes so far) gives an answer; the port may come and go while the radio starts."""
        end, fd, buf, last = time.time() + secs, None, b"", 0.0
        try:
            while time.time() < end:
                try:
                    if fd is None:
                        fd, buf = self.open(), b""
                    if time.time() - last > 2:
                        os.write(fd, send); last = time.time()
                    if select.select([fd], [], [], 0.2)[0]:
                        buf += os.read(fd, 4096)
                    r = done(buf)
                    if r is not None:
                        return r
                except (OSError, termios.error):
                    if fd is not None:
                        try: os.close(fd)
                        except OSError: pass
                    fd = None; time.sleep(0.5)
            return None
        finally:
            if fd is not None:
                os.close(fd)


def frame(b: bytes) -> bytes:
    return b"<" + struct.pack("<H", len(b)) + b


def frames(buf: bytes) -> list[bytes]:
    out, i = [], 0
    while (i := buf.find(b">", i)) >= 0 and i + 3 <= len(buf):
        n, = struct.unpack_from("<H", buf, i + 1)
        if not 0 < n <= 512:
            i += 1; continue
        if i + 3 + n > len(buf):
            break
        out.append(buf[i + 3:i + 3 + n]); i += 3 + n
    return out


def meshcore_answers(r: Radio, want: dict) -> tuple[bool, str]:
    """What stock MeshCore itself loaded: its key and number of contacts, asked the way an app asks."""
    ident = want["identity"]
    def done(buf):
        fs = frames(buf)
        me = next((f for f in fs if f[0] == 5 and len(f) >= 36), None)
        n = next((struct.unpack_from("<I", f, 1)[0] for f in fs if f[0] == 2 and len(f) >= 5), None)
        dev = next((f for f in fs if f[0] == 13 and len(f) >= 80), None)
        return (me[4:36], n, dev[60:80].split(b"\0")[0].decode("ascii", "replace")) if me and n is not None and dev else None
    a = r.ask(frame(bytes([22, 3])) + frame(bytes([1]) + bytes(7) + b"switchtest") + frame(bytes([4])), done, 60)
    if not a:
        return False, "MeshCore did not answer over USB"
    key, n, ver = a
    ok = key == public_key(ident) and n >= len(want["contacts"])
    return ok, f"MeshCore {ver} answers: same key {key == public_key(ident)}, {n} contacts"


def public_key(ident: bytes) -> bytes:
    return ident[:32]                                             # LocalIdentity::writeTo: public key, then private key


def meshsonar_answers(r: Radio, want: dict) -> tuple[bool, str]:
    def done(buf):
        m = re.search(rb"INFO fw=(\S+) .*? key=([0-9A-F]{8}) .*?contacts=(\d+) channels=(\d+)", buf)
        return m.groups() if m else None
    a = r.ask(b"info\n", done, 90)
    if not a:
        return False, "MeshSonar did not answer over USB"
    ver, key, n, ch = a[0].decode(), bytes.fromhex(a[1].decode()), int(a[2]), int(a[3])
    same = key == public_key(want["identity"])[:4]
    return same and n >= len(want["contacts"]), f"MeshSonar {ver} answers: same key {same}, {n} contacts, {ch} channels"


def restore(r: Radio, copy: Path) -> None:
    b = copy.read_bytes()
    if len(b) != FLASH or hashlib.sha256(b).hexdigest() != (copy.parent / "before.sha256").read_text().strip():
        raise RuntimeError(f"{copy} is damaged: use the first full copy instead")
    r.esp("write_flash", "0x0", copy)
    r.esp("verify_flash", "0x0", copy)
    print("radio restored: all 16 MB match the copy from the start", flush=True)


def run(a) -> int:
    check(a)
    work = Path(a.work); work.mkdir(parents=True, exist_ok=True); os.chmod(work, 0o700)
    copy = work / "before.bin"
    if copy.exists():
        sys.exit(f"{copy} exists: a run may have been cut off. Restore it, or use a new --work folder")
    r = Radio(a.port, a.esptool, a.baud)
    t0 = time.time()
    r.boot()                                                      # our restart writes queued data first
    first = r.ask(b"info\n", lambda b: re.search(rb"INFO fw=(\S+)", b), 90)
    if not first:
        sys.exit("the radio does not answer as MeshSonar: nothing was changed")
    print(f"radio runs MeshSonar {first.group(1).decode()}", flush=True)
    r.ask(b"reboot\n", lambda b: True if b"OK reboot" in b else None, 10)
    time.sleep(1)
    tmp = work / "before.part"
    b = r.read(0, FLASH, tmp)
    r.esp("verify_flash", "0x0", tmp)
    (work / "before.sha256").write_text(hashlib.sha256(b).hexdigest() + "\n")
    want = stored(b[SPIFFS_OFF:SPIFFS_OFF + SPIFFS_SIZE])
    tmp.rename(copy)
    print(f"saved and checked: {copy} ({len(want['contacts'])} contacts, {len(want['channels'])} channels), {time.time() - t0:.0f} s", flush=True)

    ours = our_parts(Path(a.ours))
    steps = [("MeshCore, merged image", [(0, Path(a.stock_merged))], meshcore_answers),
             ("MeshSonar, keep my data", ours, meshsonar_answers),
             ("MeshCore, app image only", [(0x10000, Path(a.stock_app))], meshcore_answers),
             ("MeshSonar, keep my data again", ours, meshsonar_answers)]
    good, restored = True, False
    try:
        for i, (name, parts, answers) in enumerate(steps, 1):
            print(f"\n{i}. {name}", flush=True)
            r.write(parts); r.boot()
            ok, text = answers(r, want)
            print(("  ok    " if ok else "  WRONG ") + text, flush=True)
            time.sleep(5)                                         # anything it writes on its first start
            got = stored(r.read(SPIFFS_OFF, SPIFFS_SIZE, work / f"step{i}.spiffs"))
            ok2, lines = compare(want, got)
            print("\n".join(lines), flush=True)
            good &= ok and ok2
    except Exception as e:
        good = False
        print(f"  WRONG stopped: {e}", flush=True)
    finally:
        print("\nrestoring", flush=True)
        try:
            restore(r, copy); restored = True
            r.boot()
            ok, text = meshsonar_answers(r, want)
            print(("  ok    " if ok else "  WRONG ") + text, flush=True)
            good &= ok
        except Exception as e:
            print(f"  WRONG restore: {e}\n  run: switchtest.py restore {a.port} --work {work}", flush=True)
    print(f"\nRESULT {'PASS' if good and restored else 'FAIL'}, radio restored: {restored}, {(time.time() - t0) / 60:.1f} minutes")
    return 0 if good and restored else 1


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    for c in ("check", "run", "restore"):
        p = sub.add_parser(c)
        if c != "check":
            p.add_argument("port"); p.add_argument("--work", required=True)
            p.add_argument("--esptool", default="esptool.py"); p.add_argument("--baud", type=int, default=921600)
        if c != "restore":
            p.add_argument("--ours", required=True); p.add_argument("--stock-merged", required=True)
            p.add_argument("--stock-app", required=True); p.add_argument("--first-copy"); p.add_argument("--first-sha")
    a = ap.parse_args()
    if a.cmd == "check":
        check(a); return 0
    if a.cmd == "run":
        return run(a)
    r = Radio(a.port, a.esptool, a.baud)
    restore(r, Path(a.work) / "before.bin"); r.boot()
    return 0


if __name__ == "__main__":
    sys.exit(main())
