// Web console page (one file, no external assets). Served from flash with send_P.
#pragma once
#include <Arduino.h>

static const char WEBCON_PAGE[] PROGMEM = R"HTML(<!doctype html><html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1"><title>MeshSonar radio</title>
<style>
:root{--bg:#0A1620;--s:#0F1E2A;--h:#152836;--hh:#1D3343;--o:#263E4E;--t:#E8F1F4;--m:#9FB6C2;--a:#3EE0CF;--oa:#00201C;--d:#FF6B5B;--b:#FFB547}
*{box-sizing:border-box}body{margin:0;background:var(--bg);color:var(--t);font:15px/1.45 system-ui,-apple-system,Segoe UI,sans-serif}
header{padding:12px 16px;background:var(--s);border-bottom:1px solid var(--o)}h1{font-size:19px;margin:0}
.m{color:var(--m)}nav{display:flex;overflow-x:auto;background:var(--s);border-bottom:1px solid var(--o)}
nav button{background:none;color:var(--m);border:0;border-bottom:3px solid transparent;border-radius:0;margin:0;padding:12px 14px;font-weight:600;white-space:nowrap}
nav button.on{color:var(--a);border-color:var(--a)}main{max-width:760px;margin:0 auto;padding:12px}
.c{background:var(--s);border:1px solid var(--o);border-radius:10px;padding:14px;margin:0 0 12px}
.c h2{font-size:16px;margin:0 0 8px}table{width:100%;border-collapse:collapse}td{padding:5px 4px;border-bottom:1px solid var(--o);vertical-align:top}
td:first-child{color:var(--m);width:42%}input,select,textarea{font:inherit;color:var(--t);background:var(--h);border:1px solid #5D7A8A;border-radius:8px;padding:9px;width:100%}
button{font:inherit;font-weight:600;background:var(--a);color:var(--oa);border:0;border-radius:8px;padding:9px 16px;cursor:pointer;margin:6px 6px 0 0;min-height:40px}
button.g{background:var(--hh);color:var(--t)}button.r{background:var(--hh);color:var(--d)}
.row{display:flex;gap:8px;align-items:center}.row>*{flex:1}.row>button{flex:0 0 auto}
.it{display:flex;justify-content:space-between;gap:8px;padding:10px 4px;border-bottom:1px solid var(--o);cursor:pointer}
.it:hover{background:var(--h)}.u{background:var(--a);color:var(--oa);border-radius:10px;padding:0 8px;font-size:13px;font-weight:700;height:20px}
.msgs{max-height:55vh;overflow-y:auto;display:flex;flex-direction:column;gap:6px;padding:4px 0}
.b{max-width:85%;padding:7px 10px;border-radius:10px;background:var(--h)}.b.me{align-self:flex-end;background:#0E4B47;color:#A8F5EB}
.b small{display:block;color:var(--m);font-size:12px}.me small{color:#7CC9BF}
#scr{width:100%;max-width:640px;image-rendering:pixelated;border:1px solid var(--o);border-radius:6px;cursor:crosshair;display:block}
.hide{display:none!important}input[type=range]{accent-color:var(--a);padding:0;border:0;background:none}#msg,.note{margin-top:8px}a{color:var(--a)}progress{width:100%}
</style></head><body>
<header><h1 id="ttl">MeshSonar radio</h1><div class="m" id="sub">Web console</div></header>
<nav id="nav" class="hide"></nav>
<main>
<section id="login" class="hide"><div class="c"><h2>This browser is not approved yet</h2>
<p class="m">Ask the radio: its screen shows a question and you tap Allow on the radio. Approved browsers are remembered.</p>
<button id="ask">Ask the radio</button><div id="askm" class="note m"></div></div>
<div class="c" id="codebox"><h2>Or enter the access code</h2><p class="m">Set on the radio under More, Web console.</p>
<div class="row"><input id="lcode" inputmode="numeric" maxlength="8" autocomplete="off"><button id="lgo">Log in</button></div><div id="lm" class="note m"></div></div></section>

<section id="t0" class="hide"><div class="c"><h2>Radio</h2><table id="dash"></table></div><div class="c"><h2>MeshSonar uplink</h2><table id="upl"></table></div></section>

<section id="t1" class="hide"><div class="c" id="convc"><div class="row"><h2>Conversations</h2><button class="g" id="newdm">New message</button></div><div id="convs"></div></div>
<div class="c hide" id="newc"><h2>New message to a contact</h2><input id="cf" placeholder="Search contacts"><div id="cl"></div><button class="g" id="newx">Close</button></div>
<div class="c hide" id="thr"><div class="row"><h2 id="thn"></h2><button class="g" id="thx">Back</button></div><div class="msgs" id="msgs"></div>
<div class="row"><textarea id="txt" rows="2" maxlength="160" placeholder="Message"></textarea><button id="snd">Send</button></div><div id="sm" class="note m"></div></div></section>

<section id="t2" class="hide"><div class="c"><h2>Radio screen</h2><p class="m">Tap the picture to tap the radio's screen.</p>
<img id="scr" alt="Radio screen"><label class="row m" style="margin-top:8px"><input type="checkbox" id="auto" checked style="width:auto;flex:0"> Refresh every 3 seconds</label>
<button class="g" id="rf">Refresh now</button><div id="scm" class="note m"></div></div></section>

<section id="t3" class="hide"><div class="c"><h2>Files on the radio</h2><table id="files"></table><p class="m note">Identity, key, contacts, channels and settings files of the mesh firmware are never listed or served.</p></div></section>

<section id="t4" class="hide">
<div class="c"><h2>Node name</h2><div class="row"><input id="nm" maxlength="31"><button id="nms">Save</button></div><p class="m">Send an advert from the radio so others see a new name.</p></div>
<div class="c"><h2>Screen</h2><label class="m">Brightness <span id="brv"></span></label><input id="br" type="range" min="5" max="100">
<label class="m">Screen turns off after</label><select id="to"><option value="30000">30 s</option><option value="60000">1 min</option><option value="120000">2 min</option><option value="300000">5 min</option><option value="600000">10 min</option><option value="0">Never</option></select>
<button id="scs">Save</button></div>
<div class="c"><h2>Saved Wi-Fi networks</h2><div id="wl"></div></div>
<div class="c"><h2>Approved browsers</h2><div id="bl"></div><button class="r" id="lo">Log out this browser</button></div>
<div id="stm" class="m"></div></section>

<section id="t5" class="hide"><div class="c"><h2>Load a map pack</h2>
<p class="m">Choose a <code>.msmp</code> file made with <code>tools/mappack.py</code>. It replaces the map stored on the radio (up to 6.5 MB). Keep this page open until it says done.</p>
<label class="m">Code shown on the radio's Wi-Fi screen (not needed when this browser is approved)</label><input id="code" inputmode="numeric" maxlength="8" autocomplete="off">
<label class="m">Map pack file</label><input id="file" type="file" accept=".msmp">
<button id="go">Upload</button><progress id="bar" max="100" value="0" hidden></progress><div id="msg"></div></div></section>
</main><script>
var $=function(i){return document.getElementById(i)},TABS=['Dashboard','Messages','Screen','Files','Settings','Map pack'],cur=-1,th=null,timer=null,authed=false;
function esc(s){return String(s).replace(/[&<>"]/g,function(c){return{'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;'}[c]})}
function api(p,body){var o={headers:{'X-MS':'1'}};if(body){o.method='POST';o.headers['Content-Type']='application/x-www-form-urlencoded';o.body=new URLSearchParams(body).toString()}
 return fetch(p,o).then(function(r){if(r.status==401){showLogin();throw new Error('not approved')}return r.json().then(function(j){if(!r.ok)throw new Error(j.error||r.status);return j})})}
function kv(t,rows){$(t).innerHTML=rows.map(function(r){return'<tr><td>'+esc(r[0])+'</td><td>'+esc(r[1])+'</td></tr>'}).join('')}
function age(s){if(s<60)return s+' s';if(s<3600)return Math.floor(s/60)+' min';if(s<86400)return Math.floor(s/3600)+' h';return Math.floor(s/86400)+' d'}
function when(t){if(t<1700000000)return'';var d=new Date(t*1000);return d.toLocaleString([], {month:'short',day:'numeric',hour:'2-digit',minute:'2-digit'})}
function showLogin(){authed=false;$('nav').classList.add('hide');for(var i=0;i<6;i++)$('t'+i).classList.add('hide');$('login').classList.remove('hide')}
function tab(i){cur=i;clearInterval(timer);timer=null;for(var k=0;k<6;k++){$('t'+k).classList.toggle('hide',k!=i);$('nav').children[k].classList.toggle('on',k==i)}
 if(i==0){dash();timer=setInterval(dash,5000)}if(i==1){convs();timer=setInterval(function(){th?thread(false):convs()},4000)}
 if(i==2){shot();timer=setInterval(function(){if($('auto').checked)shot()},3000)}if(i==3)files();if(i==4)settings()}
function start(){authed=true;$('login').classList.add('hide');var n=$('nav');n.classList.remove('hide');if(!n.children.length)TABS.forEach(function(t,i){var b=document.createElement('button');b.textContent=t;b.onclick=function(){tab(i)};n.appendChild(b)});tab(cur<0?0:cur)}
function dash(){api('/api/status').then(function(s){$('ttl').textContent=s.name;$('sub').textContent='Firmware '+s.fw+' · '+s.ip;
 kv('dash',[['Name',s.name],['Public key',s.key],['Battery',s.batt_pct+' % · '+(s.batt_mv/1000).toFixed(2)+' V'],['Radio',s.freq.toFixed(3)+' MHz · BW '+s.bw+' · SF'+s.sf+' · CR'+s.cr+' · '+s.tx+' dBm'],
 ['Up for',age(s.up)],['Wi-Fi',s.wifi+' · '+s.rssi+' dBm'],['Contacts',s.contacts],['Unread messages',s.unread],['Stored messages',s.msgs],['Free memory',Math.round(s.heap/1024)+' KB internal · '+Math.round(s.psram/1024)+' KB PSRAM']]);
 var u=s.up_stats;kv('upl',[['Status',u.state],['Logging what it hears',u.capture?'On':'Off'],['Live sharing',u.share?'On':'Off'],['Broker',u.mqtt?'Connected':'Not connected'],
 ['Heard (total / last hour)',u.heard+' / '+u.heard_hour],['Sent (total / last hour)',u.sent+' / '+u.sent_hour],['Waiting to upload',u.pending],['Backlog sent',u.backlog],['Dropped',u.dropped],['Log',u.logged+' records · '+Math.round(u.log_bytes/1024)+' KB'],['GPS points',u.gps]])}).catch(function(){})}
function convs(){api('/api/convs').then(function(r){$('convs').innerHTML=r.convs.map(function(c,i){return'<div class="it" data-i="'+i+'"><div><b>'+(c.kind==1?'# ':'')+esc(c.name)+'</b><div class="m">'+esc(c.last)+'</div></div><div>'+(c.unread?'<span class="u">'+c.unread+'</span>':'<span class="m">'+when(c.ts)+'</span>')+'</div></div>'}).join('')||'<p class="m">No conversations yet.</p>';
 Array.prototype.forEach.call($('convs').children,function(e){e.onclick=function(){openT(r.convs[e.dataset.i])}})}).catch(function(){})}
function openT(c){th=c;$('convc').classList.add('hide');$('newc').classList.add('hide');$('thr').classList.remove('hide');$('thn').textContent=(c.kind==1?'# ':'')+c.name;$('msgs').innerHTML='';thread(true)}
var ST=['sending','sent','sent','delivered','failed','heard'];
function thread(first){if(!th)return;api('/api/thread?k='+th.kind+'&key='+th.key).then(function(r){var m=$('msgs'),end=m.scrollTop+m.clientHeight>=m.scrollHeight-20;
 m.innerHTML=r.msgs.map(function(x){return'<div class="b'+(x.mine?' me':'')+'">'+(x.from&&!x.mine?'<small>'+esc(x.from)+'</small>':'')+esc(x.text)+'<small>'+when(x.ts)+(x.mine?' · '+ST[x.st]:'')+'</small></div>'}).join('')||'<p class="m">No messages yet.</p>';
 if(first||end)m.scrollTop=m.scrollHeight}).catch(function(){})}
$('thx').onclick=function(){th=null;$('thr').classList.add('hide');$('convc').classList.remove('hide');convs()};
$('snd').onclick=function(){var t=$('txt').value.trim();if(!t||!th)return;$('sm').textContent='Sending...';api('/api/send',{k:th.kind,key:th.key,text:t}).then(function(){$('txt').value='';$('sm').textContent='';thread(true)}).catch(function(e){$('sm').textContent='Not sent: '+e.message})};
var CONTACTS=[];function drawC(){var f=$('cf').value.toLowerCase();$('cl').innerHTML=CONTACTS.filter(function(c){return c.name.toLowerCase().indexOf(f)>=0}).slice(0,60).map(function(c,i){return'<div class="it" data-k="'+c.key+'" data-n="'+esc(c.name)+'"><b>'+esc(c.name)+'</b><span class="m">'+esc(c.type)+'</span></div>'}).join('');
 Array.prototype.forEach.call($('cl').children,function(e){e.onclick=function(){openT({kind:0,key:e.dataset.k,name:e.dataset.n})}})}
$('newdm').onclick=function(){$('convc').classList.add('hide');$('newc').classList.remove('hide');api('/api/contacts').then(function(r){CONTACTS=r.contacts;drawC()}).catch(function(){})};
$('cf').oninput=drawC;$('newx').onclick=function(){$('newc').classList.add('hide');$('convc').classList.remove('hide')};
var busy=false;function shot(){if(busy)return;busy=true;var i=new Image();i.onload=function(){$('scr').src=i.src;busy=false;$('scm').textContent=''};i.onerror=function(){busy=false;$('scm').textContent='Could not load the screen.'};i.src='/api/screen.bmp?t='+Date.now()}
$('rf').onclick=shot;$('scr').onclick=function(e){var r=this.getBoundingClientRect(),x=Math.round((e.clientX-r.left)*this.naturalWidth/r.width),y=Math.round((e.clientY-r.top)*this.naturalHeight/r.height);
 api('/api/tap',{x:x,y:y}).then(function(){setTimeout(shot,450)}).catch(function(e){$('scm').textContent=e.message})};
function files(){api('/api/files').then(function(r){$('files').innerHTML=r.files.map(function(f){return'<tr><td><a href="/api/file?name='+encodeURIComponent(f.name)+'">'+esc(f.name)+'</a></td><td>'+(f.size<2048?f.size+' B':Math.round(f.size/1024)+' KB')+'</td></tr>'}).join('')+'<tr><td>Used</td><td>'+Math.round(r.used/1024)+' of '+Math.round(r.total/1024)+' KB</td></tr>'}).catch(function(){})}
function settings(){api('/api/settings').then(function(s){$('nm').value=s.name;$('br').value=s.bright;$('brv').textContent=s.bright+' %';$('to').value=s.timeout;
 $('wl').innerHTML=s.wifi.map(function(w,i){return'<div class="row it"><span>'+esc(w)+'</span><button class="r" data-s="'+esc(w)+'">Forget</button></div>'}).join('')||'<p class="m">None saved.</p>';
 Array.prototype.forEach.call($('wl').querySelectorAll('button'),function(b){b.onclick=function(){if(confirm('Forget '+b.dataset.s+'? If it is the network this page uses, the page stops working.'))api('/api/wifi/forget',{ssid:b.dataset.s}).then(settings).catch(function(e){$('stm').textContent=e.message})}});
 $('bl').innerHTML=s.browsers.map(function(b){return'<div class="row it"><span>'+esc(b.ip)+' · '+esc(b.ua)+(b.me?' <b>(this browser)</b>':'')+'<br><span class="m">'+(b.via?'Access code':'Approved on the radio')+(b.created?' · '+when(b.created):'')+'</span></span><button class="r" data-i="'+b.i+'">Revoke</button></div>'}).join('');
 Array.prototype.forEach.call($('bl').querySelectorAll('button'),function(b){b.onclick=function(){api('/api/revoke',{i:b.dataset.i}).then(settings).catch(function(){})}})}).catch(function(){})}
$('br').oninput=function(){$('brv').textContent=this.value+' %'};
$('nms').onclick=function(){api('/api/set',{what:'name',v:$('nm').value.trim()}).then(function(){$('stm').textContent='Name saved.'}).catch(function(e){$('stm').textContent=e.message})};
$('scs').onclick=function(){api('/api/set',{what:'bright',v:$('br').value}).then(function(){return api('/api/set',{what:'timeout',v:$('to').value})}).then(function(){$('stm').textContent='Screen settings saved.'}).catch(function(e){$('stm').textContent=e.message})};
$('lo').onclick=function(){api('/api/logout',{x:1}).then(showLogin).catch(showLogin)};
var asking=null;$('ask').onclick=function(){$('askm').textContent='Asking...';api('/api/ask',{x:1}).then(function(r){asking=r.n;$('askm').textContent='Tap Allow on the radio\'s screen.';poll()}).catch(function(e){$('askm').textContent=e.message})};
function poll(){if(!asking)return;api('/api/ask?n='+asking).then(function(r){if(r.state=='yes'){asking=null;$('askm').textContent='';start()}else if(r.state=='wait')setTimeout(poll,1500);else{asking=null;$('askm').textContent=r.state=='locked'?'The radio is locked. Unlock it and ask again.':'The radio said no (or nobody answered).'}}).catch(function(e){asking=null;$('askm').textContent=e.message})}
$('lgo').onclick=function(){api('/api/login',{code:$('lcode').value.trim()}).then(start).catch(function(e){$('lm').textContent=e.message})};
$('go').onclick=function(){var f=$('file').files[0],c=$('code').value.trim(),m=$('msg'),b=$('bar');if(!f){m.textContent='Choose a file first.';return}
 var fd=new FormData();fd.append('pack',f,f.name);var x=new XMLHttpRequest();x.open('POST','/maps?code='+encodeURIComponent(c)+'&size='+f.size);x.setRequestHeader('X-MS','1');
 b.hidden=false;b.value=0;m.textContent='Uploading...';x.upload.onprogress=function(e){if(e.lengthComputable)b.value=Math.round(e.loaded*100/e.total)};
 x.onload=function(){m.textContent=x.responseText};x.onerror=function(){m.textContent='Upload failed: connection lost.'};x.send(fd)};
fetch('/api/auth',{headers:{'X-MS':'1'}}).then(function(r){return r.json()}).then(function(a){$('codebox').classList.toggle('hide',!a.code_set);if(a.lockout)$('lm').textContent='Too many wrong codes. Try again in '+a.lockout+' s.';
 if(a.off){$('login').classList.remove('hide');$('askm').textContent='The web console is turned off on the radio.';return}if(a.auth)start();else showLogin()}).catch(function(){$('sub').textContent='The radio did not answer.'});
</script></body></html>)HTML";
