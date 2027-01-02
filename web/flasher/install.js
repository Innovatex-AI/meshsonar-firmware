// The install buttons of the Heltec pages (ESP Web Tools). Each gets the board's manifest with the picked map added: a blob: address made here.
// "Erase and install" waits for a picked map, or "No map".
(function () {
  var $ = function (i) { return document.getElementById(i); }, A = window.Areas, R = window.Release, turn = 0;
  $('unsup').hidden = 'serial' in navigator && !/Android|iPhone|iPad/.test(navigator.userAgent);
  function manifest(kind, onlyMap) {
    var url = new URL(R.channel() + '-' + kind + '.json', R.dir), r = A.region();
    return fetch(url, { cache: 'no-store' }).then(function (x) { return x.json(); }).then(function (m) {
      m.builds.forEach(function (b) {
        b.parts = b.parts.filter(function (p) { return !/(^|\/)maps\//.test(p.path); }).map(function (p) { return { path: new URL(p.path, url).toString(), offset: p.offset }; });
        if (r && A.space()) b.parts.push({ path: new URL(r.file, A.base).toString(), offset: A.space().offset });
      });
      if (onlyMap) m.name = 'The ' + r.name + ' map, with MeshSonar';
      if (r) m.version += ' + ' + r.code + ' map';
      return URL.createObjectURL(new Blob([JSON.stringify(m)], { type: 'application/json' }));
    });
  }
  function button(host, kind, cls, text, onlyMap, t) {
    manifest(kind, onlyMap).then(function (u) {
      if (t !== turn) return;
      var e = document.createElement('esp-web-install-button'); e.setAttribute('manifest', u);
      e.innerHTML = '<button slot="activate" type="button" class="btn ' + cls + '"></button><span slot="unsupported"></span><span slot="not-allowed" class="muted">Installing only works on the https:// page.</span>';
      e.querySelector('button').textContent = text; $(host).replaceChildren(e);
    });
  }
  function draw() {
    if (!R.feed()) return;
    var t = ++turn, r = A.region();
    button('do-keep', 'update', '', 'Install and keep my data', false, t);
    if (A.picked()) button('do-erase', 'install', 'alt', 'Erase and install', false, t);
    else {
      var b = document.createElement('button'); b.type = 'button'; b.className = 'btn alt'; b.textContent = 'Erase and install'; b.disabled = !('serial' in navigator); b.onclick = A.ask;
      $('do-erase').replaceChildren(b);
    }
    $('map-row').hidden = !r;
    if (r) button('do-map', 'update', 'alt sm', 'Write the ' + r.name + ' map', true, t);
  }
  A.on(draw); R.on(draw);
})();
