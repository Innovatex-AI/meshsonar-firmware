#!/usr/bin/env python3
"""Test of the chat history between the radio and the MeshSonar app (firmware 2.4.0+, docs/message-history.md) on a real
radio, from a computer that acts as the phone app over Wi-Fi or Bluetooth.

It connects as an app does, takes the waiting messages, reads the whole history in pages and checks it: ids and arrival
times in order, every page complete. With --send it adds a private test channel in an empty slot (random key, nobody else
can read it), posts once, checks that the post shows in the radio's history as sent by an app, marks the chat read, and
takes the channel off again. Message text is not printed.

usage: historytest.py (--ble NAME | --tcp HOST) [--send] [--watch SECONDS]
"""
import argparse, asyncio, os, struct, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

KINDS = ["DM in", "DM out", "channel in", "channel out", "room in"]
STATUS = ["sending", "sent (flood)", "sent (direct)", "delivered", "failed", "heard"]

class App:
    def __init__(self, send): self._send = send; self.replies = asyncio.Queue(); self.hist = asyncio.Queue(); self.pushes = []
    def on_frame(self, f):
        f = bytes(f)
        if not f: return
        if 0xF8 <= f[0] <= 0xFA: self.hist.put_nowait(f)
        elif f[0] >= 0x80: self.pushes.append(f)
        else: self.replies.put_nowait(f)
    async def cmd(self, f, timeout=6.0):
        while not self.replies.empty(): self.replies.get_nowait()
        await self._send(bytes(f))
        try: return await asyncio.wait_for(self.replies.get(), timeout)
        except asyncio.TimeoutError: return None
    async def page(self, start, size=8):
        await self._send(bytes([0xF0]) + struct.pack("<IB", start, size))
        parts, changed = {}, []
        while True:
            f = await asyncio.wait_for(self.hist.get(), 8)
            if f[0] == 0xFA: changed.append(struct.unpack_from("<II", f, 1)); continue
            if f[0] == 0xF8: parts.setdefault(struct.unpack_from("<I", f, 1)[0], {})[f[24]] = f; continue
            last, newest, oldest, store = struct.unpack_from("<IIII", f, 1)
            recs = []
            for i in sorted(parts):
                p = parts[i]; h = p[min(p)]
                if len(p) != h[25]: raise SystemExit(f"FAIL record {i}: {len(p)} of {h[25]} parts")
                body = b"".join(p[k][27:] for k in range(h[25]))
                if len(body) != h[26]: raise SystemExit(f"FAIL record {i}: length")
                n = body[0]
                recs.append(dict(id=i, kind=h[5], status=h[6], flags=h[7], key=h[10:16], ts=struct.unpack_from("<I", h, 16)[0],
                                 sent=struct.unpack_from("<I", h, 20)[0], text=body[1 + n:].decode(errors="replace")))
            if len(recs) != f[18]: raise SystemExit(f"FAIL page: {len(recs)} records arrived, {f[18]} sent")
            return recs, dict(last=last, newest=newest, oldest=oldest, store=store, more=f[17])
    async def history(self, start=0):
        out = []
        while True:
            recs, d = await self.page(start)
            out += recs
            if not d["more"]: return out, d
            start = d["last"] + 1

def show(r):
    t = lambda s: time.strftime("%m-%d %H:%M:%S", time.localtime(s)) if s else "unknown"
    fl = [n for b, n in ((1, "deleted"), (2, "by app"), (4, "read"), (8, "clock unsure")) if r["flags"] & b]
    st = STATUS[r["status"]] if r["kind"] in (1, 3) and r["status"] < 6 else ""
    print(f"  {r['id']:>6}  {KINDS[r['kind']]:<11} arrived {t(r['ts'])}  sent {t(r['sent'])}  {len(r['text']):>3} chars  {st} {' '.join(fl)}")

