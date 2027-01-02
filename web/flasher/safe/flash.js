// Install page for a radio that may hold somebody's contacts and private key: check the radio, copy all of it to the
// owner's computer, install, and put the copy back. Nothing read from the radio leaves this page except into the file
// the owner saves. Filled in by tools/release.py through window.MS (board.html).
import { ESPLoader, Transport } from '../esptool/esptool.js';

const FLASH = 0x1000000, PIECE = 0x100000, ASK = 0x4000, PACKET = 256, TABLE = 0x8000;
const NVS = { off: 0x9000, size: 0x5000 }, STORE = { off: 0xc90000, size: 0x360000 };
const MS = window.MS, $ = (id) => document.getElementById(id);
const dir = new URL(MS.base + MS.board.slug + '/', location.href);

// ---- what a flash image says about itself (pure functions, exported for the test)

export function partitions(b) {
  const v = new DataView(b.buffer, b.byteOffset, b.byteLength), out = [];
  for (let i = 0; i + 32 <= Math.min(b.length, 0xc00); i += 32) {
    if (b[i] !== 0xaa || b[i + 1] !== 0x50) break;
    let name = '';
    for (let k = 12; k < 28 && b[i + k]; k++) name += String.fromCharCode(b[i + k]);
    out.push({ type: b[i + 2], sub: b[i + 3], off: v.getUint32(i + 4, true), size: v.getUint32(i + 8, true), name });
  }
  return out;
}

// 'same': storage sits where MeshSonar keeps it. 'launcher': other programs share the flash. 'other': another layout.
export function layout(table) {
  const p = partitions(table), at = (t, s, w) => p.some((x) => x.type === t && x.sub === s && x.off === w.off && x.size === w.size);
  if (!p.length) return 'none';
  if (p.some((x) => x.type === 0 && x.sub === 0x20)) return 'launcher';
  return at(1, 0x02, NVS) && at(1, 0x82, STORE) ? 'same' : 'other';
}

function has(b, from, to, text) {
  const t = Array.from(text, (c) => c.charCodeAt(0));
  let i = b.indexOf(t[0], from);
  while (i >= 0 && i < to) {
    let k = 1;
    while (k < t.length && b[i + k] === t[k]) k++;
    if (k === t.length) return true;
    i = b.indexOf(t[0], i + 1);
  }
  return false;
}

// What the copy holds. key: MeshCore's identity file. people: its contact list. blank: nothing was ever stored.
export function contents(img) {
  const a = STORE.off, z = a + STORE.size;
  const other = has(img, a, a + 0x2000, 'littlefs');
  let blank = true;
  for (let i = a; i < z && blank; i++) blank = img[i] === 0xff;
  const inNvs = has(img, NVS.off, NVS.off + NVS.size, 'mc_id');
  return { other, blank, inNvs, key: inNvs || (!other && has(img, a, z, '/identity/_main.id')), people: !other && has(img, a, z, '/contacts3') };
}

// The program the radio starts, as the bytes of that one image: old names in leftover bytes must not count.
export function running(img) {
  const v = new DataView(img.buffer, img.byteOffset, img.byteLength), p = partitions(img.subarray(TABLE, TABLE + 0x1000));
  const slots = p.filter((x) => x.type === 0 && x.sub >= 0x10 && x.sub < 0x20).sort((a, b) => a.sub - b.sub);
  const whole = (x) => {
    if (!x || img[x.off] !== 0xe9) return null;
    let at = x.off + 24;
    for (let n = img[x.off + 1]; n > 0; n--) { if (at + 8 > x.off + x.size) return null; at += 8 + v.getUint32(at + 4, true); }
    return at <= x.off + x.size ? img.subarray(x.off, at) : null;
  };
  const crc = (at) => { let c = 0; for (let i = 0; i < 4; i++) { c ^= img[at + i]; for (let k = 0; k < 8; k++) c = (c >>> 1) ^ (c & 1 ? 0xedb88320 : 0); } return ~c >>> 0; };
  const ota = p.find((x) => x.type === 1 && x.sub === 0);
  let seq = 0;
  if (ota) for (const at of [ota.off, ota.off + 0x1000]) {   // as the bootloader does: the higher count with a right checksum
    const n = v.getUint32(at, true);
    if (n !== 0xffffffff && n > seq && crc(at) === v.getUint32(at + 28, true)) seq = n;
  }
  const first = seq && slots.length ? slots[(seq - 1) % slots.length] : p.find((x) => x.type === 0 && x.sub === 0) || slots[0];
  return whole(first) || p.filter((x) => x.type === 0).map(whole).find(Boolean) || null;
}

