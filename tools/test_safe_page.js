// Runs the backup-first install page (web/flasher/board.html, safe/flash.js) in Chromium against a made-up ESP32-S3 that
// speaks the real USB protocol: 16 MB of flash, dropped bytes, a cable pulled out, every storage layout.
//
//   python3 tools/release.py --channel stable --boards tdeck --no-build --map-dir '' --dist /tmp/dist
//   node tools/test_safe_page.js /tmp/dist [picture folder] [board slug]
// A board whose page names a CH340 has a serial chip in between (ThinkNode M9): closing the port does not reset it, and only RTS without
// DTR does; the page then changes to 921600 baud.
const http = require('http'), fs = require('fs'), path = require('path'), { chromium } = require('playwright');
const root = process.argv[2], pics = process.argv[3], slug = process.argv[4] || 'lilygo-tdeck';
let serial = false;
const TYPES = { '.html': 'text/html', '.js': 'text/javascript', '.json': 'application/json', '.png': 'image/png' };
const server = http.createServer((q, r) => {
  let f = path.join(root, decodeURIComponent(new URL(q.url, 'http://x').pathname));
  if (f.endsWith('/')) f += 'index.html';
  if (!f.startsWith(path.resolve(root)) || !fs.existsSync(f)) { r.writeHead(404); return r.end(); }
  r.writeHead(200, { 'content-type': TYPES[path.extname(f)] || 'application/octet-stream' }); fs.createReadStream(f).pipe(r);
});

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

