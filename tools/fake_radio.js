// A made-up ESP32-S3 that speaks the real USB protocol, for the tests of the install pages. page.addInitScript(fakeRadio, true if a serial chip sits in between).
// ---- runs inside the page, before its scripts
function fakeRadio(serial) {
  function md5(b) {
    const s = [7, 12, 17, 22, 5, 9, 14, 20, 4, 11, 16, 23, 6, 10, 15, 21], K = Array.from({ length: 64 }, (_, i) => Math.floor(Math.abs(Math.sin(i + 1)) * 2 ** 32) | 0);
    const n = ((b.length + 8) >> 6) + 1, p = new Uint8Array(n * 64), v = new DataView(p.buffer), M = new Int32Array(16);
    p.set(b); p[b.length] = 0x80; v.setUint32(n * 64 - 8, b.length * 8, true); v.setUint32(n * 64 - 4, Math.floor(b.length / 2 ** 29), true);
    let a0 = 0x67452301, b0 = 0xefcdab89 | 0, c0 = 0x98badcfe | 0, d0 = 0x10325476;
    for (let o = 0; o < p.length; o += 64) {
      for (let i = 0; i < 16; i++) M[i] = v.getInt32(o + i * 4, true);
      let A = a0, B = b0, C = c0, D = d0;
      for (let i = 0; i < 64; i++) {
        let F, g; const q = i >> 4;
        if (q === 0) { F = (B & C) | (~B & D); g = i; } else if (q === 1) { F = (D & B) | (~D & C); g = (5 * i + 1) & 15; }
        else if (q === 2) { F = B ^ C ^ D; g = (3 * i + 5) & 15; } else { F = C ^ (B | ~D); g = (7 * i) & 15; }
        F = (F + A + K[i] + M[g]) | 0; A = D; D = C; C = B; const r = s[q * 4 + (i & 3)];
        B = (B + ((F << r) | (F >>> (32 - r)))) | 0;
      }
      a0 = (a0 + A) | 0; b0 = (b0 + B) | 0; c0 = (c0 + C) | 0; d0 = (d0 + D) | 0;
    }
    const out = new DataView(new ArrayBuffer(16)); [a0, b0, c0, d0].forEach((x, i) => out.setInt32(i * 4, x, true));
    return new Uint8Array(out.buffer);
  }
  const u32 = (b, o) => (b[o] | (b[o + 1] << 8) | (b[o + 2] << 16) | (b[o + 3] << 24)) >>> 0;
  const le = (...w) => { const d = new DataView(new ArrayBuffer(w.length * 4)); w.forEach((x, i) => d.setUint32(i * 4, x >>> 0, true)); return new Uint8Array(d.buffer); };
  const sim = window.sim = { flash: new Uint8Array(0x1000000).fill(0xff), chipId: 9, flashId: 0x1840ef, psram: 1, usb: window.simUsb, fault: {}, writes: 0, erased: [], resets: 0, opens: 0 };
  class Port extends EventTarget {
    constructor() { super(); this.connected = true; }
    getInfo() { return { usbVendorId: sim.usb, usbProductId: 0x1001 }; }
    async open(o) {
      if (this.readable) throw new DOMException('open', 'InvalidStateError');
      sim.opens++; this.frame = []; this.esc = false; this.wait = null;
      if (!serial || !this.regs) { this.stub = false; this.regs = {}; this.baud = 115200; }
      this.host = o.baudRate; if (serial && this.stub) sim.fast = Math.max(sim.fast || 0, o.baudRate);
      this.readable = new ReadableStream({ start: (c) => { this.out = c; } });
      this.writable = new WritableStream({ write: (b) => this.take(b) });
    }
    async close() { try { this.out.close(); } catch (e) {} this.readable = this.writable = null; }
    async setSignals(s) {
      if ('dataTerminalReady' in s) this.dtr = s.dataTerminalReady;
      if (s.requestToSend && !(serial && this.dtr)) { sim.resets++; this.stub = false; this.wait = null; this.baud = 115200; }
    }
    drop() { const o = this.out; this.wait = null; o.error(new DOMException('The device has been lost.', 'NetworkError')); }
    send(b) {
      const o = [0xc0]; for (const x of b) { if (x === 0xc0) o.push(0xdb, 0xdc); else if (x === 0xdb) o.push(0xdb, 0xdd); else o.push(x); } o.push(0xc0);
      try { this.out.enqueue(new Uint8Array(o)); } catch (e) {}
    }
    reply(op, val, data) { const d = data || new Uint8Array(0), n = d.length + (this.stub ? 2 : 4), b = new Uint8Array(8 + n); b[0] = 1; b[1] = op; b[2] = n; b[3] = n >> 8; b.set(le(val), 4); b.set(d, 8); this.send(b); }
    async take(b) {
      if (serial && this.host !== this.baud) return;   // the wrong line speed: the chip hears noise
      for (const x of b) {
        if (x === 0xc0) { if (this.frame.length) { const f = new Uint8Array(this.frame); this.frame = []; await this.got(f); } }
        else if (x === 0xdb) this.esc = true;
        else { this.frame.push(this.esc ? (x === 0xdc ? 0xc0 : 0xdb) : x); this.esc = false; }
      }
    }
    pump() {
      const r = this.wait; if (!r) return;
      while (r.sent < r.size && r.sent - r.acked < r.fly * r.block) {
        if (sim.fault.pull === r.at + r.sent) { sim.fault.pull = -1; return this.drop(); }
        const p = sim.flash.slice(r.at + r.sent, r.at + Math.min(r.size, r.sent + r.block)), len = p.length;
        if (sim.fault.flip === r.at + r.sent) { sim.fault.flip = -1; p[7] ^= 1; }
        r.sent += len; if (sim.fault.lose && sim.fault.lose.delete(r.at + r.sent - len)) this.send(p.subarray(0, 300)); else if (!(sim.fault.gone && sim.fault.gone.delete(r.at + r.sent - len))) this.send(p);
      }
      if (r.acked >= r.size) { this.wait = null; this.send(md5(sim.flash.subarray(r.at, r.at + r.size))); }
    }
    async got(f) {
      if (this.wait) { this.wait.acked = u32(f, 0); return this.pump(); }
      const op = f[1], d = f.subarray(8);
      if (op === 0x08) { for (let i = 0; i < 8; i++) this.reply(op, this.stub ? 0 : 0x20120707); return; }
      if (op === 0x14) { const s = new Uint8Array(20); s.set(le(sim.chipId, 0), 12); return this.reply(op, 0, s); }
      if (op === 0x0a) {
        const a = u32(d, 0); let v = this.regs[a] || 0;
        if (a === 0x60007044) v = 0x4d3c2b1a; else if (a === 0x60007048) v = 0x7cdf; else if (a === 0x60007054) v = sim.psram << 3;
        else if (a === 0x60002058) v = sim.flashId; else if (a === 0x60002000) v = 0; else if (a === 0x3fcef14c) v = 4;
        return this.reply(op, v);
      }
      if (op === 0x09) { if (u32(d, 0) === 0x60008098) sim.dog = true; this.regs[u32(d, 0)] = u32(d, 4); return this.reply(op, 0); }
      if (op === 0x06) { this.reply(op, 0); this.stub = true; return this.send(new TextEncoder().encode('OHAI')); }
      if (op === 0x0f && this.stub) { this.reply(op, 0); this.baud = u32(d, 0); return; }
      if (!this.stub || op === 0x05 || op === 0x07 || op === 0x0f) return this.reply(op, 0);
      if (op === 0xd2) { this.wait = { at: u32(d, 0), size: u32(d, 4), block: u32(d, 8), fly: u32(d, 12), sent: 0, acked: 0 }; this.reply(op, 0); return this.pump(); }
      if (op === 0x13) return this.reply(op, 0, md5(sim.flash.subarray(u32(d, 0), u32(d, 0) + u32(d, 4))));
      if (op === 0xd0) { sim.erasedAll = true; sim.flash.fill(0xff); return this.reply(op, 0); }
      if (op === 0xd1) { sim.erased.push(u32(d, 0)); sim.flash.fill(0xff, u32(d, 0), u32(d, 0) + u32(d, 4)); return this.reply(op, 0); }
      if (op === 0x10) { this.z = { size: u32(d, 0), blocks: u32(d, 4), at: u32(d, 12), got: [] }; return this.reply(op, 0); }
      if (op === 0x11) {
        this.z.got.push(d.slice(16, 16 + u32(d, 0)));
        if (this.z.got.length === this.z.blocks) {
          const raw = new Uint8Array(await new Response(new Blob(this.z.got).stream().pipeThrough(new DecompressionStream('deflate'))).arrayBuffer());
          if (sim.fault.pullWrite) { sim.fault.pullWrite--; sim.flash.set(raw.subarray(0, 4096), this.z.at); return this.drop(); }
          if (sim.fault.badWrite) { sim.fault.badWrite = 0; raw[100] ^= 4; }
          sim.flash.set(raw, this.z.at); sim.writes++;
        }
      }
      this.reply(op, 0);
    }
  }
  const port = new Port();
  Object.defineProperty(navigator, 'serial', { configurable: true, value: Object.assign(new EventTarget(), { requestPort: async () => { if (sim.none) throw new DOMException('none', 'NotFoundError'); return port; }, getPorts: async () => [port] }) });
  window.showSaveFilePicker = async (o) => {
    if (sim.cancel) { sim.cancel = false; throw new DOMException('no', 'AbortError'); }
    sim.name = o.suggestedName;
    return { name: o.suggestedName, createWritable: async () => ({ write: async (b) => { sim.file = new Uint8Array(b); }, close: async () => {} }), getFile: async () => new Blob([sim.file]) };
  };
  const text = (at, t) => sim.flash.set(new TextEncoder().encode(t), at);
  sim.make = (kind, own) => {
    const f = sim.flash.fill(0xff);
    for (let i = 0; i < 0x200000; i++) f[0x10000 + i] = (i * 2654435761 >>> 13) & 0xff;
    f[0] = 0xe9; f.fill(0x33, 1, 0x4000);
    const row = (t, s, o, z, n) => { const e = new Uint8Array(32); e.set([0xaa, 0x50, t, s]); e.set(le(o, z), 4); e.set(new TextEncoder().encode(n), 12); return e; };
    const same = [row(1, 2, 0x9000, 0x5000, 'nvs'), row(1, 0, 0xe000, 0x2000, 'otadata'), row(0, 0x10, 0x10000, 0x640000, 'app0'), row(0, 0x11, 0x650000, 0x640000, 'app1'), row(1, 0x82, 0xc90000, 0x360000, 'spiffs')];
    const rows = kind === 'other' ? [same[0], same[1], row(0, 0x10, 0x10000, 0x400000, 'app0'), row(1, 0x82, 0x410000, 0xbe0000, 'spiffs')]
      : kind === 'menu' ? [same[0], same[1], row(0, 0x20, 0x10000, 0x180000, 'app0')] : same;
    rows.forEach((r, i) => f.set(r, 0x8000 + i * 32));
    f.fill(0x5a, 0x9000, 0x9100);
    if (kind === 'meshcore') { text(0xc90100, '/identity/_main.id'); text(0xc92000, '/contacts3'); f.fill(0xc0, 0xc93000, 0xc94000); f.fill(0xdb, 0xca0000, 0xca0800); }
    if (kind === 'nvskey') { text(0x9200, 'mc_id'); text(0xc90100, '/contacts3'); }
    // a whole image in a slot: one segment, with a text in it. otadata: which slot starts
    const app = (at, t) => { f.set([0xe9, 1], at); f.set(le(0x3c000000, 0x8000), at + 24); text(at + 0x400, t); };
    const start = (n) => { let c = 0; for (const x of le(n)) { c ^= x; for (let k = 0; k < 8; k++) c = (c >>> 1) ^ (c & 1 ? 0xedb88320 : 0); } f.set(le(n), 0xe000); f.set(le(~c), 0xe01c); };
    if (kind === 'heltec') app(0x10000, 'Heltec V4 R8 TFT');
    if (kind === 'ms-v4') app(0x10000, 'MSFW-ID:heltec_v4_touch:2.4.19; T-Deck');
    if (kind === 'ms-r8-slot2') { app(0x10000, 'LilyGo T-Deck'); app(0x650000, 'MSFW-ID:heltec_v4_r8_touch:2.4.19;'); start(2); }
    if (kind === 'leftover') { app(0x10000, 'MSFW-ID:' + own + ':2.4.20;'); app(0x650000, 'MSFW-ID:heltec_v4_touch:2.4.19;'); text(0x30000, 'MSFW-ID:heltec_v4_touch:2.4.18;'); start(1); }
    if (kind === 'little') text(0xc90008, 'littlefs');
    if (kind === 'other') text(0x410100, '/contacts3');
    sim.before = f.slice(); sim.writes = 0; sim.erased = []; sim.fault = {}; sim.file = null;
  };
  sim.equal = (a, b, from, to) => { for (let i = from; i < to; i++) if (a[i] !== b[i]) return false; return true; };
}
module.exports = fakeRadio;