// The other radio the running firmware is for, '' = ours or not known. MeshSonar names its board in every image; MeshCore's
// Heltec V4 builds name theirs. A V4 has the same chip, storage and layout, a V4-R8 also the same memory.
export function otherRadio(img, board) {
  const app = running(img);
  if (!app) return '';
  const t = new TextDecoder('latin1').decode(app), m = /MSFW-ID:([a-z0-9_]+):/.exec(t);
  if (m) return m[1] === board.slug.replace(/-/g, '_') ? '' : RADIOS[m[1]] || m[1];
  const l = t.toLowerCase();
  return l.includes('heltec v4') && !board.names.some((n) => l.includes(n)) ? 'Heltec V4' : '';
}
const RADIOS = { heltec_v4_touch: 'Heltec V4', heltec_v4_r8_touch: 'Heltec V4-R8', lilygo_tdeck: 'T-Deck', thinknode_m9: 'ThinkNode M9' };

export function fileFault(b) {
  if (b.length !== FLASH) return 'This is not a full copy of a radio: it has ' + b.length.toLocaleString() + ' bytes, a copy has 16,777,216.';
  if (b[0] !== 0xe9 || b[TABLE] !== 0xaa || b[TABLE + 1] !== 0x50) return 'This file does not hold a radio\'s firmware.';
  return '';
}

const words = (...n) => { const d = new DataView(new ArrayBuffer(n.length * 4)); n.forEach((x, i) => d.setUint32(i * 4, x, true)); return new Uint8Array(d.buffer); };
const hex = (b) => Array.from(b, (x) => x.toString(16).padStart(2, '0')).join('');

// MD5 as the chip computes it; the browser has none of its own.
const TURN = [7, 12, 17, 22, 5, 9, 14, 20, 4, 11, 16, 23, 6, 10, 15, 21], SINE = Int32Array.from({ length: 64 }, (_, i) => Math.floor(Math.abs(Math.sin(i + 1)) * 2 ** 32));
export function md5(b) {
  const p = new Uint8Array((((b.length + 8) >> 6) + 1) * 64), v = new DataView(p.buffer), m = new Int32Array(16), s = [0x67452301, 0xefcdab89 | 0, 0x98badcfe | 0, 0x10325476];
  p.set(b); p[b.length] = 0x80; v.setUint32(p.length - 8, b.length * 8, true); v.setUint32(p.length - 4, Math.floor(b.length / 2 ** 29), true);
  for (let o = 0; o < p.length; o += 64) {
    for (let i = 0; i < 16; i++) m[i] = v.getInt32(o + i * 4, true);
    let [a, c, d, e] = s;
    for (let i = 0; i < 64; i++) {
      const q = i >> 4;
      const f = q === 0 ? (c & d) | (~c & e) : q === 1 ? (e & c) | (~e & d) : q === 2 ? c ^ d ^ e : d ^ (c | ~e);
      const g = q === 0 ? i : q === 1 ? (5 * i + 1) & 15 : q === 2 ? (3 * i + 5) & 15 : (7 * i) & 15;
      const x = (f + a + SINE[i] + m[g]) | 0, n = TURN[q * 4 + (i & 3)];
      a = e; e = d; d = c; c = (c + ((x << n) | (x >>> (32 - n)))) | 0;
    }
    s[0] = (s[0] + a) | 0; s[1] = (s[1] + c) | 0; s[2] = (s[2] + d) | 0; s[3] = (s[3] + e) | 0;
  }
  return words(...s);
}
const EMPTY = hex(md5(new Uint8Array(ASK).fill(0xff)));