async def run(app, a):
    info = await app.cmd([22, 3])
    print("firmware:", info[60:80].split(b"\0")[0].decode(errors="replace") if info else "no answer")
    await app.cmd(bytes([1, 3]) + b"      MeshSonar")
    await app.cmd(bytes([6]) + struct.pack("<I", int(time.time())))   # the phone sets the clock on every connect
    await asyncio.sleep(1.5)
    taken = 0
    while True:
        f = await app.cmd([10])
        if f is None: raise SystemExit("FAIL no answer to the message sync")
        if f[0] == 10: break
        taken += 1
    t0 = time.time()
    recs, d = await app.history()
    print(f"waiting messages taken: {taken}; history: {len(recs)} records in {time.time() - t0:.1f} s, store {d['store']:08x}, ids {d['oldest']}..{d['newest']}")
    for r in recs[-15:]: show(r)
    ok = all(x["id"] < y["id"] for x, y in zip(recs, recs[1:]))
    back = [(x["id"], y["id"]) for x, y in zip(recs, recs[1:]) if y["ts"] < x["ts"]]
    print(f"ids in order: {ok}; arrival times that step back: {len(back)} {back[:5]}")
    if a.send: ok = await send_test(app, d) and ok
    if a.watch:
        print(f"watching {a.watch} s for changes"); end = time.time() + a.watch
        while time.time() < end:
            try: f = await asyncio.wait_for(app.hist.get(), end - time.time())
            except asyncio.TimeoutError: break
            if f[0] == 0xFA:
                low = struct.unpack_from("<I", f, 1)[0]; got, _ = await app.history(low)
                for r in got: show(r)
    print("RESULT", "PASS" if ok else "FAIL")
    return ok

async def send_test(app, d):
    slot = None
    for i in range(1, 40):
        f = await app.cmd([31, i])
        if f and f[0] == 18 and not f[2:34].strip(b"\0"): slot = i; break
    if slot is None: print("no empty channel slot: send test skipped"); return True
    name = b"ms-test"
    try:
        r = await app.cmd(bytes([32, slot]) + name.ljust(32, b"\0") + os.urandom(16))
        if not r or r[0] != 0: print("could not add the test channel:", r); return False
        ts = int(time.time())
        r = await app.cmd(bytes([3, 0, slot]) + struct.pack("<I", ts) + b"history test")
        if not r or r[0] != 0: print("post refused:", r); return False
        await asyncio.sleep(1.5)
        got, d2 = await app.history(d["newest"] + 1)
        mine = [x for x in got if x["kind"] == 3 and x["sent"] == ts and x["text"] == "history test"]
        for x in mine: show(x)
        ok = len(mine) == 1 and mine[0]["flags"] & 2 and mine[0]["flags"] & 4 and abs(mine[0]["ts"] - ts) < 10
        print("post sent by the app is on the radio, once, with its time:", bool(ok))
        await app._send(bytes([0xF1, 1]) + (mine[0]["key"] if mine else bytes(6)) + struct.pack("<I", 0))
        return bool(ok)
    finally:
        r = await app.cmd(bytes([32, slot]) + bytes(48))
        print("test channel removed:", bool(r) and r[0] == 0)

async def main(a):
    if a.tcp:
        reader, writer = await asyncio.open_connection(a.tcp, 5000)
        async def send(f): writer.write(bytes([ord("<"), len(f) & 255, len(f) >> 8]) + f); await writer.drain()
        app = App(send)
        async def pump():
            while True:
                h = await reader.readexactly(3); app.on_frame(await reader.readexactly(h[1] | h[2] << 8))
        t = asyncio.create_task(pump())
        try: return await run(app, a)
        finally: t.cancel(); writer.close()
    from bleak import BleakScanner, BleakClient
    RX, TX, NUS = "6e400002-b5a3-f393-e0a9-e50e24dcca9e", "6e400003-b5a3-f393-e0a9-e50e24dcca9e", "6e400001-b5a3-f393-e0a9-e50e24dcca9e"
    dev = await BleakScanner.find_device_by_filter(
        lambda d, ad: NUS in [u.lower() for u in ad.service_uuids] and a.ble.lower() in ((ad.local_name or d.name or "").lower()), timeout=20)
    if not dev: raise SystemExit(f"FAIL no Bluetooth radio named like {a.ble!r} (is a phone connected to it?)")
    async with BleakClient(dev, timeout=20) as b:
        app = App(lambda f: b.write_gatt_char(RX, f, response=True))
        await b.start_notify(TX, lambda _, x: app.on_frame(x))
        return await run(app, a)

if __name__ == "__main__":
    p = argparse.ArgumentParser(); p.add_argument("--ble"); p.add_argument("--tcp"); p.add_argument("--send", action="store_true"); p.add_argument("--watch", type=int, default=0)
    a = p.parse_args()
    if not a.ble and not a.tcp: p.error("give --ble NAME or --tcp HOST")
    sys.exit(0 if asyncio.run(main(a)) else 1)
