// Runs the backup-first install page (web/flasher/radio.html, safe/flash.js) in Chromium against a made-up ESP32-S3 that
// speaks the real USB protocol: 16 MB of flash, dropped bytes, a cable pulled out, every storage layout.
//
//   python3 tools/release.py --channel stable --boards tdeck --no-build --map-dir '' --dist /tmp/dist
//   node tools/test_safe_page.js /tmp/dist [picture folder] [board slug]
// A board whose page names a CH340 has a serial chip in between (ThinkNode M9): closing the port does not reset it, and only RTS without
// DTR does; the page then changes to 921600 baud.
const http = require('http'), fs = require('fs'), path = require('path'), { chromium } = require('playwright'), fakeRadio = require('./fake_radio.js');
const root = process.argv[2], pics = process.argv[3], slug = process.argv[4] || 'lilygo-tdeck';
let serial = false;
const TYPES = { '.html': 'text/html', '.js': 'text/javascript', '.json': 'application/json', '.css': 'text/css', '.png': 'image/png' };
const server = http.createServer((q, r) => {
  let f = path.join(root, decodeURIComponent(new URL(q.url, 'http://x').pathname));
  if (f.endsWith('/')) f += 'index.html';
  if (!f.startsWith(path.resolve(root)) || !fs.existsSync(f)) { r.writeHead(404); return r.end(); }
  r.writeHead(200, { 'content-type': TYPES[path.extname(f)] || 'application/octet-stream' }); fs.createReadStream(f).pipe(r);
});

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
    const connect = async (want) => { return press('#go-connect', '#say-connect', want); };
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
      ok(await on('#go-connect') && !(await on('#go-copy')) && !(await on('#go-install')) && !(await on('#go-back')), 'only Connect can be pressed at the start');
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
