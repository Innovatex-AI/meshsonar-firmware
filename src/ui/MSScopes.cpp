// Flood scopes on this radio: default scope, per-channel scope, region discovery (see MSScopes.h).
#include "MSScopes.h"
#include "MSCmd.h"
#include "UITask.h"
#include <Preferences.h>
#include <SHA256.h>
#include <esp_heap_caps.h>
#include <helpers/TransportKeyStore.h>
#include <helpers/AdvertDataHelpers.h>
#include <target.h>

extern MyMesh the_mesh;

namespace MSScopes {

static const char* NVS_NS = "msscope";

// ------------------------------------------------------------------ default scope
void defaultScope(char* out, size_t n) {
  NodePrefs* p = the_mesh.getNodePrefs();
  out[0] = 0;
  if (!p->default_scope_name[0]) return;
  char raw[32]; memcpy(raw, p->default_scope_name, 31); raw[31] = 0;
  if (!MSScope::canonical(raw, out, n)) snprintf(out, n, "%s", raw);   // a name set elsewhere we would not accept: show it as is
}

bool setDefault(const char* typed) {
  char c[MSScope::MAX_NAME + 2];
  if (!MSScope::canonical(typed ? typed : "", c, sizeof(c), true)) return false;
  return MSCmd::setFloodScope(c);
}

static void key_for(const char* canonical, uint8_t key[16]) {   // MeshCore TransportKeyStore::getAutoKeyFor
  SHA256 sha; sha.update(canonical, strlen(canonical)); uint8_t h[32]; sha.finalize(h, 32);
  memcpy(key, h, 16);
}

// ------------------------------------------------------------------ per-channel scope
// NVS value: "-" = no scope, "#name" = that scope; no entry = the radio's default scope
// An open chat asks every second for the same channel: the last answer is kept, so flash is not read each time.
static char last_key[14] = "", last_val[MSScope::MAX_NAME + 3] = "";
Mode channelScope(const uint8_t* secret, char* name, size_t n) {
  if (name && n) name[0] = 0;
  char k[14]; MSScope::channelKey(secret, k);
  if (strcmp(k, last_key) != 0) {
    last_val[0] = 0;
    Preferences p;
    if (p.begin(NVS_NS, true)) { if (p.isKey(k)) p.getString(k, last_val, sizeof(last_val)); p.end(); }
    memcpy(last_key, k, sizeof(last_key));
  }
  const char* v = last_val;
  if (!v[0]) return CH_DEFAULT;
  if (strcmp(v, "-") == 0) return CH_NONE;
  char c[MSScope::MAX_NAME + 2];
  if (!MSScope::canonical(v, c, sizeof(c))) return CH_DEFAULT;
  if (name && n) snprintf(name, n, "%s", c);
  return CH_NAMED;
}

bool setChannelScope(const uint8_t* secret, Mode m, const char* name) {
  char k[14]; MSScope::channelKey(secret, k);
  char c[MSScope::MAX_NAME + 2] = "";
  if (m == CH_NAMED && !MSScope::canonical(name ? name : "", c, sizeof(c))) return false;
  last_key[0] = 0;   // read again next time
  Preferences p; if (!p.begin(NVS_NS, false)) return false;
  bool ok = true;
  if (m == CH_DEFAULT) { if (p.isKey(k)) ok = p.remove(k); }
  else ok = p.putString(k, m == CH_NONE ? "-" : c) > 0;
  p.end();
  return ok;
}

const char* describe(Mode m, const char* name, char* out, size_t n) {
  if (m == CH_NAMED) snprintf(out, n, "%s", name);
  else if (m == CH_NONE) snprintf(out, n, "None (every repeater)");
  else { char d[34]; defaultScope(d, sizeof(d)); snprintf(out, n, "Radio default (%s)", d[0] ? d : "none"); }
  return out;
}

bool sendGroup(Mode m, const char* scope, uint32_t ts, const mesh::GroupChannel& ch, const char* sender, const char* text) {
  // the packet MeshCore's BaseChatMesh::sendGroupMessage builds: timestamp, TXT_TYPE_PLAIN, "<sender>: <text>"
  uint8_t temp[5 + MAX_TEXT_LEN + 32];
  memcpy(temp, &ts, 4);
  temp[4] = 0;
  int pl = snprintf((char*)&temp[5], 34, "%s: ", sender);
  if (pl < 0) return false;
  if (pl > 33) pl = 33;
  int tl = strlen(text);
  if (tl + pl > MAX_TEXT_LEN) tl = MAX_TEXT_LEN - pl;
  memcpy(&temp[5 + pl], text, tl);
  temp[5 + pl + tl] = 0;
  mesh::Packet* pkt = the_mesh.createGroupDatagram(PAYLOAD_TYPE_GRP_TXT, ch, temp, 5 + pl + tl);
  if (!pkt) return false;
  uint8_t hs = the_mesh.getNodePrefs()->path_hash_mode + 1;
  if (m == CH_NAMED && scope && scope[0]) {
    TransportKey key; key_for(scope, key.key);
    uint16_t codes[2] = { key.calcTransportCode(pkt), 0 };
    the_mesh.sendFlood(pkt, codes, 0, hs);
  } else {
    the_mesh.sendFlood(pkt, (uint32_t)0, hs);   // no scope: every repeater passes it on (unless it refuses unscoped floods)
  }
  return true;
}

// ------------------------------------------------------------------ region discovery
static const int MAX_RPT = 8;
static const uint32_t LISTEN_MS = 6000, SCAN_MAX_MS = 120000;
struct Scan {
  uint8_t key[MAX_RPT][32]; int8_t snr4[MAX_RPT]; uint8_t answered[MAX_RPT];   // 0 not yet, 1 answered, 2 no answer
  int nkeys, cur; uint32_t req; uint32_t tag; uint32_t t0;
  MSScope::List names;
};
enum State : uint8_t { S_IDLE, S_LISTEN, S_ASK, S_DONE };
static Scan* sc = nullptr;   // PSRAM, made on the first scan
static State st = S_IDLE;
static uint32_t s_seq = 1;

const MSScope::List* found() { return sc ? &sc->names : nullptr; }
bool scanning() { return st == S_LISTEN || st == S_ASK; }
uint32_t seq() { return s_seq; }

bool scanStart() {
  if (scanning()) return false;
  if (!sc) sc = (Scan*) heap_caps_calloc(1, sizeof(Scan), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!sc) return false;
  memset(sc, 0, sizeof(Scan));
  uint8_t cmd[6];
  cmd[0] = 0x80;                        // CTL_TYPE_NODE_DISCOVER_REQ, full keys (no prefix-only bit)
  cmd[1] = 1 << ADV_TYPE_REPEATER;      // repeaters only
  the_mesh.getRNG()->random((uint8_t*)&sc->tag, 4);
  memcpy(&cmd[2], &sc->tag, 4);
  mesh::Packet* req = the_mesh.createControlData(cmd, sizeof(cmd));
  if (!req) return false;
  the_mesh.sendZeroHop(req);
  sc->t0 = millis();
  st = S_LISTEN; s_seq++;
  Serial.println("SCOPE scan: discover sent, listening 6 s");
  return true;
}

void onControl(const mesh::Packet* pkt) {
  if (st != S_LISTEN || !sc || !pkt) return;
  if (pkt->payload_len < 6 + 32 || (pkt->payload[0] & 0xF0) != 0x90 || (pkt->payload[0] & 0x0F) != ADV_TYPE_REPEATER) return;
  if (memcmp(&pkt->payload[2], &sc->tag, 4) != 0) return;
  const uint8_t* k = &pkt->payload[6];
  for (int i = 0; i < sc->nkeys; i++) if (memcmp(sc->key[i], k, 32) == 0) return;
  if (sc->nkeys >= MAX_RPT) return;
  memcpy(sc->key[sc->nkeys], k, 32); sc->snr4[sc->nkeys] = (int8_t)(pkt->getSNR() * 4); sc->nkeys++;
  s_seq++;
}

static void finish_scan() {
  st = S_DONE; s_seq++;
  int a = 0; for (int i = 0; i < sc->nkeys; i++) if (sc->answered[i] == 1) a++;
  Serial.printf("SCOPE scan done: %d repeaters, %d answered, %d regions:", sc->nkeys, a, sc->names.n);
  for (int i = 0; i < sc->names.n; i++) Serial.printf(" %s", sc->names.name[i]);
  Serial.println();
}

void loop() {
  if (!sc || !scanning()) return;
  uint32_t now = millis();
  if (now - sc->t0 > SCAN_MAX_MS) { finish_scan(); return; }
  if (st == S_LISTEN) {
    if (now - sc->t0 < LISTEN_MS) return;
    Serial.printf("SCOPE scan: %d repeaters answered the discover\n", sc->nkeys);
    if (sc->nkeys == 0) { finish_scan(); return; }
    st = S_ASK; sc->cur = 0; sc->req = 0; s_seq++;
  }
  if (sc->cur >= sc->nkeys) { finish_scan(); return; }
  const uint8_t* pub = sc->key[sc->cur];
  if (!sc->req) {
    if (MSCmd::busy()) return;   // another screen's request is on the air: wait for it
    ContactInfo* c = the_mesh.lookupContactByPubKey(pub, 32);
    if (c && c->out_path_len == OUT_PATH_UNKNOWN) MSCmd::setRoute(*c, 0, nullptr);   // direct range: 0-hop route
    sc->req = MSCmd::regions(pub);
    return;
  }
  const MSCmd::Reply* r = MSCmd::result(MSCmd::RQ_REGIONS);
  if (!r || r->req_id != sc->req) return;
  if (r->state == MSCmd::ST_QUEUED || r->state == MSCmd::ST_SENDING || r->state == MSCmd::ST_WAITING) return;
  int added = 0;
  if (r->state == MSCmd::ST_DONE) { sc->answered[sc->cur] = 1; added = sc->names.addAnswer(r->lpp, r->lpp_len); }
  else sc->answered[sc->cur] = 2;
  Serial.printf("SCOPE %02X%02X%02X%02X: %s, %d new region%s\n", pub[0], pub[1], pub[2], pub[3],
                r->state == MSCmd::ST_DONE ? "answered" : "no answer", added, added == 1 ? "" : "s");
  sc->cur++; sc->req = 0; s_seq++;
}

const char* scanStatus(char* out, size_t n) {
  if (!sc || st == S_IDLE) snprintf(out, n, "Not searched yet");
  else if (st == S_LISTEN) snprintf(out, n, "Looking for repeaters in range... %d found", sc->nkeys);
  else if (st == S_ASK) snprintf(out, n, "Asking repeater %d of %d... %d region%s so far", sc->cur + 1, sc->nkeys, sc->names.n, sc->names.n == 1 ? "" : "s");
  else if (sc->nkeys == 0) snprintf(out, n, "No repeater in direct range answered");
  else {
    int a = 0; for (int i = 0; i < sc->nkeys; i++) if (sc->answered[i] == 1) a++;
    snprintf(out, n, "%d region%s from %d of %d repeaters", sc->names.n, sc->names.n == 1 ? "" : "s", a, sc->nkeys);
  }
  return out;
}

// ------------------------------------------------------------------ console
// scope                        default scope, each channel's scope, the last search
// scope default <#name|none>   set the radio's default scope
// scope channel <slot> <default|none|#name>
// scope scan                   find the regions of repeaters in direct range
bool console(const char* cmd, const char* arg) {
  if (strcmp(cmd, "scope") != 0) return false;
  char b[80];
  if (!arg || !*arg) {
    defaultScope(b, sizeof(b));
    Serial.printf("SCOPE default=%s\n", b[0] ? b : "none");
    for (int i = 0; i < MAX_GROUP_CHANNELS; i++) {
      ChannelDetails d;
      if (!the_mesh.getChannel(i, d) || !d.name[0]) continue;
      char nm[34]; Mode m = channelScope(d.channel.secret, nm, sizeof(nm));
      Serial.printf("SCOPE ch%d %s: %s\n", i, d.name, describe(m, nm, b, sizeof(b)));
    }
    Serial.printf("SCOPE scan: %s\n", scanStatus(b, sizeof(b)));
    if (sc) for (int i = 0; i < sc->names.n; i++) Serial.printf("SCOPE found %s\n", sc->names.name[i]);
    return true;
  }
  if (strncmp(arg, "default ", 8) == 0) {
    const char* v = arg + 8;
    bool ok = setDefault(strcmp(v, "none") == 0 ? "" : v);
    Serial.println(ok ? "OK scope default (read back with: scope)" : "ERR not a public scope name (letters, digits, - _ ., up to 29)");
    return true;
  }
  if (strncmp(arg, "channel ", 8) == 0) {
    int slot = -1; char v[40] = "";
    if (sscanf(arg + 8, "%d %39s", &slot, v) != 2) { Serial.println("ERR scope channel <slot> <default|none|#name>"); return true; }
    ChannelDetails d;
    if (slot < 0 || slot >= MAX_GROUP_CHANNELS || !the_mesh.getChannel(slot, d) || !d.name[0]) { Serial.println("ERR no channel in that slot"); return true; }
    Mode m = strcmp(v, "default") == 0 ? CH_DEFAULT : strcmp(v, "none") == 0 ? CH_NONE : CH_NAMED;
    bool ok = setChannelScope(d.channel.secret, m, v);
    Serial.println(ok ? "OK scope channel" : "ERR not a public scope name");
    return true;
  }
  if (strcmp(arg, "scan") == 0) { Serial.println(scanStart() ? "OK scope scan started" : "ERR a search is running"); return true; }
  Serial.println("ERR scope [default <#name|none> | channel <slot> <default|none|#name> | scan]");
  return true;
}

}  // namespace MSScopes