// ---- the radio

let port = null, transport = null, loader = null, lost = false, slow = false;
const log = [];
const term = { clean() {}, write(t) { log.push(t); }, writeLine(t) { log.push(t + '\n'); if (log.length > 4000) log.splice(0, 2000); $('log').textContent = log.slice(-400).join(''); } };

async function hangUp() {
  const t = transport;
  transport = loader = null;
  if (t) { try { await t.disconnect(); } catch (e) { /* the cable is out */ } }
}

async function dial() {
  await hangUp();
  lost = false;
  if (!port.connected && port.connected !== undefined) {   // came back from a reset as a new port
    const was = port.getInfo();
    port = (await navigator.serial.getPorts()).find((p) => p.connected && p.getInfo().usbVendorId === was.usbVendorId) || port;
  }
  transport = new Transport(port, false);
  transport.setDeviceLostCallback(() => { lost = true; });
  // The chip's own USB has no line speed. A serial chip is switched to 921600 baud, and stays at 115200 after two faults.
  loader = new ESPLoader({ transport, baudrate: slow || port.getInfo().usbVendorId === 0x303a ? 115200 : 921600, terminal: term });
  await loader.main();
}

// Chrome on a Mac loses bytes when the radio sends 4 KB at once, as the library's readFlash asks for: about once a second, and more often
// where the storage is empty (0xff); measured on a T-Deck Plus, 0 lost at 256 bytes on the worst part. So the page takes 256
// bytes at a time and confirms each. 16 KB are compared with the chip's MD5, and asked for again when they differ, without a restart.
async function readOnce(at, size) {
  await loader.checkCommand('read flash', loader.ESP_READ_FLASH, words(at, size, PACKET, 1));
  const b = new Uint8Array(size);
  for (let n = 0; n < size;) {
    const p = await transport.read(700);
    if (p.length !== PACKET) throw new Error(p.length + ' bytes came instead of ' + PACKET);
    b.set(p, n); n += PACKET;
    await transport.write(words(n));
  }
  const sum = await transport.read(700);
  if (hex(sum) !== hex(md5(b))) throw new Error('the checksum differs');
  return b;
}
async function read(at, size) {
  for (let turn = 0; ; turn++) {
    try { return await readOnce(at, size); } catch (e) {
      term.writeLine('Asking again for 0x' + at.toString(16) + ': ' + (e.message || e));
      if (lost || turn >= 7) throw e;
      await settle();
    }
  }
}

// The chip may still be sending, or waiting for a receipt: a receipt for more than it sent ends that. Then it has to answer again.
async function settle() {
  for (let turn = 0; ; turn++) {
    try {
      await transport.write(words(0xffffffff));
      await transport.drainInput(60, 1000);
      await loader.readReg(loader.chip.MAC_EFUSE_REG, 500);
      return;
    } catch (e) { if (lost || turn >= 3) throw e; }
  }
}

async function connect() {
  port = await navigator.serial.requestPort();
  slow = false;
  await dial();
  const chip = loader.chip.CHIP_NAME, size = await loader.detectFlashSize();
  if (port.getInfo().usbVendorId !== MS.board.usb) throw new Stop('This is not a ' + MS.board.short + ': it has another USB chip. Nothing was changed.');
  if (chip !== 'ESP32-S3') throw new Stop('This is not a ' + MS.board.short + ': its chip is ' + chip + '. Nothing was changed.');
  if (size !== '16MB') throw new Stop('This radio has ' + (size || 'an unknown amount of') + ' storage, a ' + MS.board.short + ' has 16MB. Nothing was changed.');
  if (await loader.chip.getPsramCap(loader) === 2) throw new Stop('This is not a ' + MS.board.short + ': it has 2 MB of memory, a ' + MS.board.short + ' has 8 MB. Nothing was changed.');
  const mac = String(await loader.chip.readMac(loader)).toUpperCase();
  return { mac, layout: layout(await read(TABLE, 0x1000)) };
}

