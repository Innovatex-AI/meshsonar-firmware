// The radio's web page at "/" (one file, no external assets, served from flash with send_P): load a map pack, back up
// and restore the radio's settings, channels and contacts (MSBackup.cpp), and a link to the firmware update page
// (/update, MSOta.cpp). The code field signs in every action.
#pragma once
#include <Arduino.h>

static const char RADIO_PAGE[] PROGMEM = R"HTML(<!doctype html><html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1"><title>MeshSonar radio</title>
<style>
body{margin:0;background:#0A1620;color:#E8F1F4;font:15px/1.45 system-ui,-apple-system,Segoe UI,sans-serif}
main{max-width:560px;margin:0 auto;padding:24px 18px}h1{font-size:22px;margin:0 0 4px}a{color:#3EE0CF}
.muted{color:#9FB6C2}.card{background:#0F1E2A;border:1px solid #263E4E;border-radius:10px;padding:16px;margin:16px 0}
label{display:block;margin:10px 0 4px;color:#9FB6C2}input{font:inherit;color:#E8F1F4;background:#152836;border:1px solid #5D7A8A;border-radius:8px;padding:9px;width:100%;box-sizing:border-box}
button{font:inherit;font-weight:600;margin-top:14px;background:#3EE0CF;color:#00201C;border:0;border-radius:8px;padding:10px 18px;cursor:pointer}
progress{width:100%;height:14px;margin-top:12px}#msg,#bmsg,#rmsg{margin-top:10px}
.chk{display:flex;gap:10px;align-items:flex-start;margin:8px 0;color:#E8F1F4}.chk input{width:auto;margin-top:4px}
.ghost{background:#152836;color:#E8F1F4;border:1px solid #5D7A8A}
</style></head><body><main>
<h1>MeshSonar radio</h1><div class="muted">Maps, backups and firmware from a computer on this network.</div>
<div class="card"><label for="code" style="margin-top:0">Code shown on the radio's Wi-Fi screen</label><input id="code" inputmode="numeric" maxlength="6" autocomplete="off"></div>
<div class="card"><b>Load a map pack</b>
<p class="muted">Choose a <code>.msmp</code> file made with <code>tools/mappack.py</code>. It replaces the map stored on the radio (up to 6.5 MB). Keep this page open until it says done.</p>
<label for="file">Map pack file</label><input id="file" type="file" accept=".msmp">
<button id="go">Upload</button><progress id="bar" max="100" value="0" hidden></progress><div id="msg"></div></div>
<div class="card"><b>Back up</b>
<p class="muted">Saves this radio's MeshSonar settings, channels (names and keys) and contacts to a file on this computer. Never in the file: the radio's private key, Wi-Fi passwords, app sign-ins or the lock PIN. Channel keys are in it: keep the file private.</p>
<button id="bk">Download backup</button><div id="bmsg"></div></div>
<div class="card"><b>Restore</b>
<p class="muted">Choose a backup file, tick what to bring back, then Restore. Settings take effect after the radio restarts by itself.</p>
<label for="rf">Backup file</label><input id="rf" type="file" accept=".json,application/json">
<div id="rgroups"></div><button id="rgo" hidden>Restore</button><progress id="rbar" max="100" value="0" hidden></progress><div id="rmsg"></div></div>
<p class="muted"><a href="/drives">Drive exports (CSV, GPX, KML)</a> · <a href="/update">Firmware update</a></p>
</main><script>
document.getElementById('go').onclick=function(){
 var f=document.getElementById('file').files[0],c=document.getElementById('code').value.trim(),m=document.getElementById('msg'),b=document.getElementById('bar');
 if(!f){m.textContent='Choose a file first.';return}
 var fd=new FormData();fd.append('pack',f,f.name);
 var x=new XMLHttpRequest();x.open('POST','/maps?code='+encodeURIComponent(c)+'&size='+f.size);
 b.hidden=false;b.value=0;m.textContent='Uploading...';
 x.upload.onprogress=function(e){if(e.lengthComputable)b.value=Math.round(e.loaded*100/e.total)};
 x.onload=function(){m.textContent=x.responseText};x.onerror=function(){m.textContent='Upload failed: connection lost.'};
 x.send(fd)};
function $(i){return document.getElementById(i)}
function code(){return encodeURIComponent($('code').value.trim())}
$('bk').onclick=function(){
 var m=$('bmsg');m.textContent='Preparing the backup...';
 fetch('/backup',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:'code='+code()})
 .then(function(r){if(!r.ok)return r.text().then(function(t){throw new Error(t)});
  var n=(r.headers.get('Content-Disposition')||'').match(/filename="([^"]+)"/);return r.blob().then(function(b){return [b,n?n[1]:'meshsonar-backup.json']})})
 .then(function(x){return x[0].text().then(function(t){var d=JSON.parse(t);
  var a=document.createElement('a');a.href=URL.createObjectURL(x[0]);a.download=x[1];document.body.appendChild(a);a.click();a.remove();
  m.textContent='Saved '+x[1]+': '+d.channels.length+' channels, '+d.contacts.length+' contacts.'})})
 .catch(function(e){m.textContent='Backup failed: '+(e.message||'connection lost.')})};
var G={display:'Screen, sounds and map',drive:'Drive settings',sharing:'MeshSonar sharing and brokers',region:'Region'},bk=null;
function cb(id,txt,sub){return '<label class="chk"><input type="checkbox" id="'+id+'" checked><span>'+txt+(sub?'<br><span class="muted">'+sub+'</span>':'')+'</span></label>'}
function esc(t){var d=document.createElement('div');d.textContent=t;return d.innerHTML}
$('rf').onchange=function(){
 var f=this.files[0],m=$('rmsg'),g=$('rgroups');g.innerHTML='';$('rgo').hidden=true;bk=null;if(!f)return;
 var rd=new FileReader();rd.onload=function(){
  try{bk=JSON.parse(rd.result)}catch(e){m.textContent='This is not a backup file (not JSON).';return}
  if(bk.format!=='meshsonar-backup'){m.textContent='This is not a MeshSonar backup file.';bk=null;return}
  var h='<p class="muted">From "'+esc(bk.name||'?')+'" ('+esc(bk.key6||'')+'), firmware '+esc(bk.fw||'?')+(bk.created>1700000000?', '+new Date(bk.created*1000).toLocaleString():'')+'.</p>';
  for(var k in G){var s=bk.settings&&bk.settings[k];if(s&&Object.keys(s).length)h+=cb('g_'+k,G[k],Object.keys(s).length+' settings')}
  if(bk.channels&&bk.channels.length)h+=cb('g_ch','Channels',bk.channels.map(function(c){return esc(c.name)}).join(', '));
  if(bk.contacts&&bk.contacts.length)h+=cb('g_ct','Contacts',bk.contacts.length+' contacts (added or updated; others on the radio stay)');
  var w=bk.info&&bk.info.wifi_networks;if(w&&w.length)h+='<p class="muted">Wi-Fi networks in this backup: '+w.map(esc).join(', ')+'. Passwords are never saved: join them again from the radio\'s Wi-Fi screen.</p>';
  g.innerHTML=h;$('rgo').hidden=false;m.textContent=''};rd.readAsText(f)};
function post(p,o){return fetch(p+'?code='+code(),{method:'POST',body:JSON.stringify(o)}).then(function(r){return r.text().then(function(t){if(!r.ok)throw new Error(t);return JSON.parse(t)})})}
$('rgo').onclick=function(){
 if(!bk)return;var m=$('rmsg'),b=$('rbar'),groups=[],steps=[],done=0,log=[];
 for(var k in G){var e=$('g_'+k);if(e&&e.checked)groups.push(k)}
 if(groups.length)steps.push(function(){return post('/restore/settings',{groups:groups,settings:bk.settings}).then(function(r){log.push(r.message)})});
 if($('g_ch')&&$('g_ch').checked)steps.push(function(){return post('/restore/channels',{channels:bk.channels}).then(function(r){log.push(r.message)})});
 if($('g_ct')&&$('g_ct').checked){var n=0;for(var i=0;i<bk.contacts.length;i+=8)(function(s){steps.push(function(){return post('/restore/contacts',{contacts:bk.contacts.slice(s,s+8)}).then(function(r){n+=r.ok})})})(i);
  steps.push(function(){log.push(n+' contacts sent to the radio');return Promise.resolve()})}
 if(!steps.length){m.textContent='Tick at least one thing to restore.';return}
 steps.push(function(){return post('/restore/finish',{restart:groups.length>0}).then(function(r){log.push('The radio now has '+r.contacts+' contacts and '+r.channels+' channels.'+(r.restart?' It restarts in a few seconds to load the settings.':''))})});
 $('rgo').disabled=true;b.hidden=false;b.value=0;m.textContent='Restoring...';
 steps.reduce(function(p,f){return p.then(f).then(function(){done++;b.value=Math.round(done*100/steps.length)})},Promise.resolve())
 .then(function(){m.textContent='Done. '+log.join('. ')})
 .catch(function(e){m.textContent='Restore stopped: '+(e.message||'connection lost.')+(log.length?' Done before that: '+log.join('. '):'')})
 .then(function(){$('rgo').disabled=false})};
</script></body></html>)HTML";
