// The Heltec pages (manifests for ESP Web Tools), the memory card zip, and the repeater installer, in Chromium.
//
//   node tools/test_pages.js <site address>      a copy of the site with /firmware/, its feeds and maps/index.json
const { chromium } = require('playwright'), crypto = require('crypto'), fakeRadio = require('./fake_radio.js'), site = process.argv[2].replace(/\/$/, '');
(async () => {
  const br = await chromium.launch(), errs = []; let failed = 0;
  const ok = (c, t) => { console.log((c ? 'PASS  ' : 'FAIL  ') + t); if (!c) failed++; };
  const open = async (path, usb) => {
    const pg = await br.newPage({ viewport: { width: 1280, height: 900 } });
    pg.on('pageerror', (e) => errs.push(path + ': ' + e));
    if (usb) { await pg.addInitScript((u) => { window.simUsb = u; }, usb); await pg.addInitScript(fakeRadio, false); }
    await pg.route('**/firmware/maps/index.txt', (r) => r.fulfill({ body: ['cmh', 'den', 'abi'].map((s) => s + '|n|1|2|3|4|8|13|4|x|' + s + '-20261108-slim.msmp').join('\n') + '\n' }));
    await pg.goto(site + '/firmware/' + path, { waitUntil: 'networkidle' });
    return pg;
  };
  for (const slug of ['heltec-v4-touch', 'heltec-v4-r8-touch']) {
    const pg = await open(slug + '/');
    const man = (id) => pg.evaluate(async (i) => { const e = document.querySelector('#' + i + ' esp-web-install-button'); return e && (await fetch(e.getAttribute('manifest'))).json(); }, id);
    await pg.waitForSelector('#do-keep esp-web-install-button');
    let m = await man('do-keep');
    ok(m.keep_data && !m.builds[0].parts.some((p) => /maps\//.test(p.path)), slug + ': nothing picked: keeps the data, no map: ' + m.builds[0].parts.map((p) => p.offset.toString(16)));
    await pg.click('#do-erase button'); ok(/Pick your area/.test(await pg.innerText('#area-say')), slug + ': erase asks for the area first');
    await pg.click('#area-map circle[data-slug=cmh]', { force: true }); await pg.waitForSelector('#do-map esp-web-install-button'); await pg.waitForSelector('#do-erase esp-web-install-button');
    ok(await pg.inputValue('#area') === 'cmh', slug + ': the map picks the area');
    const space = await pg.evaluate(() => Areas.space().offset);
    for (const id of ['do-keep', 'do-erase', 'do-map']) { m = await man(id); ok(m.builds[0].parts.some((p) => p.path.endsWith('/maps/cmh-20261108-slim.msmp') && p.offset === space) && !!m.keep_data === (id !== 'do-erase'), slug + ' ' + id + ': ' + m.version + ', ' + m.builds[0].parts.length + ' parts'); }
    if (await pg.isVisible('#chan')) { const v = m.version; await pg.selectOption('#chan', 'beta'); await pg.waitForTimeout(500); m = await man('do-keep'); ok(m.version !== v, slug + ': beta: ' + m.version); }
    await pg.close();
  }
  {
    const pg = await open('lilygo-tdeck/');
    const n = await pg.evaluate(() => [document.querySelectorAll('#area option').length - 2, MS.every]);
    ok(n[0] === n[1] && n[1] > 200, 'T-Deck: ' + n[0] + ' of ' + n[1] + ' maps fit without a card');
    await pg.route('**/*.msmp', async (r) => { const size = await pg.evaluate((u) => Areas.all().find((x) => u.endsWith(x.file)).size, r.request().url()); r.fulfill({ body: Buffer.alloc(size, 7) }); });
    await pg.click('#card summary'); await pg.fill('#card-find', 'colum'); await pg.check('#card-list input[value=cmh]'); await pg.check('#card-list input[value=den]', { force: true }).catch(() => {}); await pg.fill('#card-find', 'denver'); await pg.check('#card-list input[value=den]');
    const [dl] = await Promise.all([pg.waitForEvent('download'), pg.click('#card-some')]);
    const list = require('child_process').execFileSync('python3', ['-c', 'import sys,zipfile;z=zipfile.ZipFile(sys.argv[1]);assert z.testzip() is None;print(*z.namelist());print(z.read("meshsonar/maps/index.txt").decode())', await dl.path()], { encoding: 'utf8' });
    ok(/meshsonar\/maps\/cmh-/.test(list) && /meshsonar\/maps\/den-/.test(list) && !/abi/.test(list), 'card zip opens: ' + list.split('\n')[0]);
    await pg.close();
  }
  {
    const pg = await open('repeater/heltec-v4/', 0x303a), txt = (s) => pg.innerText(s);
    const bins = {}; await pg.evaluate(() => { for (const b of Object.values(MS.builds)) b.chip = 'ESP32-S3'; });
    // made-up files with right sums, and a partition table to compare
    const made = await pg.evaluate(async () => {
      const out = {}, hex = (b) => Array.from(new Uint8Array(b), (x) => x.toString(16).padStart(2, '0')).join('');
      for (const [k, b] of Object.entries(MS.builds)) for (const f of b.files) { const d = new Uint8Array(f.kind === 'partitions' ? b.table.size : 5000).fill(k.charCodeAt(0) + f.offset % 101); f.sha256 = hex(await crypto.subtle.digest('SHA-256', d)); out[f.name] = [...d]; }
      return out;
    });
    for (const [n, d] of Object.entries(made)) bins[n] = Buffer.from(d);
    const sums = Object.fromEntries(Object.entries(bins).map(([n, d]) => [n, crypto.createHash('md5').update(d).digest('hex')]));
    await pg.evaluate((s) => { for (const b of Object.values(MS.builds)) b.table.md5 = s[b.files.find((f) => f.kind === 'partitions').name]; }, sums);
    await pg.route('**/maps/repeaters/**', (r) => r.fulfill({ headers: { 'access-control-allow-origin': '*' }, body: bins[r.request().url().split('/').pop()] }));
    const press = async (b, say, want) => { await pg.click(b); await pg.waitForFunction(([s, w]) => new RegExp(w).test(document.querySelector(s).textContent), [say, want], { timeout: 60000 }); await pg.waitForTimeout(60); return txt(say); };
    const inPlace = (kind) => pg.evaluate(([k, all]) => MS.builds[k].files.every((f) => all[f.name].every((x, i) => sim.flash[f.offset + i] === x)), [kind, made]);
    await pg.evaluate(() => { sim.flash.fill(0xff); });
    ok(!(await pg.isEnabled('#go-install')), 'repeater: no install before connecting');
    let t = await press('#go-connect', '#say-connect', 'Connected|not|answer'); ok(/is empty/.test(t), t);
    t = await press('#go-install', '#say-install', 'is installed|stopped|answer|could'); ok(/is installed/.test(t) && await inPlace('repeater') && !(await pg.evaluate(() => sim.erasedAll)), 'blank board: ' + t);
    await pg.evaluate(() => { sim.flash.fill(0x42, 0xc90000, 0xc90100); });
    t = await press('#go-connect', '#say-connect', 'Connected|not|answer'); ok(/stay/.test(t), t);
    await pg.evaluate(() => { sim.fault = { badWrite: 1 }; });
    t = await press('#go-install', '#say-install', 'is installed|stopped|answer'); ok(await inPlace('repeater') && await pg.evaluate(() => sim.flash[0xc90000] === 0x42 && !sim.erasedAll), 'again, one part written wrong first: storage stays: ' + t);
    t = await press('#go-connect', '#say-connect', 'Connected|not|answer'); await pg.check('input[value=observer]'); t = await txt('#say-connect');
    ok(/erased/.test(t) && !(await pg.isEnabled('#go-install')), 'another layout waits for a yes: ' + t);
    await pg.check('#fresh'); t = await press('#go-install', '#say-install', 'is installed|stopped|answer'); ok(await inPlace('observer') && await pg.evaluate(() => sim.erasedAll && sim.flash[0xc90000] === 0xff), 'erased and installed: ' + t);
    await pg.evaluate(() => { sim.chipId = 5; }); t = await press('#go-connect', '#say-connect', 'chip is|answer'); ok(!(await pg.isEnabled('#go-install')), 'another chip: ' + t);
    await pg.close();
  }
  {   // nRF52: the 1200 baud touch, then a made-up bootloader that takes MeshCore's serial install packets and checks each one
    const app = crypto.randomBytes(20000), dat = crypto.randomBytes(14), dir = require('fs').mkdtempSync(require('os').tmpdir() + '/nrf-');
    require('fs').writeFileSync(dir + '/app.bin', app); require('fs').writeFileSync(dir + '/app.dat', dat);
    require('fs').writeFileSync(dir + '/manifest.json', JSON.stringify({ manifest: { application: { bin_file: 'app.bin', dat_file: 'app.dat' } } }));
    require('child_process').execFileSync('python3', ['-I', '-m', 'zipfile', '-c', dir + '/p.zip', dir + '/app.bin', dir + '/app.dat', dir + '/manifest.json']);
    const zip = require('fs').readFileSync(dir + '/p.zip'); require('fs').rmSync(dir, { recursive: true });
    const pg = await open('repeater/rak-4631/', 0), txt = (s) => pg.innerText(s);
    await pg.addInitScript(() => {
      window.nrf = { opens: [], data: [], init: null, stopped: false, mute: false };
      const crc16 = (d) => { let c = 0xffff; for (const b of d) { c = ((c >> 8) & 0xff) | ((c << 8) & 0xff00); c ^= b; c ^= (c & 0xff) >> 4; c ^= (c << 12) & 0xffff; c ^= (c & 0xff) << 5; c &= 0xffff; } return c; };
      const make = () => { let buf = [], out; return { readable: null, writable: null,
        async open({ baudRate }) { nrf.opens.push(baudRate); buf = [];
          this.readable = new ReadableStream({ start: (c) => { out = c; } });
          this.writable = new WritableStream({ write: (u) => { if (nrf.mute) return; for (const b of u) { if (b !== 0xc0) { buf.push(b); continue; } if (!buf.length) continue;
            const f = []; for (let i = 0; i < buf.length; i++) f.push(buf[i] !== 0xdb ? buf[i] : buf[++i] === 0xdc ? 0xc0 : 0xdb); buf = [];
            const body = f.slice(0, -2); if (crc16(body) !== (f[f.length - 2] | f[f.length - 1] << 8)) { nrf.bad = true; continue; }
            const p = body.slice(4), op = p[0]; if (op === 3) nrf.start = p; if (op === 1) nrf.init = p.slice(4); if (op === 4) nrf.data.push(...p.slice(4)); if (op === 5) nrf.stopped = true;
            out.enqueue(new Uint8Array([0xc0, (((body[0] & 7) + 1) % 8) << 3, 0, 0, 0, 0xc0])); } } }); },
        async setSignals(s) { nrf.dtr = s.dataTerminalReady; }, async close() { this.readable = this.writable = null; }, getInfo: () => ({ usbVendorId: 0x239a }) }; };
      Object.defineProperty(navigator, 'serial', { value: { requestPort: async () => make(), getPorts: async () => [], addEventListener() {} } });
    });
    await pg.route('**/maps/repeaters/**', (r) => r.fulfill({ headers: { 'access-control-allow-origin': '*' }, body: zip })); await pg.reload({ waitUntil: 'networkidle' });
    await pg.evaluate(([size, sha256]) => Object.assign(MS.builds.repeater.files.find((x) => x.kind === 'dfu'), { size, sha256 }), [zip.length, crypto.createHash('sha256').update(zip).digest('hex')]);
    const press = async (b, s, re) => { await pg.click(b); await pg.waitForFunction(([x, y]) => new RegExp(y).test(document.querySelector(x).innerText), [s, re], { timeout: 40000 }); return txt(s); };
    let t = await press('#go-connect', '#say-connect', 'Go on|stopped|answer'); ok(/install mode/.test(t) && await pg.evaluate(() => nrf.opens[0] === 1200 && nrf.dtr === false), 'nRF52, into install mode: ' + t);
    t = await press('#go-install', '#say-install', 'is installed|did not take'); const got = await pg.evaluate(() => ({ data: nrf.data, init: nrf.init, stopped: nrf.stopped, bad: nrf.bad }));
    ok(/is installed/.test(t) && !got.bad && got.stopped && Buffer.from(got.data).equals(app) && Buffer.from(got.init.slice(0, 14)).equals(dat), 'nRF52 installed, every byte in place: ' + t);
    await pg.evaluate(() => { nrf.mute = true; }); t = await press('#go-install', '#say-install', 'did not take'); ok(/twice/.test(t) && await pg.isEnabled('#go-install'), 'nRF52, no answer: ' + t);
    await pg.close();
  }
  {
    const pg = await open('repeater/'), seen = () => pg.evaluate(() => [...document.querySelectorAll('.boards a')].filter((a) => a.offsetParent).map((a) => a.textContent));
    const n = (await seen()).length;
    for (const [q, w] of [['v3', 'V3'], ['t-beam', 'T-Beam Supreme'], ['tbeam', 'T-Beam 1W'], ['4631', 'WisBlock 4631, WisMesh'], ['xiao s3', 'XIAO ESP32-S3 with Wio-SX1262'], ['rak3312', 'WisBlock 3112']]) { await pg.fill('#find', q); const s = await seen(); ok(s.length < n && s.some((x) => x.startsWith(w)), 'search "' + q + '": ' + s.length + ' of ' + n); }
    await pg.fill('#find', 'zzz'); ok(await pg.isVisible('#none'), 'a name nobody has');
    await pg.close();
  }
  ok(!errs.length, 'no page errors ' + errs.join(' | ')); console.log(failed ? failed + ' FAILED' : 'all passed'); await br.close(); process.exit(failed ? 1 : 0);
})().catch((e) => { console.error(e); process.exit(1); });