class Stop extends Error {}

// Reads one piece. When asking again does not help, or the cable was out, it connects anew and goes on where it was.
async function readPiece(at, tick) {
  const b = new Uint8Array(PIECE).fill(0xff);
  let n = 0;
  for (let turn = 0; ; turn++) {
    try {
      if (!loader || lost) await dial();
      while (n < PIECE) {
        // empty storage is not sent: the chip's MD5 says that all 16 KB are 0xff
        if (await loader.flashMd5sum(at + n, ASK) !== EMPTY) b.set(await read(at + n, ASK), n);
        n += ASK; tick(at + n);
      }
      return b;
    } catch (e) {
      term.writeLine('Piece at 0x' + (at + n).toString(16) + ': ' + (e.message || e));
      await hangUp();
      slow = turn >= 1;
      if (turn >= 3) throw new Stop('The radio stopped answering at ' + Math.round((at + n) / FLASH * 100) + '%. Use another USB cable or port, press Connect, and start the copy again. Nothing was changed.');
      await new Promise((r) => setTimeout(r, 800));
    }
  }
}

// ---- the page

let radio = null, copy = null, saved = false, state = null, busy = false, feed = null;
let half = '';   // address of the radio whose installation stopped before the end

function say(id, text, kind) { const e = $(id); e.textContent = text; e.className = 'say' + (kind ? ' ' + kind : ''); e.hidden = !text; }
function bar(id, part, text) {
  const e = $(id); e.hidden = part == null;
  if (part != null) { e.querySelector('i').style.width = (part * 100).toFixed(1) + '%'; e.querySelector('span').textContent = text; e.setAttribute('aria-valuenow', Math.round(part * 100)); }
}
function clock() { const t0 = performance.now(); return (part) => { const s = (performance.now() - t0) / 1000, left = part > 0.03 ? s / part - s : 0; return Math.round(part * 100) + '%' + (left > 90 ? ', about ' + Math.round(left / 60) + ' minutes left' : left > 5 ? ', under 2 minutes left' : ''); }; }

function draw() {
  const ok = 'serial' in navigator, fresh = state && !state.keep && !state.blank;
  $('unsup').hidden = ok;
  $('own').disabled = busy;
  $('go-connect').disabled = !ok || busy || !$('own').checked;
  $('go-copy').disabled = busy || !radio || radio.layout === 'launcher' || radio.layout === 'none' || saved;
  $('yes-row').hidden = !(saved && fresh);
  $('go-install').disabled = busy || !saved || !feed || (fresh && !$('yes').checked);
  $('go-back').disabled = !ok || busy || !$('file').files.length || !$('back-yes').checked;
  $('file').disabled = $('back-yes').disabled = $('yes').disabled = $('area').disabled = busy;
  document.querySelectorAll('.step').forEach((s) => s.classList.toggle('done', !!s.dataset.done));
}
function done(id, on) { if (on) $(id).dataset.done = '1'; else delete $(id).dataset.done; }

async function run(where, job) {
  if (busy) return;
  busy = true; draw();
  let lock = null;
  try { lock = await navigator.wakeLock.request('screen'); } catch (e) { /* the job works without it */ }
  try { await job(); } catch (e) {
    term.writeLine(String(e && e.stack || e));
    const none = e && e.name === 'NotFoundError';
    say(where, none ? 'No radio was picked. ' + MS.board.missing : e instanceof Stop ? e.message : 'The radio did not answer. ' + MS.board.missing, 'bad');
  }
  if (lock) lock.release().catch(() => {});
  busy = false; draw();
}

