// Small web page served by the radio on the local Wi-Fi: device status and map pack upload.
// Upload writes straight into the 'maps' flash partition. A 6-digit code shown on the radio's screen is required,
// so only someone who can see the radio can replace its map.
#include "MSWifi.h"
#include <WiFi.h>
#include <WebServer.h>
#include <esp_partition.h>
#include <esp_random.h>
#include "MSOta.h"
#include "lua/MSApps.h"

namespace MSWeb {

static WebServer* server = nullptr;
static TaskHandle_t task = nullptr;
static char session_code[7] = "";
static volatile bool is_busy = false;
static volatile int prog = 0;
static volatile bool pack_changed = false;
static char result[80] = "";

// upload state
static const esp_partition_t* part = nullptr;
static size_t written = 0, erased = 0, expected = 0;
static bool reject = false;

const char* code() { return session_code; }
bool busy() { return is_busy; }
int progress() { return prog; }
bool takePackChanged() { if (pack_changed) { pack_changed = false; return true; } return false; }
const char* lastResult() { return result; }

static const char PAGE[] PROGMEM = R"HTML(<!doctype html><html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1"><title>MeshSonar radio</title>
<style>
body{margin:0;background:#0A1620;color:#E8F1F4;font:15px/1.45 system-ui,-apple-system,Segoe UI,sans-serif}
main{max-width:560px;margin:0 auto;padding:24px 18px}h1{font-size:22px;margin:0 0 4px}
.muted{color:#9FB6C2}.card{background:#0F1E2A;border:1px solid #263E4E;border-radius:10px;padding:16px;margin:16px 0}
label{display:block;margin:10px 0 4px;color:#9FB6C2}input{font:inherit;color:#E8F1F4;background:#152836;border:1px solid #5D7A8A;border-radius:8px;padding:9px;width:100%;box-sizing:border-box}
button{font:inherit;font-weight:600;margin-top:14px;background:#3EE0CF;color:#00201C;border:0;border-radius:8px;padding:10px 18px;cursor:pointer}
progress{width:100%;height:14px;margin-top:12px}#msg{margin-top:10px}
</style></head><body><main>
<h1>MeshSonar radio</h1><div class="muted" id="info">%INFO%</div>
<div class="card"><b>Load a map pack</b>
<p class="muted">Choose a <code>.msmp</code> file made with <code>tools/mappack.py</code>. It replaces the map stored on the radio (up to 6.5 MB). Keep this page open until it says done.</p>
<label for="code">Code shown on the radio's screen</label><input id="code" inputmode="numeric" maxlength="6" autocomplete="off">
<label for="file">Map pack file</label><input id="file" type="file" accept=".msmp">
<button id="go">Upload</button><progress id="bar" max="100" value="0" hidden></progress><div id="msg"></div></div>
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

static void handle_root() {
  String p = FPSTR(PAGE);
  String info = String("Wi-Fi ") + MSWifi::ssid() + " · " + MSWifi::ip() + " · firmware " + MS_FW_VERSION;
  p.replace("%INFO%", info);
  server->send(200, "text/html; charset=utf-8", p);
}

static void handle_maps_done() {
  if (reject && result[0] == 0) { server->send(403, "text/plain", "Wrong code. Use the code shown on the radio's screen."); return; }
  if (reject) { server->send(400, "text/plain", result); return; }
  server->send(written > 0 && result[0] == 'D' ? 200 : 400, "text/plain", result);
}

static void handle_maps_upload() {
  HTTPUpload& up = server->upload();
  if (up.status == UPLOAD_FILE_START) {
    reject = server->arg("code") != String(session_code);
    written = erased = 0;
    expected = server->arg("size").toInt();
    result[0] = 0;
    if (reject) return;
    part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, (esp_partition_subtype_t)0x40, "maps");
    if (!part) { snprintf(result, sizeof(result), "This firmware has no map partition."); reject = true; return; }
    if (expected > part->size) { snprintf(result, sizeof(result), "File is larger than the map space (%u KB).", (unsigned)(part->size / 1024)); reject = true; return; }
    is_busy = true; prog = 0;
  } else if (up.status == UPLOAD_FILE_WRITE) {
    if (reject || !part) return;
    if (written == 0 && (up.currentSize < 4 || memcmp(up.buf, "MSMP", 4) != 0)) {
      snprintf(result, sizeof(result), "Not a MeshSonar map pack."); reject = true; is_busy = false; return;
    }
    size_t end = written + up.currentSize;
    if (end > part->size) { snprintf(result, sizeof(result), "File is too large."); reject = true; is_busy = false; return; }
    while (erased < end) {   // erase 64 KB ahead of the write position
      size_t len = (part->size - erased) >= 65536 ? 65536 : (part->size - erased);
      esp_partition_erase_range(part, erased, len);
      erased += len;
    }
    esp_partition_write(part, written, up.buf, up.currentSize);
    written = end;
    if (expected) prog = (int)(written * 100 / expected);
  } else if (up.status == UPLOAD_FILE_END) {
    if (reject) return;
    is_busy = false; prog = 100;
    snprintf(result, sizeof(result), "Done: %u KB written. The radio is using the new map.", (unsigned)(written / 1024));
    pack_changed = true;
    Serial.printf("WEB map pack written %u bytes\n", (unsigned)written);
  } else if (up.status == UPLOAD_FILE_ABORTED) {
    is_busy = false;
    snprintf(result, sizeof(result), "Upload stopped. Upload the pack again.");
    pack_changed = true;   // the old pack is partly overwritten: the map closes it until a full pack is written
  }
}

static void web_task(void*) {
  for (;;) {
    if (MSWifi::connected()) server->handleClient();
    vTaskDelay(is_busy ? 1 : 5);
  }
}

void begin() {
  if (server) return;
  snprintf(session_code, sizeof(session_code), "%06u", (unsigned)(esp_random() % 1000000));
  server = new WebServer(80);
  server->on("/", HTTP_GET, handle_root);
  server->on("/maps", HTTP_POST, handle_maps_done, handle_maps_upload);
  MSOta::registerRoutes(*server);
  MSApps::registerRoutes(*server);
  server->onNotFound([]() { server->send(404, "text/plain", "Not found"); });
  server->begin();
  xTaskCreatePinnedToCore(web_task, "msweb", 4096, nullptr, 1, &task, 0);
  Serial.printf("WEB server on port 80, code %s\n", session_code);
}

}  // namespace MSWeb
