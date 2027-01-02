// Draws each radio with a screen picture in it: web/flasher/radios/<slug>.webp (transparent, used on /firmware/ and at the top of a radio's page).
// The bodies are drawings, no maker's photo and no logo. The screens are the 320 x 240 pictures of the firmware.
//
//   node tools/radio_pictures.js <slug>=<picture> ...     picture: a file, 320 x 240 or 240 x 320 (or that size doubled)
const { chromium } = require('playwright'), fs = require('fs'), path = require('path'), out = path.join(__dirname, '../web/flasher/radios');
const slab = (edge) => ({ w: 600, h: 1040, html: (s) => `
<style>.ant{left:92px;top:0;width:76px;height:190px;border-radius:30px 30px 6px 6px;background:linear-gradient(90deg,#08090b,#3b4049 30%,#22262c 55%,#050607)}
.ring{left:98px;top:166px;width:64px;height:26px;border-radius:4px;background:linear-gradient(90deg,#6b4e1c,#f0cf86 35%,#b98a3c 65%,#5c4215)}
.btn{left:300px;top:182px;width:150px;height:14px;border-radius:8px 8px 0 0;background:#15181c}
.b{left:20px;top:190px;width:560px;height:840px;border-radius:52px;background:${edge};box-shadow:inset 0 2px 2px #ffffff66,inset 0 -3px 6px #0009,inset 3px 0 4px #ffffff33,inset -3px 0 4px #0006}
.g{left:34px;top:204px;width:532px;height:812px;border-radius:40px;background:linear-gradient(160deg,#15181d,#07080a 40%);box-shadow:inset 0 0 0 2px #000,inset 0 0 10px #000}
.s{left:75px;top:325px;width:450px;height:600px;border-radius:5px}
.sh{left:34px;top:204px;width:532px;height:812px;border-radius:40px;background:linear-gradient(118deg,#ffffff1c 0,#ffffff0a 22%,#fff0 22.3%)}</style>
<i class=ant></i><i class=ring></i><i class=btn></i><i class=b></i><i class=g></i><img class=s src="${s}"><i class=sh></i>` });
const key = (x, y, w, h, a, b) => `<i class=k style="left:${x}px;top:${y}px;width:${w}px;height:${h}px"><em>${a}</em>${b ? `<u>${b}</u>` : ''}</i>`;
const rows = (list, x0, y0, w, h, gx, gy) => list.map((r, j) => { let x = x0; return r.map(([a, b, n = 1]) => { const ww = w * n + gx * (n - 1), t = key(x, y0 + j * (h + gy), ww, h, a, b); x += ww + gx; return t; }).join(''); }).join('');
const two = (a, b) => [...a].map((c, i) => [c, [...b][i]]);
const RADIOS = {
  'heltec-v4-touch': slab('linear-gradient(100deg,#6f757e,#3c4148 30%,#565c65 60%,#2a2e34)'),
  'heltec-v4-r8-touch': slab('linear-gradient(100deg,#f2f4f6,#b3b9c0 30%,#dfe3e7 60%,#8d949c)'),
  'lilygo-tdeck': { w: 680, h: 1040, html: (s) => `
<style>.b{left:10px;top:10px;width:660px;height:1020px;border-radius:58px;background:linear-gradient(150deg,#3a3e45,#17191d 30%,#101215);box-shadow:inset 0 2px 2px #ffffff50,inset 0 -4px 8px #000,inset 3px 0 4px #ffffff18}
.g{left:34px;top:34px;width:612px;height:476px;border-radius:36px;background:#050607;box-shadow:inset 0 0 0 2px #000,0 1px 0 #ffffff20}
.s{left:60px;top:62px;width:560px;height:420px;border-radius:5px}
.sh{left:34px;top:34px;width:612px;height:476px;border-radius:36px;background:linear-gradient(118deg,#ffffff1a 0,#ffffff08 26%,#fff0 26.3%)}
.r{left:292px;top:534px;width:96px;height:96px;border-radius:50%;background:radial-gradient(circle,#000 52%,#2c3036 56%,#16181b 70%)}
.t{left:312px;top:554px;width:56px;height:56px;border-radius:50%;background:radial-gradient(circle at 36% 30%,#fff,#c9ced5 22%,#767d87 60%,#2f343b)}
.m{top:576px;width:6px;height:6px;border-radius:50%;background:#000;box-shadow:0 1px 0 #ffffff25}
.p{left:34px;top:654px;width:612px;height:346px;border-radius:26px;background:#0a0b0d;box-shadow:inset 0 2px 5px #000,0 1px 0 #ffffff20}
.k{border-radius:12px;background:linear-gradient(#31353c,#1d2024);box-shadow:inset 0 1px 0 #ffffff38,0 3px 4px #000}.k em{bottom:8px;font-size:25px}.k u{top:5px;font-size:15px;color:#ff9a3d}</style>
<i class=b></i><i class=g></i><img class=s src="${s}"><i class=sh></i><i class=r></i><i class=t></i>${[0, 1, 2, 3, 4].map((i) => `<i class=m style="left:${90 + i * 18}px"></i>`).join('')}<i class=p></i>` +
    rows([two('QWERTYUIOP', '#123()_-+@'), [...two('ASDFGHJKL', '*456/:;\'"'), ['⌫']], [['alt'], ...two('ZXCVBNM', '789?!,.'), ['$'], ['↵']], [['⇧', '', 1.5], ['0', '', 1], ['', '', 5], ['sym', '', 1], ['⇧', '', 1.5]]], 46, 668, 52, 72, 7.6, 9) },
  'thinknode-m9': { w: 620, h: 1180, html: (s) => `
<style>.b{left:6px;top:6px;width:608px;height:1168px;border-radius:84px 84px 70px 70px;background:linear-gradient(150deg,#40444b,#121417 25%,#0b0c0e);box-shadow:inset 0 2px 2px #ffffff60,inset 0 -4px 8px #000,inset 2px 0 3px #ffffff22}
.g{left:16px;top:16px;width:588px;height:566px;border-radius:76px 76px 10px 10px;background:linear-gradient(160deg,#121418,#040506 45%)}
.s{left:76px;top:150px;width:468px;height:351px;border-radius:4px}
.sh{left:16px;top:16px;width:588px;height:566px;border-radius:76px 76px 10px 10px;background:linear-gradient(118deg,#ffffff1c 0,#ffffff09 30%,#fff0 30.3%)}
.l{left:16px;top:584px;width:588px;height:3px;background:#000;box-shadow:0 1px 0 #ffffff2e}
.o{left:226px;top:602px;width:168px;height:154px;border-radius:44px;background:linear-gradient(135deg,#f3f5f7,#5b6169 35%,#d5d9de 60%,#4a4f57)}
.c{left:235px;top:611px;width:150px;height:136px;border-radius:37px;background:linear-gradient(160deg,#2b2f35,#0c0d0f)}
.n{width:66px;height:66px;border-radius:20px;background:linear-gradient(#23262b,#101214);box-shadow:inset 0 1px 0 #ffffff30,0 2px 3px #000}
svg{position:absolute;fill:none;stroke:#eef1f4;stroke-width:2;stroke-linecap:round;stroke-linejoin:round;width:36px;height:36px}
.k{border-radius:9px;background:linear-gradient(#2a2d33,#131518);box-shadow:inset 0 1px 0 #ffffff3c,0 2px 3px #000}.k em{bottom:7px;font-size:25px}.k u{top:5px;font-size:21px;color:#f3f5f7}</style>
<i class=b></i><i class=g></i><img class=s src="${s}"><i class=sh></i><i class=l></i><i class=o></i><i class=c></i>
<i class=n style="left:36px;top:646px"></i><i class=n style="left:518px;top:646px"></i>` +
    [[51, 661, 'M21 12a8 8 0 0 1-8 8H4l2-3a8 8 0 1 1 15-5zM9 12h.01M13 12h.01M17 12h.01'], [533, 661, 'M3 6l6-3 6 3 6-3v15l-6 3-6-3-6 3zM9 3v15M15 6v15'], [140, 622, 'M3 11l9-8 9 8M6 9v11h12V9'], [140, 696, 'M3 4h18v13h-7l-2 3-2-3H3zM7 9h10M7 13h6'], [444, 622, 'M8 4L4 8l4 4M4 8h10a5 5 0 0 1 0 11H9'], [444, 696, 'M12 15s-5-5-5-8a5 5 0 0 1 10 0c0 3-5 8-5 8zM12 7h.01M6 15l-3 5h18l-3-5']].map(([x, y, d]) => `<svg viewBox="0 0 24 24" style="left:${x}px;top:${y}px"><path d="${d}"/></svg>`).join('') +
    rows([two('QWERTYUIOP', '#123()_-+@'), [...two('ASDFGHJKL', '*456/:;\'"'), ['del']], [['alt'], ...two('ZXCVBNM', '789?!,.'), ['$'], ['↵']], [['▾', '', 2], ['0'], ['aA'], ['space', '', 3], ['&'], ['sym'], ['ctrl']]], 26, 778, 52.8, 82, 4.4, 8) },
};
(async () => {
  const br = await chromium.launch(), pg = await br.newPage({ deviceScaleFactor: 1 }); fs.mkdirSync(out, { recursive: true });
  for (const a of process.argv.slice(2)) {
    const [slug, file] = a.split('='), r = RADIOS[slug];
    await pg.setViewportSize({ width: r.w, height: r.h });
    await pg.setContent(`<style>*{margin:0}body{background:transparent;font-family:"DejaVu Sans","Arial",sans-serif}i,img{position:absolute;display:block}.s{image-rendering:auto}em,u{position:absolute;left:0;right:0;text-align:center;font-style:normal;text-decoration:none;color:#f3f5f7;line-height:1;font-weight:600}.k em{white-space:nowrap}</style>` + r.html('data:image/png;base64,' + fs.readFileSync(file).toString('base64')));
    await pg.evaluate(() => document.querySelectorAll('.k em').forEach((e) => { if (e.textContent.length > 1) e.style.fontSize = '17px', e.style.bottom = '14px'; if (!e.nextSibling) { e.style.top = '50%'; e.style.bottom = 'auto'; e.style.transform = 'translateY(-50%)'; } }));
    await pg.screenshot({ path: path.join(out, slug + '.png'), omitBackground: true });
  }
  await br.close();
})().catch((e) => { console.error(e); process.exit(1); });
