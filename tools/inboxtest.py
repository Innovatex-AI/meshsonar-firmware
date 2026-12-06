#!/usr/bin/env python3
"""End-to-end test of the radio's message inbox (firmware 2.1.1+) on a real radio, from a computer.

N test messages are put in the radio's inbox while no app is connected (console "inbox test N"), the radio is restarted
(optional), then an app connects over Bluetooth or Wi-Fi and syncs the way every MeshCore app does (DEVICE_QUERY 3,
APP_START, SYNC_NEXT_MESSAGE until NO_MORE_MESSAGES, again on each MSG_WAITING push). The app can be made to drop the
link in the middle of the sync, without asking for the next message, as a Bluetooth drop or a killed app would.
Pass: every one of the N test messages reached the app, in order, and the radio's inbox is empty at the end.

usage: inboxtest.py PORT [--n 50] [--reboot] [--drops 2] [--ble NAME | --tcp HOST]
"""
import argparse, asyncio, os, re, select, sys, termios, time

def console(port):
    fd = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    a = termios.tcgetattr(fd)
    a[4] = a[5] = termios.B115200; a[3] &= ~(termios.ICANON | termios.ECHO); a[0] = 0; a[1] = 0
    termios.tcsetattr(fd, termios.TCSANOW, a)
    return fd

def cmd(fd, c, want, wait=4.0):
    os.write(fd, (c + "\n").encode())
    out, end = b"", time.time() + wait
    while time.time() < end:
        r, _, _ = select.select([fd], [], [], 0.2)
        if r:
            try: out += os.read(fd, 4096)
            except (BlockingIOError, OSError): pass
        for line in out.decode(errors="replace").splitlines():
            if line.startswith(want): return line
    return ""

def inbox(fd):
    line = cmd(fd, "inbox", "INBOX waiting")
    m = re.search(r"waiting=(\d+)", line)
    return (int(m.group(1)) if m else -1), line

TEST = re.compile(rb"inbox test (\d+-\d+)")

class Client:
    """One app connection. frames arrive through on_frame; send() writes one command frame."""
    def __init__(self): self.q = asyncio.Queue()
    def on_frame(self, f): self.q.put_nowait(bytes(f))
    async def reply(self, timeout=5.0):
        end = time.time() + timeout
        while True:
            left = end - time.time()
            if left <= 0: return None
            try: f = await asyncio.wait_for(self.q.get(), left)
            except asyncio.TimeoutError: return None
            if f and f[0] >= 0x80: continue   # pushes (MSG_WAITING, adverts, rx log)
            return f

async def run_session(client, send, got, stop_after=None):
    """Handshake, then sync. Returns 'dropped' when it stopped after stop_after messages without confirming."""
    await send(bytes([22, 3]))                               # DEVICE_QUERY, protocol 3
    await client.reply()
    await send(bytes([1, 3]) + b"      inboxtest")          # APP_START
    await client.reply()
    k = 0
    while True:
        await send(bytes([10]))                              # SYNC_NEXT_MESSAGE
        f = await client.reply()
        if f is None: print("  no answer to SYNC_NEXT_MESSAGE"); return "timeout"
        if f[0] == 10: return "done"                         # NO_MORE_MESSAGES
        m = TEST.search(f)
        if m: got.append(m.group(1).decode())
        k += 1
        if stop_after is not None and k >= stop_after: return "dropped"

async def ble_session(name, got, stop_after):
    from bleak import BleakScanner, BleakClient
    RX, TX = "6e400002-b5a3-f393-e0a9-e50e24dcca9e", "6e400003-b5a3-f393-e0a9-e50e24dcca9e"
    NUS = "6e400001-b5a3-f393-e0a9-e50e24dcca9e"
    dev = await BleakScanner.find_device_by_filter(
        lambda d, ad: NUS in [u.lower() for u in ad.service_uuids] and name.lower() in ((ad.local_name or d.name or "").lower()), timeout=20)
    if not dev: raise SystemExit(f"FAIL no Bluetooth radio named like {name!r} (is a phone connected to it?)")
    c = Client()
    async with BleakClient(dev, timeout=20) as b:
        await b.start_notify(TX, lambda _, d: c.on_frame(d))
        r = await run_session(c, lambda f: b.write_gatt_char(RX, f, response=True), got, stop_after)
    return r   # leaving the block drops the link at once, like a Bluetooth drop

async def tcp_session(host, got, stop_after):
    reader, writer = await asyncio.open_connection(host, 5000)
    c = Client()
    async def pump():
        try:
            while True:
                h = await reader.readexactly(3)
                n = h[1] | (h[2] << 8)
                c.on_frame(await reader.readexactly(n))
        except Exception: pass
    t = asyncio.create_task(pump())
    async def send(f):
        writer.write(bytes([ord("<"), len(f) & 0xFF, len(f) >> 8]) + f); await writer.drain()
    r = await run_session(c, send, got, stop_after)
    writer.close(); t.cancel()
    return r

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("port"); ap.add_argument("--n", type=int, default=50); ap.add_argument("--reboot", action="store_true")
    ap.add_argument("--drops", type=int, default=2); ap.add_argument("--ble"); ap.add_argument("--tcp")
    a = ap.parse_args()
    fd = console(a.port)
    before, line = inbox(fd)
    print("before:", line)
    if before != 0:
        print("the inbox is not empty: draining it first (messages from the mesh)")
    added = cmd(fd, f"inbox test {a.n}", "OK inbox test")
    print(added)
    if a.reboot:
        print(cmd(fd, "reboot", "OK reboot"))
        os.close(fd); time.sleep(12)
        for _ in range(30):
            try: fd = console(a.port); break
            except OSError: time.sleep(1)
        time.sleep(3)
    waiting, line = inbox(fd)
    print("after inject%s:" % (" and restart" if a.reboot else ""), line)
    if waiting < a.n: print(f"FAIL only {waiting} waiting, {a.n} expected"); sys.exit(1)

    session = (lambda got, s: ble_session(a.ble, got, s)) if a.ble else (lambda got, s: tcp_session(a.tcp, got, s))
    got, drops = [], 0
    per = max(1, a.n // (a.drops + 2))
    for _ in range(a.drops):
        r = asyncio.run(session(got, per))
        print(f"session: {r} after {len(got)} received in total (link dropped without confirming the last one)")
        drops += r == "dropped"
        time.sleep(2)
    r = asyncio.run(session(got, None))
    print(f"final session: {r}, {len(got)} received in total")
    run_ids = sorted({g.split('-')[0] for g in got})
    mine = [g for g in got]
    uniq = list(dict.fromkeys(mine))
    after, line = inbox(fd)
    print("radio after:", line)
    ok = len(uniq) >= a.n and after == 0 and [int(u.split('-')[1]) for u in uniq] == sorted(int(u.split('-')[1]) for u in uniq)
    print(f"RESULT {'PASS' if ok else 'FAIL'}: sent {a.n}, received {len(uniq)} distinct ({len(mine) - len(uniq)} repeats, "
          f"{drops} drops), in order: {[int(u.split('-')[1]) for u in uniq] == sorted(int(u.split('-')[1]) for u in uniq)}, "
          f"left on the radio: {after}")
    sys.exit(0 if ok else 1)

if __name__ == "__main__":
    main()