(async () => {
  await new Promise((r) => server.listen(0, '127.0.0.1', r));
  const url = `http://127.0.0.1:${server.address().port}/firmware/${slug}/`;
  const br = await chromium.launch(), errs = []; let failed = 0;
  const ok = (c, t) => { console.log((c ? 'PASS  ' : 'FAIL  ') + t); if (!c) failed++; };
  const usb = +/"usb": (\d+)/.exec(fs.readFileSync(path.join(root, 'firmware', slug, 'index.html'), 'utf8'))[1];
  serial = usb === 0x1a86;
  const parts = JSON.parse(fs.readFileSync(path.join(root, 'firmware', slug, 'stable-update.json'))).builds[0].parts
    .map((p) => ({ at: p.offset, b64: fs.readFileSync(path.join(root, 'firmware', slug, p.path)).toString('base64') }));
  // Every story has its own page and its own radio, so they run side by side.
  const story = async (job) => {
    const pg = await br.newPage({ viewport: { width: 1280, height: 900 }, deviceScaleFactor: 2 });
    pg.on('pageerror', (e) => errs.push(String(e)));
    pg.on('console', (m) => { if (m.type() === 'error' && !/fonts|404/.test(m.text())) errs.push(m.text()); });
    pg.on('crash', () => { console.log('FAIL  the page crashed'); process.exit(1); });
    await pg.addInitScript((u) => { window.simUsb = u; }, usb);
    await pg.addInitScript(fakeRadio, serial);
    const open = async (kind, set) => { await pg.goto(url, { waitUntil: 'networkidle' }); await pg.evaluate(([k, s, o]) => { sim.make(k, o); Object.assign(sim, s || {}); }, [kind, set, slug.replace(/-/g, '_')]); };
    const on = (s) => pg.isEnabled(s), txt = (s) => pg.innerText(s);
    const press = async (b, say, want) => { await pg.click(b); await pg.waitForFunction(([s, w]) => new RegExp(w).test(document.querySelector(s).textContent), [say, want], { timeout: 180000 }); await pg.waitForTimeout(60); return txt(say); };
    const shot = async (n) => { if (pics) await pg.screenshot({ path: path.join(pics, n + '.png'), fullPage: true }); };
    const connect = async (want) => { await pg.check('#own'); return press('#go-connect', '#say-connect', want); };
    const installed = () => pg.evaluate(async (ps) => { for (const p of ps) { const d = new Uint8Array(await (await fetch('data:;base64,' + p.b64)).arrayBuffer()); if (!sim.equal(sim.flash.subarray(p.at, p.at + d.length), d, 0, d.length)) return false; } return true; }, parts);
    const kept = (from, to) => pg.evaluate(([a, b]) => sim.equal(sim.flash, sim.before, a, b), [from, to]);
    await job({ pg, open, on, txt, press, shot, connect, installed, kept });
    await pg.close();
  };
  const other = (kind, erased, said) => story(async ({ pg, open, on, txt, press, shot, connect, installed }) => {
    let t;
    await open(kind); t = await connect('connected'); ok(t.includes(said), kind + ': ' + t);
    await press('#go-copy', '#say-copy', 'Saved as');
    ok(!(await on('#go-install')) && await pg.isVisible('#yes-row'), kind + ': install waits for a second yes: ' + await txt('#keeps'));
    if (kind === 'other') await shot('6-other-layout');
    await pg.check('#yes'); await press('#go-install', '#say-install', 'is installed');
    ok(await installed() && await pg.evaluate((n) => sim.erased.length === n && sim.flash.subarray(0xc90000, 0xff0000).every((x) => x === 0xff), erased), kind + ': installed, old storage cleared');
  });
  process.exitCode = 1;   // until every story has ended
  br.on('disconnected', () => { console.log('the browser is gone'); process.exit(1); });
  await Promise.all([
    story(async ({ pg, open, on, txt, press, shot, connect, installed, kept }) => {
      await open('meshcore');
      ok(!(await on('#go-connect')) && !(await on('#go-copy')) && !(await on('#go-install')) && !(await on('#go-back')), 'nothing can be pressed before the first step');
      await shot('1-start');
      await connect('connected');
      ok(await on('#go-copy') && !(await on('#go-install')), 'connected: only the copy can be made, not the install');
      await pg.evaluate(() => { sim.cancel = true; });
      await press('#go-copy', '#say-copy', 'Choose where');
      ok(!(await on('#go-install')), 'no place chosen for the file: no install');
      await pg.evaluate(() => { sim.fault = { flip: 0x104000, pull: 0x188000, lose: new Set([0x20200, 0x20400, 0x1ffe00]), gone: new Set([0x54000]) }; });
      await pg.click('#go-copy'); await pg.waitForSelector('#bar-copy:not([hidden])'); await shot('2-copying');
      await pg.waitForFunction(() => /Saved as|not|could/.test(document.querySelector('#say-copy').textContent), null, { timeout: 180000 });
      ok(await pg.evaluate(() => sim.file && sim.file.length === 0x1000000 && sim.equal(sim.file, sim.before, 0, 0x1000000) && sim.fault.flip === -1 && sim.fault.pull === -1 && !sim.fault.lose.size && !sim.fault.gone.size), 'the file equals the radio, byte for byte, after a wrong byte, lost bytes, a lost packet and a pulled cable: ' + await txt('#say-copy'));
      ok(await pg.evaluate(() => sim.writes === 0 && sim.equal(sim.flash, sim.before, 0, 0x1000000)), 'copying changed nothing on the radio');
      ok(/identity and contacts/.test(await txt('#keeps')) && await on('#go-install'), await txt('#keeps'));
      await shot('3-copied');
      await pg.evaluate(() => { sim.fault = { badWrite: 1 }; });
      let t = await press('#go-install', '#say-install', 'is installed|stopped|could');
      ok(/is installed/.test(t) && await installed(), 'every part is in place after one was written wrong: ' + t);
      ok(await pg.evaluate(() => !!sim.dog) === !serial, serial ? 'restarted through its serial chip' : 'restarted by its watchdog');
      ok(await kept(0x9000, 0xe000) && await kept(0xc90000, 0xff0000), 'settings and storage are untouched');
      ok(await pg.evaluate(() => sim.erased.length === 0), 'nothing was erased');
      if (serial) ok(await pg.evaluate(() => sim.fast === 921600 && sim.resets > 0), 'the serial chip ran at 921600 baud');
      await shot('4-installed');
      const file = Buffer.from(await pg.evaluate(async () => { const r = new FileReader(); return new Promise((d) => { r.onload = () => d(r.result.split(',')[1]); r.readAsDataURL(new Blob([sim.file])); }); }), 'base64');
      await pg.setInputFiles('#file', { name: 'x.bin', mimeType: 'application/octet-stream', buffer: file });
      ok(!(await on('#go-back')), 'putting back waits for the tick');
      await pg.setInputFiles('#file', { name: slug + '-backup-2026-12-27-FFFF (1).bin', mimeType: 'application/octet-stream', buffer: file }); await pg.check('#back-yes');
      const w1 = await pg.evaluate(() => sim.writes);
      let q = await press('#go-back', '#say-back', 'another radio|is back|answer');
      ok(/ends in FFFF, this one in 2B1A/.test(q) && await pg.isVisible('#any-row') && w1 === await pg.evaluate(() => sim.writes), 'a copy of another radio: ' + q);
      await pg.setInputFiles('#file', { name: slug + '-backup-2026-12-27-2B1A.bin', mimeType: 'application/octet-stream', buffer: file });
      ok(!(await pg.isVisible('#any-row')), 'choosing another file starts over');
      await pg.check('#back-yes'); await pg.evaluate(() => { sim.fault = { pullWrite: 1 }; });
      t = await press('#go-back', '#say-back', 'is back|stopped|answer');
      ok(await kept(0, 0x1000000), 'the radio is as it was, byte for byte, after a pulled cable: ' + t);
      await shot('5-back');

      for (const [n, buf, w] of [['a short file', file.subarray(0, 1000), 'not a full copy'], ['16 MB of zeros', Buffer.alloc(0x1000000), 'does not hold']]) {
        await pg.setInputFiles('#file', { name: 'x.bin', mimeType: 'application/octet-stream', buffer: buf }); await pg.check('#back-yes');
        const w0 = await pg.evaluate(() => sim.writes);
        t = await press('#go-back', '#say-back', w); ok(w0 === await pg.evaluate(() => sim.writes), n + ' is refused: ' + t);
      }
    }),
    other('other', 2, 'differently'), other('little', 2, 'can stay'),
    story(async ({ pg, open, txt, press, connect }) => {
      await open('nvskey'); await connect('connected'); await press('#go-copy', '#say-copy', 'Saved as');
      ok(/identity/.test(await txt('#keeps')) && !(await pg.isVisible('#yes-row')), 'a key kept in the settings area counts: ' + await txt('#keeps'));
    }),
    story(async ({ pg, open, on, txt, press, connect }) => {
      await open('blank'); await connect('connected'); await press('#go-copy', '#say-copy', 'Saved as');
      ok(/Nothing is stored/.test(await txt('#keeps')) && await on('#go-install'), 'blank storage: ' + await txt('#keeps'));
    }),
    story(async ({ pg, open, on, shot, connect }) => {
      let t;
      await open('menu'); t = await connect('several programs');
      ok(!(await on('#go-copy')) && !(await on('#go-install')), 'several programs on the radio: ' + t);
      await open('meshcore', { flashId: 0x1740ef }); t = await connect('storage, a'); ok(!(await on('#go-copy')), '8 MB radio: ' + t);
      await open('meshcore', { chipId: 5 }); t = await connect('chip is|did not answer'); ok(!(await on('#go-copy')), 'another chip: ' + t);
      await open('meshcore', { psram: 2 }); t = await connect('2 MB of memory'); ok(!(await on('#go-copy')), 'a Heltec V4: ' + t);
      await open('meshcore', { usb: 0x10c4 }); t = await connect('another USB chip'); ok(!(await on('#go-copy')), 'another USB chip: ' + t);
      await open('meshcore', { none: true }); t = await connect('No radio'); ok(true, t);

      await pg.setViewportSize({ width: 390, height: 844 }); await open('meshcore'); await shot('7-phone');
      ok(await pg.evaluate(() => document.documentElement.scrollWidth <= innerWidth), 'fits a phone');
    }),
    story(async ({ pg, open, on, press, connect }) => {   // the same memory as ours: only its firmware tells
      for (const [kind, want] of [['heltec', /for a Heltec V4,/], ['ms-v4', /for a Heltec V4,/], ['ms-r8-slot2', /for a Heltec V4-R8,/]]) {
        await open(kind); await connect('connected');
        const t = await press('#go-copy', '#say-copy', 'Heltec|Saved as');
        ok(want.test(t) && !(await on('#go-install')) && !(await on('#go-copy')) && await pg.evaluate(() => sim.writes === 0), kind + ': ' + t);
      }
    }),
    story(async ({ pg, open, on, press, connect }) => {
      await open('leftover'); await connect('connected');
      const t = await press('#go-copy', '#say-copy', 'Heltec|Saved as');
      ok(/Saved as/.test(t), 'our own radio with old bytes of a V4: ' + t);
    }),
    story(async ({ pg, open, on, txt, press, connect, installed, kept }) => {   // the power goes, and stays off, in the middle
      await open('meshcore'); await connect('connected'); await press('#go-copy', '#say-copy', 'Saved as');
      await pg.evaluate(() => { sim.fault = { pullWrite: 4 }; });
      let t = await press('#go-install', '#say-install', 'is installed|stopped');
      ok(/stopped before the end/.test(t) && !(await installed()), 'power cut while installing: ' + t);
      t = await press('#go-connect', '#say-connect', 'The same radio|another radio|did not answer');
      ok(/The same radio/.test(t) && await on('#go-install'), 'connected again: ' + t);
      t = await press('#go-install', '#say-install', 'is installed');
      ok(await installed() && await kept(0x9000, 0xe000) && await kept(0xc90000, 0xff0000), 'the second try finishes it, storage untouched: ' + t);
    }),
  ]);
  ok(!errs.length, 'no page errors ' + errs.join(' | '));
  console.log(failed ? failed + ' FAILED' : 'all passed');
  br.removeAllListeners('disconnected'); await Promise.race([br.close(), new Promise((r) => setTimeout(r, 3000))]); server.close(); process.exit(failed ? 1 : 0);
})().catch((e) => { console.error(e); process.exit(1); });
