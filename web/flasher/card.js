// "Only some areas" of the memory card part: the picked map packs and index.txt in one .zip, made in the browser (stored, not compressed: the packs are already packed).
(function () {
  var $ = function (i) { return document.getElementById(i); }, A = window.Areas, T = null, DATE = 0x5a21;   // one date for every file
  function crc(b) {
    if (!T) { T = new Uint32Array(256); for (var i = 0; i < 256; i++) { for (var c = i, k = 0; k < 8; k++) c = c & 1 ? c >>> 1 ^ 0xedb88320 : c >>> 1; T[i] = c >>> 0; } }
    for (var n = 0xffffffff, j = 0; j < b.length; j++) n = T[(n ^ b[j]) & 255] ^ n >>> 8;
    return ~n >>> 0;
  }
  function zip(files) {
    var out = [], dir = [], at = 0, enc = new TextEncoder();
    files.forEach(function (f) {
      var name = enc.encode(f.name), common = new DataView(new ArrayBuffer(26));
      [20, 0, 0, 0, DATE].forEach(function (x, i) { common.setUint16(i * 2, x, true); });
      common.setUint32(10, crc(f.data), true); common.setUint32(14, f.data.length, true); common.setUint32(18, f.data.length, true); common.setUint16(22, name.length, true);
      out.push(new Uint8Array([80, 75, 3, 4]), new Uint8Array(common.buffer), name, f.data);
      var tail = new DataView(new ArrayBuffer(14)); tail.setUint32(10, at, true);
      dir.push(new Uint8Array([80, 75, 1, 2, 20, 0]), new Uint8Array(common.buffer), new Uint8Array(tail.buffer), name);
      at += 30 + name.length + f.data.length;
    });
    var size = dir.reduce(function (n, d) { return n + d.length; }, 0), end = new DataView(new ArrayBuffer(22));
    end.setUint32(0, 0x06054b50, true); end.setUint16(8, files.length, true); end.setUint16(10, files.length, true); end.setUint32(12, size, true); end.setUint32(16, at, true);
    return new Blob(out.concat(dir, [new Uint8Array(end.buffer)]), { type: 'application/zip' });
  }
  function picked() { return [].map.call(document.querySelectorAll('#card-list input:checked'), function (i) { return A.all().find(function (r) { return r.slug === i.value; }); }); }
  function count() {
    var p = picked(), n = p.reduce(function (s, r) { return s + r.size; }, 0);
    $('card-some').disabled = !p.length; $('card-some').textContent = p.length ? 'Download ' + p.length + (p.length > 1 ? ' maps, ' : ' map, ') + A.mb(n) : 'Tick your areas';
  }
  A.on(function () {
    if (!$('card-list').children.length) A.all().slice().sort(function (a, b) { return a.name.localeCompare(b.name); }).forEach(function (r) {
      var l = document.createElement('label'), i = document.createElement('input'); i.type = 'checkbox'; i.value = r.slug; l.append(i, r.name); $('card-list').append(l);
    });
    count();
  });
  $('card-list').onchange = count;
  $('card-find').oninput = function () { var q = this.value.trim().toLowerCase(); document.querySelectorAll('#card-list label').forEach(function (l) { l.hidden = q && !l.textContent.toLowerCase().includes(q); }); };
  $('card-some').onclick = async function () {
    var p = picked(), say = $('card-say'), b = this; b.disabled = true; say.hidden = false; say.className = 'say';
    try {
      var text = await (await fetch(new URL('index.txt', A.base), { cache: 'no-store' })).text(), files = [];
      files.push({ name: 'meshsonar/maps/index.txt', data: new TextEncoder().encode(text.split('\n').filter(function (l) { return p.some(function (r) { return l.endsWith('|' + r.file); }); }).join('\n') + '\n') });
      for (var i = 0; i < p.length; i++) {
        say.textContent = 'Downloading ' + p[i].name + ', ' + (i + 1) + ' of ' + p.length;
        var r = await fetch(new URL(p[i].file, A.base)); if (!r.ok) throw 0;
        var d = new Uint8Array(await r.arrayBuffer()); if (d.length !== p[i].size) throw 0;
        files.push({ name: 'meshsonar/maps/' + p[i].file, data: d });
      }
      var a = document.createElement('a'); a.href = URL.createObjectURL(zip(files)); a.download = 'meshsonar-card-maps.zip'; a.click();
      say.textContent = 'Saved in your downloads as meshsonar-card-maps.zip. The steps are the same.'; say.className = 'say good';
    } catch (e) { say.textContent = 'The download stopped. Check your internet connection and press the button again.'; say.className = 'say bad'; }
    count();
  };
})();
