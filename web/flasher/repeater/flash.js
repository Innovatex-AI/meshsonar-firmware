// Installs repeater firmware from a board page. window.MS.builds holds each firmware of the board, with its files, offsets and sums
// (builds.json, tools/repeaterpages.py). ESP32 over esptool-js, nRF52 over its serial bootloader (dfu/).
const MS = window.MS, $ = (id) => document.getElementById(id), hexOf = (b) => Array.from(b, (x) => x.toString(16).padStart(2, '0')).join('');
const nrf = MS.platform === 'nrf52', ok = 'serial' in navigator && !/Android|iPhone|iPad/.test(navigator.userAgent), pause = (ms) => new Promise((r) => setTimeout(r, ms));
let port = null, transport = null, loader = null, busy = false, found = '', slow = false;
const log = [], term = { clean() {}, write(t) { log.push(t); show(); }, writeLine(t) { log.push(t + '\n'); show(); } };
function show() { $('log').textContent = log.slice(-400).join(''); }
class Stop extends Error {}

const build = () => MS.builds[document.querySelector('input[name=kind]:checked')?.value || Object.keys(MS.builds)[0]];
function say(id, text, kind) { const e = $(id); e.textContent = text; e.className = 'say' + (kind ? ' ' + kind : ''); e.hidden = !text; }
function bar(x) { const e = $('bar'); e.hidden = x == null; if (x != null) { e.querySelector('i').style.width = x * 100 + '%'; e.querySelector('span').textContent = Math.round(x * 100) + '%'; e.setAttribute('aria-valuenow', Math.round(x * 100)); } }
function done(id, on) { $(id).classList.toggle('done', on); }
function draw() {
  $('unsup').hidden = ok;
  $('go-connect').disabled = !ok || busy;
  $('go-install').disabled = !ok || busy || (!nrf && (!found || (needsErase() && !$('fresh').checked)));
  document.querySelectorAll('input[name=kind]').forEach((i) => { i.disabled = busy; });
}
async function run(where, job) {
  if (busy) return;
  busy = true; draw();
  try { await job(); } catch (e) {
    term.writeLine(String(e && e.stack || e)); bar(null);
    say(where, e && e.name === 'NotFoundError' ? 'No board was picked. ' + MS.missing : e instanceof Stop ? e.message : 'The board did not answer. ' + MS.missing, 'bad');
  }
  busy = false; draw();
}
async function get(f) {
  const r = await fetch(new URL(f.name, new URL(build().dir, location.href))).catch(() => null);
  if (!r || !r.ok) throw new Stop('The firmware could not be downloaded. Check your internet connection and press Install again. Nothing was changed.');
  const b = new Uint8Array(await r.arrayBuffer());
  if (hexOf(new Uint8Array(await crypto.subtle.digest('SHA-256', b))) !== f.sha256) throw new Stop('The download is damaged. Press Install again. Nothing was changed.');
  return b;
}

