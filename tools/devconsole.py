#!/usr/bin/env python3
"""MeshSonar Firmware dev console client.

  devconsole.py PORT shot OUT.png        save the device screen as PNG
  devconsole.py PORT tap X Y             inject a touch
  devconsole.py PORT cmd "text"          send any console command and print the reply
  devconsole.py PORT log SECONDS         print serial output for a while
"""
import sys, time
import serial
from PIL import Image


def open_port(port):
    s = serial.Serial(port, 115200, timeout=0.2)
    time.sleep(0.2)
    s.reset_input_buffer()
    return s


def read_until(s, token, timeout):
    buf = b""
    end = time.time() + timeout
    while time.time() < end:
        buf += s.read(4096)
        if token in buf:
            return buf
    return buf


def shot(s, out):
    s.write(b"shot\n")
    buf = read_until(s, b"SHOT ", 5)
    i = buf.find(b"SHOT ")
    if i < 0:
        raise SystemExit("no SHOT header: %r" % buf[-200:])
    buf = buf[i:]
    while b"\n" not in buf:
        buf += s.read(64)
    head, rest = buf.split(b"\n", 1)
    _, w, h, stride = head.decode().split()
    w, h, stride = int(w), int(h), int(stride)
    need = stride * h
    end = time.time() + 20
    while len(rest) < need and time.time() < end:
        rest += s.read(65536)
    data = rest[:need]
    if len(data) < need:
        raise SystemExit("short frame: %d of %d" % (len(data), need))
    img = Image.new("RGB", (w, h))
    px = img.load()
    for y in range(h):
        row = data[y * stride:(y + 1) * stride]
        for x in range(w):
            v = row[2 * x] | (row[2 * x + 1] << 8)
            r = (v >> 11) & 0x1F
            g = (v >> 5) & 0x3F
            b = v & 0x1F
            px[x, y] = (r * 255 // 31, g * 255 // 63, b * 255 // 31)
    img = img.resize((w * 2, h * 2), Image.NEAREST)
    img.save(out)
    print("saved", out, w, "x", h)


def main():
    port, what = sys.argv[1], sys.argv[2]
    s = open_port(port)
    if what == "shot":
        shot(s, sys.argv[3])
    elif what == "tap":
        s.write(("tap %s %s\n" % (sys.argv[3], sys.argv[4])).encode())
        print(read_until(s, b"\n", 2).decode(errors="replace").strip())
    elif what == "cmd":
        s.write((sys.argv[3] + "\n").encode())
        time.sleep(float(sys.argv[4]) if len(sys.argv) > 4 else 0.6)
        print(s.read(65536).decode(errors="replace"))
    elif what == "log":
        end = time.time() + float(sys.argv[3])
        while time.time() < end:
            d = s.read(4096)
            if d:
                sys.stdout.write(d.decode(errors="replace"))
                sys.stdout.flush()


if __name__ == "__main__":
    main()
