#!/usr/bin/env python3
"""BLE companion smoke test from a Mac (bleak): finds a MeshCore/MeshSonar radio by name, connects, subscribes to the
Nordic UART TX characteristic, sends APP_START and DEVICE_QUERY, and prints what comes back, plus the MTU.
The first connect to an encrypted characteristic makes macOS ask for the PIN (type 000000 or the radio's PIN).

usage: tools/bletest.py NAME_SUBSTRING [--bursts N]
"""
import asyncio, sys, time
from bleak import BleakScanner, BleakClient

NUS_RX = "6e400002-b5a3-f393-e0a9-e50e24dcca9e"   # app -> radio (write)
NUS_TX = "6e400003-b5a3-f393-e0a9-e50e24dcca9e"   # radio -> app (notify)

async def main():
    want = sys.argv[1].lower() if len(sys.argv) > 1 else ""
    bursts = int(sys.argv[3]) if len(sys.argv) > 3 and sys.argv[2] == "--bursts" else 0
    devs = await BleakScanner.discover(timeout=8.0)
    cand = [d for d in devs if d.name and want in d.name.lower()]
    for d in devs:
        if d.name: print("seen", d.name, d.address)
    if not cand:
        print("RESULT no device matching", want); return
    dev = cand[0]
    print("connecting", dev.name, dev.address)
    frames = []
    def on_tx(_, data: bytearray):
        frames.append(bytes(data))
        print(f"RX {len(data):3d} B code=0x{data[0]:02X} {bytes(data[:24]).hex()}")
    async with BleakClient(dev, timeout=20.0) as c:
        print("connected mtu", c.mtu_size)
        await c.start_notify(NUS_TX, on_tx)
        t0 = time.time()
        await c.write_gatt_char(NUS_RX, bytes([0x01, 0x03]) + b"      bletest", response=True)   # CMD_APP_START
        await asyncio.sleep(2)
        await c.write_gatt_char(NUS_RX, bytes([0x16, 0x03]), response=True)                   # CMD_DEVICE_QUERY
        await asyncio.sleep(2)
        n0 = len(frames)
        for i in range(bursts):
            await c.write_gatt_char(NUS_RX, bytes([0x16, 0x03]), response=True)
        if bursts: await asyncio.sleep(3)
        print(f"RESULT ok frames={len(frames)} burst_replies={len(frames) - n0} in {time.time() - t0:.1f}s mtu={c.mtu_size}")

asyncio.run(main())