$('go-connect').onclick = () => run('say-connect', async () => {
  if (half) {   // finish it with the copy made before: the radio holds half an installation now
    say('say-connect', 'Connecting…');
    const r = await connect();
    if (r.mac === half) { radio = r; say('say-connect', 'The same radio. Your copy is safe: go on with step 4.', 'good'); say('say-install', ''); return; }
    await hangUp();
    throw new Stop('This is another radio. Connect the one whose installation stopped, or reload this page to start over.');
  }
  radio = copy = state = null; saved = false; $('yes').checked = false;
  ['s-connect', 's-copy', 's-install'].forEach((s) => done(s, false));
  say('say-copy', ''); say('say-install', ''); say('say-connect', 'Connecting…');
  radio = await connect();
  const l = radio.layout;
  if (l === 'launcher') { say('say-connect', 'This radio starts several programs from a menu. MeshSonar needs the whole radio, so this page stops here. Nothing was changed.', 'bad'); return; }
  if (l === 'none') { say('say-connect', 'This page could not read how the radio\'s storage is divided. If an installation stopped halfway, use "Put my old firmware back" below.', 'bad'); return; }
  done('s-connect', true);
  say('say-connect', 'Radio connected: ESP32-S3, 16 MB. Install only if it is a ' + MS.board.short + '. ' + (l === 'same' ? 'A MeshCore identity and contacts on it can stay.'
    : 'Its storage is laid out differently, so contacts can\'t be carried over. The copy in the next step can bring them back.'), l === 'same' ? 'good' : 'warn');
});

function fileName() { const d = new Date(), p = (n) => String(n).padStart(2, '0'); return MS.board.slug + '-backup-' + d.getFullYear() + '-' + p(d.getMonth() + 1) + '-' + p(d.getDate()) + '-' + radio.mac.replace(/:/g, '').slice(-4) + '.bin'; }

$('go-copy').onclick = () => run('say-copy', async () => {
  let handle = null;
  const name = fileName();
  if (window.showSaveFilePicker) {
    try { handle = await window.showSaveFilePicker({ suggestedName: name, types: [{ description: 'Radio copy', accept: { 'application/octet-stream': ['.bin'] } }] }); }
    catch (e) { if (e.name === 'AbortError') { say('say-copy', 'Choose where to save the copy to go on.', 'warn'); return; } }
  }
  if (!copy) {
    const img = new Uint8Array(FLASH), left = clock();
    say('say-copy', 'Copying. Leave the cable in and this page open.');
    for (let at = 0; at < FLASH; at += PIECE) img.set(await readPiece(at, (n) => bar('bar-copy', n / FLASH, left(n / FLASH))), at);
    const bad = fileFault(img);
    if (bad) { bar('bar-copy', null); throw new Stop('The copy is not complete. Press the button to copy again. Nothing was changed.'); }
    copy = img;
  }
  const what = otherRadio(copy, MS.board);
  if (what) { copy = radio = null; bar('bar-copy', null); done('s-connect', false); await hangUp(); throw new Stop('The firmware on this radio is for a ' + what + ', not a ' + MS.board.short + '. This page stops here. Nothing was changed.'); }
  say('say-copy', 'Saving the file…');
  try {
    if (handle) {
      const w = await handle.createWritable(); await w.write(copy); await w.close();
      const back = new Uint8Array(await (await handle.getFile()).arrayBuffer());
      if (back.length !== FLASH || back.some((x, i) => x !== copy[i])) throw new Error('the saved file differs');
    } else {
      const a = document.createElement('a'); a.href = URL.createObjectURL(new Blob([copy], { type: 'application/octet-stream' })); a.download = name; a.click();
    }
  } catch (e) { term.writeLine(String(e)); throw new Stop('The file could not be saved. Check for 16 MB of free space, then press the button again. Nothing was changed.'); }
  bar('bar-copy', null);
  saved = true; done('s-copy', true);
  const c = contents(copy), same = radio.layout === 'same';
  state = { keep: same && (c.key || c.people), blank: same && c.blank, clear: !same || c.other };
  say('say-copy', 'Saved as ' + (handle ? handle.name : name + ' in your downloads') + '. It holds this radio\'s private key: keep it to yourself.', 'good');
  $('keeps').textContent = state.keep ? 'The copy shows ' + (c.key && c.people ? 'a MeshCore identity and contacts' : c.key ? 'a MeshCore identity' : 'MeshCore contacts') + '. They stay on the radio.'
    : state.blank ? 'Nothing is stored on this radio yet. It starts with a new identity.'
    : 'No MeshCore identity or contacts that can be kept were found. The radio starts with a new identity and an empty contact list. If they are on a memory card, the radio asks about them when it starts.';
  $('keeps').hidden = false;
});

