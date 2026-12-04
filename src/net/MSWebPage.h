// The radio's web page at "/" (one file, no external assets, served from flash with send_P): load a map pack, with a
// link to the firmware update page (/update, MSOta.cpp).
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
progress{width:100%;height:14px;margin-top:12px}#msg{margin-top:10px}
</style></head><body><main>
<h1>MeshSonar radio</h1><div class="muted">Load maps and firmware from a computer on this network.</div>
<div class="card"><b>Load a map pack</b>
<p class="muted">Choose a <code>.msmp</code> file made with <code>tools/mappack.py</code>. It replaces the map stored on the radio (up to 6.5 MB). Keep this page open until it says done.</p>
<label for="code">Code shown on the radio's Wi-Fi screen</label><input id="code" inputmode="numeric" maxlength="6" autocomplete="off">
<label for="file">Map pack file</label><input id="file" type="file" accept=".msmp">
<button id="go">Upload</button><progress id="bar" max="100" value="0" hidden></progress><div id="msg"></div></div>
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
</script></body></html>)HTML";
