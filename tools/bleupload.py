#!/usr/bin/env python3
"""Send a map pack (or a firmware .bin) to a MeshSonar radio over Bluetooth from a Mac, with the file-transfer frames of
docs/handoff-protocol.md (FX_BEGIN / FX_DATA / FX_END, FX_STATUS back). Same path the phone app uses.
The first connect may make macOS ask for the radio's Bluetooth PIN.

usage: tools/bleupload.py NAME_SUBSTRING FILE [--firmware] [--restart] [--fast]
--fast: write without response (v2 radios; the radio rewinds on a lost frame). Without it, every frame waits for its
write response, which is safe on any radio but slow (about 1.6 KB/s from a Mac).
"""
import asyncio, hashlib, struct, sys, time
from bleak import BleakScanner, BleakClient

NUS_RX = "6e400002-b5a3-f393-e0a9-e50e24dcca9e"   # app -> radio (write)
NUS_TX = "6e400003-b5a3-f393-e0a9-e50e24dcca9e"   # radio -> app (notify)
CHUNK, WINDOW = 165, 8 * 1024
STATE = {0: "idle", 1: "ready", 2: "receiving", 3: "verifying", 4: "done", 5: "error"}


async def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    fw = "--firmware" in sys.argv
    restart = "--restart" in sys.argv
    fast = "--fast" in sys.argv
    if len(args) < 2:
        print(__doc__); sys.exit(2)
    want, path = args[0].lower(), args[1]
    data = open(path, "rb").read()
    sha = hashlib.sha256(data).digest()
    kind = 2 if fw else 1
    devs = await BleakScanner.discover(timeout=8.0)
    cand = [d for d in devs if d.name and want in d.name.lower()]
    if not cand:
        print("RESULT no device matching", want); sys.exit(1)
    dev = cand[0]
    print("connecting", dev.name, dev.address)
    st = {"state": 0, "acked": 0, "total": 0, "err": 0, "msg": "", "t": time.time(), "rewind": None}
    ev = asyncio.Event()

    def on_tx(_, b: bytearray):
        b = bytes(b)
        if b[0] != 0xEC or len(b) < 12:
            return
        _, k, s, acked, total, err = struct.unpack_from("<BBBIIB", b, 0)
        msg = b[12:].decode(errors="replace")
        if s == 2 and msg.startswith("Resend from"):
            st["rewind"] = acked
        st.update(state=s, acked=acked, total=total, err=err, msg=msg, t=time.time())
        ev.set()

    async with BleakClient(dev, timeout=30.0) as c:
        print("connected mtu", c.mtu_size)
        await c.start_notify(NUS_TX, on_tx)
        await c.write_gatt_char(NUS_RX, bytes([0x01, 0x03]) + b"      bleupload", response=True)   # CMD_APP_START
        await asyncio.sleep(1.5)
        t0 = time.time()
        await c.write_gatt_char(NUS_RX, struct.pack("<BBI", 0xE4, kind, len(data)) + sha + struct.pack("<H", CHUNK), response=True)
        for _ in range(100):
            if st["state"] in (2, 5): break
            await asyncio.sleep(0.1)
        if st["state"] != 2:
            print("RESULT begin refused", STATE.get(st["state"]), st["err"], st["msg"]); sys.exit(1)
        off = st["acked"]
        if off: print("resuming at", off)
        last_print = 0
        while off < len(data):
            if st["state"] == 5:
                print("RESULT error", st["err"], st["msg"]); sys.exit(1)
            if st["rewind"] is not None:
                off = st["rewind"]; st["rewind"] = None
            if off - st["acked"] >= WINDOW:
                ev.clear()
                try:
                    await asyncio.wait_for(ev.wait(), 10)
                except asyncio.TimeoutError:   # no status for 10 s: begin again, the radio answers where it is
                    await c.write_gatt_char(NUS_RX, struct.pack("<BBI", 0xE4, kind, len(data)) + sha + struct.pack("<H", CHUNK), response=True)
                    await asyncio.sleep(1); off = st["acked"]
                continue
            part = data[off:off + CHUNK]
            await c.write_gatt_char(NUS_RX, struct.pack("<BI", 0xE5, off) + part, response=not fast)
            off += len(part)
            if time.time() - last_print > 5:
                last_print = time.time()
                el = time.time() - t0
                print(f"sent {off}/{len(data)} acked {st['acked']} {st['acked'] / el / 1024:.1f} KB/s")
        while st["acked"] < len(data) and st["state"] == 2:
            if st["rewind"] is not None:
                off = st["rewind"]; st["rewind"] = None
                while off < len(data):
                    part = data[off:off + CHUNK]
                    await c.write_gatt_char(NUS_RX, struct.pack("<BI", 0xE5, off) + part, response=not fast)
                    off += len(part)
            await asyncio.sleep(0.2)
        await c.write_gatt_char(NUS_RX, bytes([0xE6, 1 if restart else 0]), response=True)
        for _ in range(600):
            if st["state"] in (4, 5): break
            await asyncio.sleep(0.1)
        el = time.time() - t0
        print(f"RESULT {STATE.get(st['state'])} err={st['err']} msg='{st['msg']}' {len(data)} B in {el:.0f} s ({len(data) / el / 1024:.1f} KB/s)")


asyncio.run(main())