async function get(url, sum) {
  const r = await fetch(url, { cache: 'no-store' });
  if (!r.ok) throw new Stop('The firmware could not be downloaded. Check your internet connection and press the button again. Nothing was changed.');
  const b = new Uint8Array(await r.arrayBuffer());
  if (sum) {
    const h = Array.from(new Uint8Array(await crypto.subtle.digest('SHA-256', b)), (x) => x.toString(16).padStart(2, '0')).join('');
    if (h !== sum) throw new Stop('The download is damaged. Press the button again. Nothing was changed.');
  }
  return b;
}

// Writes the parts; the chip's MD5 of every part is compared with ours (esptool.js), and a failed part is written again.
async function write(parts, id) {
  const all = parts.reduce((n, p) => n + p.data.length, 0), left = clock();
  let before = 0;
  for (const p of parts) {
    for (let turn = 0; ; turn++) {
      try {
        if (!loader || lost) await dial();
        await loader.writeFlash({ fileArray: [p], flashSize: 'keep', flashMode: 'keep', flashFreq: 'keep', eraseAll: false, compress: true,
          reportProgress: (_, n, of) => { const x = (before + p.data.length * n / of) / all; bar(id, x, left(x)); } });
        break;
      } catch (e) {
        term.writeLine('Part at 0x' + p.address.toString(16) + ': ' + (e.message || e));
        await hangUp();
        slow = turn >= 1;
        if (turn >= 3) throw new Stop('Writing stopped before the end. The radio will not start until it is finished. Use another USB cable or port, press Connect, and do this step again. Your copy is safe.');
        await new Promise((r) => setTimeout(r, 800));
      }
    }
    before += p.data.length;
  }
}

// A radio put into install mode by hand stays in it after a plain reset over its own USB: only the chip's watchdog starts the firmware.
// The library has no watchdog reset for the ESP32-S3, so these are esptool's own steps: unlock, 2000 ticks, on, lock.
async function watchdog() {
  const RTC = 0x60008000;
  await loader.writeReg(RTC + 0xb0, 0x50d83aa1);
  await loader.writeReg(RTC + 0x9c, 2000);
  await loader.writeReg(RTC + 0x98, 0xd0000102 | 0);
  await loader.writeReg(RTC + 0xb0, 0);
  await new Promise((r) => setTimeout(r, 500));
}
async function restart() { try { await (MS.board.usb === 0x303a ? watchdog() : loader.after('hard_reset')); } catch (e) { /* the owner presses reset */ } await hangUp(); radio = null; }