// ---- ESP32
async function hangUp() { const t = transport; transport = loader = null; if (t) { try { await t.disconnect(); } catch (e) { /* the cable is out */ } } }
async function dial() {
  const { ESPLoader, Transport } = await import('../esptool/esptool.js');
  await hangUp();
  if (port.connected === false) { const v = port.getInfo().usbVendorId; port = (await navigator.serial.getPorts()).find((p) => p.connected && p.getInfo().usbVendorId === v) || port; }
  transport = new Transport(port, false);
  loader = new ESPLoader({ transport, baudrate: slow || port.getInfo().usbVendorId === 0x303a ? 115200 : 460800, terminal: term });
  await loader.main();
}
// What is on the board, told by the chip's own MD5 of the partition table: 'same' as the firmware to install, 'blank', or 'other'.
// With another table the storage moves, so the key can't stay.
const needsErase = () => !nrf && found && layout() === 'other';
function layout() { const b = build(); return b.table.md5 === found ? 'same' : b.table.blank === found ? 'blank' : 'other'; }
function tell() {
  if (nrf || !found) return;
  const l = layout();
  say('say-connect', l === 'same' ? 'Connected. This board has the same layout: a repeater\'s key, name and settings stay.' : l === 'blank' ? 'Connected. The board is empty, so it starts as a new repeater.'
    : 'Connected. Its storage is laid out differently, so the board has to be erased. Is it a repeater already? Then first save a backup with its key in repeater admin, and load it there afterwards.', l === 'other' ? 'warn' : 'good');
  $('fresh-row').hidden = l === 'blank'; $('fresh').checked = false;
  $('fresh-text').textContent = l === 'other' ? 'Erase everything on it and install. It gets a new key' : 'Start fresh: erase its key, name and settings first';
}
async function connectEsp() {
  found = ''; done('s-connect', false); done('s-install', false); say('say-install', ''); say('say-connect', 'Connecting…');
  port = await navigator.serial.requestPort();
  await dial();
  const b = build(), chip = loader.chip.CHIP_NAME, size = parseInt(await loader.detectFlashSize(), 10) * 1048576;
  if (chip !== b.chip) { await hangUp(); throw new Stop('This is not a ' + MS.name + ': its chip is ' + chip + ', not ' + b.chip + '. Nothing was changed.'); }
  if (size && size < b.need) { await hangUp(); throw new Stop('This board has ' + size / 1048576 + ' MB of storage, this firmware needs ' + Math.ceil(b.need / 1048576) + ' MB. Pick your exact board. Nothing was changed.'); }
  found = await loader.flashMd5sum(0x8000, b.table.size);
  done('s-connect', true); tell();
}
async function restart() {
  try {
    if (loader.chip.CHIP_NAME === 'ESP32-S3' && port.getInfo().usbVendorId === 0x303a) {   // only the watchdog ends install mode there, see safe/flash.js
      const at = 0x60008000;
      await loader.writeReg(at + 0xb0, 0x50d83aa1); await loader.writeReg(at + 0x9c, 2000); await loader.writeReg(at + 0x98, 0xd0000102 | 0); await loader.writeReg(at + 0xb0, 0); await pause(500);
    } else await loader.after('hard_reset');
  } catch (e) { /* the owner presses reset */ }
  await hangUp();
}
async function installEsp() {
  say('say-install', 'Downloading…');
  const b = build(), parts = [];
  for (const f of b.files) parts.push({ address: f.offset, data: await get(f) });
  const erase = $('fresh').checked, all = parts.reduce((n, p) => n + p.data.length, 0);
  let before = 0, erased = false;
  for (const p of parts) {
    for (let turn = 0; ; turn++) {
      try {
        if (!loader) await dial();
        if (erase && !erased) { say('say-install', 'Erasing. This takes up to a minute.'); await loader.eraseFlash(); erased = true; }
        say('say-install', 'Installing. Leave the cable in and this page open.');
        await loader.writeFlash({ fileArray: [p], flashSize: 'keep', flashMode: 'keep', flashFreq: 'keep', eraseAll: false, compress: true, reportProgress: (_, n, of) => bar((before + p.data.length * n / of) / all) });
        break;
      } catch (e) {
        term.writeLine('0x' + p.address.toString(16) + ': ' + (e.message || e)); await hangUp(); slow = true;
        if (turn >= 3) { found = ''; throw new Stop('Writing stopped before the end. Use another cable or USB port, press Connect and install again.'); }
        await pause(800);
      }
    }
    before += p.data.length;
  }
  bar(null); await restart(); found = ''; done('s-install', true);
  say('say-install', MS.version + ' is installed. If the board does not start, press its reset button.', 'good');
}

// ---- nRF52
async function touch() {
  const { Dfu } = await import('./dfu/dfu.js');
  port = await navigator.serial.requestPort();
  say('say-connect', 'Starting install mode…');
  await Dfu.forceDfuMode(port);
  done('s-connect', true); say('say-connect', 'The board restarts in install mode. Go on with step 2.', 'good');
}
async function installNrf() {
  const { Dfu } = await import('./dfu/dfu.js');
  done('s-install', false);
  port = await navigator.serial.requestPort();
  say('say-install', 'Downloading…');
  const zip = await get(build().files.find((f) => f.kind === 'dfu'));
  say('say-install', 'Installing. Leave the cable in and this page open.');
  try { await new Dfu(port).dfuUpdate(new Blob([zip]), (n) => bar(n / 100), { onStatus: (t) => term.writeLine(t) }); } catch (e) {
    term.writeLine(String(e)); throw new Stop('The board did not take it. Press its reset button twice, quickly, then press Install and choose the board again. Or copy the .uf2 file onto its drive: see below.');
  }
  bar(null); done('s-install', true); say('say-install', MS.version + ' is installed. The board restarts by itself.', 'good');
}

$('go-connect').onclick = () => run('say-connect', nrf ? touch : connectEsp);
$('go-install').onclick = () => run('say-install', nrf ? installNrf : installEsp);
if (!nrf) $('fresh').onchange = draw;
document.querySelectorAll('input[name=kind]').forEach((i) => { i.onchange = () => { tell(); draw(); }; });
window.addEventListener('beforeunload', (e) => { if (busy) e.preventDefault(); });
draw();
