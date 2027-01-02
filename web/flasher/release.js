// The version a radio page shows and installs. Reads <board>/stable.json and beta.json; the list to choose from shows only when beta is newer.
// Words that fit some versions only carry data-since or data-before. Others read Release.feed() and listen with Release.on().
(function () {
  var $ = function (i) { return document.getElementById(i); }, dir = new URL(window.MS.base + window.MS.slug + '/', location.href), feeds = {}, calls = [], chan = 'stable';
  function less(a, b) { a = a.split(/[.-]/).map(Number); b = b.split(/[.-]/).map(Number); for (var i = 0; i < 3; i++) if (a[i] !== b[i]) return a[i] < b[i]; return false; }
  window.Release = { dir: dir, channel: function () { return chan; }, feed: function () { return feeds[chan] || null; }, on: function (f) { calls.push(f); if (feeds[chan]) f(); } };
  function show() {
    var f = feeds[chan];
    if (!f) { $('ver').textContent = 'The version could not be loaded. Reload this page.'; return; }
    $('ver').textContent = 'Version ' + f.version + ', ' + new Date(f.released).toLocaleDateString(undefined, { year: 'numeric', month: 'long', day: 'numeric' });
    document.querySelectorAll('[data-since]').forEach(function (e) { e.hidden = less(f.version, e.dataset.since); });
    document.querySelectorAll('[data-before]').forEach(function (e) { e.hidden = !less(f.version, e.dataset.before); });
    $('notes').innerHTML = '';
    f.notes.split('\n').forEach(function (t) { if (t.trim()) { var li = document.createElement('li'); li.textContent = t; $('notes').appendChild(li); } });
    $('file-app').href = f.url; $('file-app').textContent = f.url.split('/').pop(); $('file-sum').textContent = f.sha256; $('file-all').href = new URL(f.version + '/SHA256SUMS', dir);
    calls.forEach(function (c) { c(); });
  }
  function load(c) { return fetch(new URL(c + '.json', dir), { cache: 'no-store' }).then(function (r) { if (!r.ok) throw 0; return r.json(); }).then(function (j) { feeds[c] = j; }).catch(function () {}); }
  Promise.all([load('stable'), load('beta')]).then(function () {
    if (!feeds.stable) chan = 'beta';
    if (feeds.stable && feeds.beta && less(feeds.stable.version, feeds.beta.version)) {
      $('chan').innerHTML = ''; $('chan').add(new Option('Stable ' + feeds.stable.version, 'stable')); $('chan').add(new Option('Beta ' + feeds.beta.version + ', newest', 'beta'));
      if (location.hash === '#beta') chan = 'beta';
      $('chan').value = chan; $('chan-row').hidden = false;
    }
    show();
  });
  $('chan').onchange = function () { chan = this.value; show(); };
})();