$('go-install').onclick = () => run('say-install', async () => {
  say('say-install', 'Downloading MeshSonar ' + feed.version + '…');
  const m = await (await fetch(new URL('stable-update.json', dir), { cache: 'no-store' })).json(), parts = [];
  for (const p of m.builds[0].parts) parts.push({ address: p.offset, data: await get(new URL(p.path, dir), p.path.endsWith(feed.url.split('/').pop()) ? feed.sha256 : '') });
  const r = regions.find((x) => x.slug === $('area').value);
  if (r) parts.push({ address: maps.offset, data: await get(new URL(MS.base + 'maps/' + r.file, location.href), r.sha256) });
  half = radio.mac;
  say('say-install', 'Installing. Leave the cable in and this page open.');
  if (state.clear) {
    // Storage another firmware left behind: cleared, on the owner's second yes, with the copy already on their computer.
    if (!loader || lost) await dial();
    for (const s of contents(copy).inNvs ? [STORE] : [NVS, STORE]) {
      await loader.checkCommand('erase region', loader.ESP_ERASE_REGION, words(s.off, s.size), 0, 0, 120000);
    }
  }
  await write(parts, 'bar-install');
  half = ''; bar('bar-install', null); done('s-install', true);
  await restart();
  say('say-install', 'MeshSonar ' + feed.version + ' is installed. ' + MS.board.start, 'good');
});

$('go-back').onclick = () => run('say-back', async () => {
  const img = new Uint8Array(await $('file').files[0].arrayBuffer()), bad = fileFault(img);
  if (bad) throw new Stop(bad + ' Nothing was changed.');
  const what = otherRadio(img, MS.board);
  if (what) throw new Stop('This file is from a ' + what + ', not a ' + MS.board.short + '. Nothing was changed.');
  say('say-back', 'Connecting…');
  const now = await connect(), of = /-([0-9a-f]{4})(?: ?\(\d+\))?\.bin$/i.exec($('file').files[0].name);
  if (of && of[1].toUpperCase() !== now.mac.replace(/:/g, '').slice(-4) && !$('any-yes').checked) {
    $('any-row').hidden = false;
    throw new Stop('This copy is from another radio: its address ends in ' + of[1].toUpperCase() + ', this one in ' + now.mac.replace(/:/g, '').slice(-4) + '. Nothing was changed.');
  }
  say('say-back', 'Putting the copy back. Leave the cable in and this page open.');
  const parts = [];
  for (let at = 0; at < FLASH; at += PIECE) parts.push({ address: at, data: img.slice(at, at + PIECE) });
  await write(parts, 'bar-back');
  bar('bar-back', null);
  await restart();
  half = ''; $('back-yes').checked = $('any-yes').checked = false; $('any-row').hidden = true;
  say('say-back', 'The radio is back to the day of the copy. ' + MS.board.start, 'good');
});

// ---- version and map areas
let regions = [], maps = null;
fetch(new URL('stable.json', dir), { cache: 'no-store' }).then((r) => { if (!r.ok) throw 0; return r.json(); }).then((f) => {
  feed = f;
  $('ver').textContent = 'MeshSonar ' + f.version + ', ' + new Date(f.released).toLocaleDateString(undefined, { year: 'numeric', month: 'long', day: 'numeric' });
  f.notes.split('\n').filter((t) => t.trim()).forEach((t) => { const li = document.createElement('li'); li.textContent = t; $('notes').append(li); });
  draw();
}).catch(() => { $('ver').textContent = 'The version could not be loaded. Reload this page.'; });
Promise.all([fetch(new URL(MS.base + 'maps/index.json', location.href), { cache: 'no-store' }).then((r) => r.json()), fetch(new URL('partitions.json', dir), { cache: 'no-store' }).then((r) => r.json())]).then(([m, p]) => {
  if (!p.maps) return;
  maps = p.maps;
  regions = m.regions.filter((r) => r.size <= maps.size);
  regions.forEach((r) => $('area').add(new Option(r.name + ' (' + (r.size / 1048576).toFixed(1) + ' MB)', r.slug)));
  $('area-row').hidden = false;
}).catch(() => {});

['own', 'yes', 'back-yes', 'any-yes'].forEach((i) => { $(i).onchange = draw; });
$('file').onchange = () => { $('any-yes').checked = false; $('any-row').hidden = true; say('say-back', ''); draw(); };
window.addEventListener('beforeunload', (e) => { if (busy) e.preventDefault(); });
draw();
