#include "MSCmd.h"
#include <Preferences.h>
#include <SHA256.h>
#include <esp_heap_caps.h>
#include <target.h>
#include "MyMesh.h"
#include "MSScope.h"

extern MyMesh the_mesh;

namespace MSCmd {

// companion protocol codes (examples/companion_radio/MyMesh.cpp)
enum : uint8_t {
  CMD_SEND_SELF_ADVERT = 7, CMD_SET_ADVERT_NAME = 8, CMD_ADD_UPDATE_CONTACT = 9, CMD_SET_RADIO_PARAMS = 11, CMD_SET_RADIO_TX_POWER = 12,
  CMD_RESET_PATH = 13, CMD_REMOVE_CONTACT = 15, CMD_SHARE_CONTACT = 16, CMD_EXPORT_CONTACT = 17, CMD_IMPORT_CONTACT = 18, CMD_SEND_LOGIN = 26, CMD_SEND_STATUS_REQ = 27,
  CMD_SET_CHANNEL = 32, CMD_REBOOT = 19, CMD_SET_DEVICE_PIN = 37, CMD_SET_OTHER_PARAMS = 38, CMD_RUN_CLI_COMMAND = 66, RESP_CLI = 29, CMD_SEND_TELEMETRY_REQ = 39, CMD_SEND_BINARY_REQ = 50, CMD_GET_STATS = 56, CMD_SEND_ANON_REQ = 57,
  RESP_OK = 0, RESP_ERR = 1, RESP_SENT = 6, RESP_EXPORT_CONTACT = 11, RESP_STATS = 24,
  PUSH_LOGIN_OK = 0x85, PUSH_LOGIN_FAIL = 0x86, PUSH_STATUS = 0x87, PUSH_TELEMETRY = 0x8B, PUSH_BINARY = 0x8C,
};
// remote request types (examples/simple_repeater/MyMesh.cpp)
static const uint8_t REQ_GET_NEIGHBOURS = 0x06, REQ_GET_OWNER_INFO = 0x07;
static const uint8_t ANON_REQ_TYPE_REGIONS = 0x01;   // examples/simple_repeater/MyMesh.cpp (answered only when sent direct)
static const uint8_t NB_PAGE = 14;   // a neighbours reply holds at most 14 entries of 9 bytes (130-byte results buffer)

// ------------------------------------------------------------------ frame queue to MeshCore (PSRAM)
// qreq marks the frame of the request in flight, so its RESP_SENT / RESP_ERR is told apart from plain answers.
static const int QN = 8;
static uint8_t (*q)[200] = nullptr; static size_t qlen[QN]; static bool qreq[QN]; static int qh = 0, qn = 0;
static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
static uint32_t n_dropped = 0;

// replies (PSRAM): [0] newest, [1] radio stats, [2] packet stats, [3] newest parsed status, [4..] one per request kind
static const int NREPS = 4 + RQ_COUNT;
static Reply* reps = nullptr;
#define rep (reps[0])
#define rep_radio (reps[1])
#define rep_pk (reps[2])
#define rep_status (reps[3])
#define SLOT(r) (reps[4 + (r)])
static uint32_t rseq = 0;
static bool have_radio = false, have_pk = false, have_status = false;
// contact export result (PSRAM)
static uint8_t* exp_blob = nullptr; static int exp_len = 0; static uint32_t exp_seq = 0;

// requests waiting for their turn (PSRAM). MeshCore keeps one pending request, so they go out one at a time.
struct Pending { uint8_t req; uint8_t pub[32]; uint8_t frame[64]; uint8_t len; uint16_t offset; uint32_t id; };
static const int RQ_MAX = 6;
static Pending* rq = nullptr; static int rq_n = 0;
static bool inflight = false; static uint8_t inflight_req = 0;
static uint32_t next_id = 1;

// answer window: MeshCore answers a command inside the same handleCmdFrame call that read it, so the first RESP_* after
// takeFrame handed a frame out is the answer to it. Anything else (the phone app's answers) is not ours.
static bool win_open = false, win_req = false; static uint8_t win_cmd = 0; static uint32_t win_ms = 0;
static uint32_t ack_seq = 0; static uint8_t ack_cmd = 0; static bool ack_ok = false; static uint8_t ack_err = 0;

static void ensure() {
  if (!reps) reps = (Reply*) heap_caps_calloc(NREPS, sizeof(Reply), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!exp_blob) exp_blob = (uint8_t*) heap_caps_calloc(1, 200, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!q) q = (uint8_t (*)[200]) heap_caps_calloc(QN, 200, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!rq) rq = (Pending*) heap_caps_calloc(RQ_MAX, sizeof(Pending), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}
static char note[64] = "";
struct Login { uint8_t prefix[6]; uint8_t role; uint8_t fw; uint32_t at_ms; bool stale; };
static Login logins[8]; static int nlog = 0;
// Logins survive a restart (NVS "mscmd"/"logins"): repeaters and rooms keep admins and members in their ACL, so after
// our restart the role is still right. They load as stale ("from before the restart") until a request confirms them.
struct LoginRec { uint8_t prefix[6]; uint8_t role; uint8_t fw; };
static bool logins_loaded = false;
static void logins_save() {
  LoginRec r[8]; for (int i = 0; i < nlog; i++) { memcpy(r[i].prefix, logins[i].prefix, 6); r[i].role = logins[i].role; r[i].fw = logins[i].fw; }
  Preferences pf; if (!pf.begin("mscmd", false)) return;
  pf.putBytes("logins", r, sizeof(LoginRec) * nlog); pf.end();
}
void clearLogins() { nlog = 0; logins_loaded = true; Preferences pf; if (pf.begin("mscmd", false)) { pf.remove("logins"); pf.end(); } }
static void logins_load() {
  if (logins_loaded) return;
  logins_loaded = true;
  Preferences pf; if (!pf.begin("mscmd", true)) return;
  LoginRec r[8]; size_t n = pf.getBytesLength("logins");
  if (n && n <= sizeof(r) && n % sizeof(LoginRec) == 0) {
    pf.getBytes("logins", r, n); nlog = n / sizeof(LoginRec);
    for (int i = 0; i < nlog; i++) { memcpy(logins[i].prefix, r[i].prefix, 6); logins[i].role = r[i].role; logins[i].fw = r[i].fw; logins[i].at_ms = millis(); logins[i].stale = true; }
  }
  pf.end();
}

static bool push(const uint8_t* f, size_t n, bool is_req = false) {
  ensure();
  if (!q || n == 0 || n > 200) return false;
  bool ok = false;
  portENTER_CRITICAL(&mux);
  if (qn < QN) { int slot = (qh + qn) % QN; memcpy(q[slot], f, n); qlen[slot] = n; qreq[slot] = is_req; qn++; ok = true; }
  portEXIT_CRITICAL(&mux);
  if (!ok) { n_dropped++; Serial.printf("MSCmd: queue to the radio full, command 0x%02X dropped\n", f[0]); }
  return ok;
}

size_t takeFrame(uint8_t* dest) {
  size_t n = 0; bool req = false;
  win_open = false;   // MeshCore asked again: whatever it read last has been handled
  if (!q) return 0;
  portENTER_CRITICAL(&mux);
  if (qn > 0) { n = qlen[qh]; req = qreq[qh]; memcpy(dest, q[qh], n); qh = (qh + 1) % QN; qn--; }
  portEXIT_CRITICAL(&mux);
  if (n) { win_open = true; win_req = req; win_cmd = dest[0]; win_ms = millis(); }
  return n;
}

static void begin_reply(Kind k) { rep.kind = k; rep.at_ms = millis(); rep.seq = ++rseq; }

const char* errText(uint8_t err) {
  switch (err) {
    case 1: return "not supported by this radio";
    case 2: return "not found";
    case 3: return "radio busy, try again";   // ERR_CODE_TABLE_FULL: MeshCore had no free packet to send it
    case 4: return "radio busy, try again";
    case 5: return "storage error";
    case 6: return "not allowed";
    case 0xFF: return "command queue full, try again";
    default: return "error";
  }
}

// ------------------------------------------------------------------ logins
static int login_find(const uint8_t* p) { logins_load(); for (int i = 0; i < nlog; i++) if (memcmp(logins[i].prefix, p, 6) == 0) return i; return -1; }
static void login_mark_stale(const uint8_t* p) { int i = login_find(p); if (i >= 0) logins[i].stale = true; }
static void login_forget(const uint8_t* p) {
  int i = login_find(p);
  if (i < 0) return;
  memmove(&logins[i], &logins[i + 1], sizeof(Login) * (nlog - i - 1)); nlog--;
  logins_save();
}

// ------------------------------------------------------------------ requests
static void finish(State st) {
  Reply& s = SLOT(inflight_req);
  s.state = st; s.at_ms = millis(); s.seq = ++rseq;
  inflight = false;
  if (st == ST_DONE) { int i = login_find(s.prefix); if (i >= 0) logins[i].stale = false; }   // it answered: it still knows us
  // one line per finished request, for testing from the serial console (no passwords, no payloads)
  static const char* RQN[] = { "login", "status", "telemetry", "neighbors", "owner", "regions", "?" };
  static const char* STN[] = { "none", "queued", "sending", "waiting", "answered", "refused", "error", "no answer" };
  Serial.printf("REQ %s %02X%02X%02X%02X -> %s\n", (int)inflight_req < 7 ? RQN[(int)inflight_req] : "?", s.prefix[0], s.prefix[1], s.prefix[2], s.prefix[3],
                (int)st < 8 ? STN[(int)st] : "?");
}

static uint32_t enqueue(Req r, const uint8_t* pub, const uint8_t* frame, uint8_t len, uint16_t offset) {
  ensure();
  if (!rq) return 0;
  // the same request for the same node already waiting or on the air: keep that one
  if (inflight && inflight_req == r && memcmp(SLOT(r).prefix, pub, 6) == 0 && (r != RQ_NEIGHBOURS || SLOT(r).nb_asked_offset == offset)) return SLOT(r).req_id;
  for (int i = 0; i < rq_n; i++) if (rq[i].req == r && memcmp(rq[i].pub, pub, 6) == 0) { rq[i].len = len; memcpy(rq[i].frame, frame, len); rq[i].offset = offset; return rq[i].id; }
  if (rq_n >= RQ_MAX) { n_dropped++; Serial.println("MSCmd: request queue full, request dropped"); return 0; }
  Pending& p = rq[rq_n++];
  p.req = r; memcpy(p.pub, pub, 32); memcpy(p.frame, frame, len); p.len = len; p.offset = offset; p.id = next_id++;
  rseq++;
  return p.id;
}

static void start_next() {
  while (!inflight && rq_n > 0) {
    Pending p = rq[0];
    memmove(&rq[0], &rq[1], sizeof(Pending) * (rq_n - 1)); rq_n--;
    Reply& s = SLOT(p.req);
    bool append = p.req == RQ_NEIGHBOURS && p.offset > 0 && memcmp(s.prefix, p.pub, 6) == 0;
    if (!append) {   // a fresh slot: nothing of the previous node's answer may show under this one
      memset(&s, 0, sizeof(s));
    }
    memcpy(s.prefix, p.pub, 6); s.req_id = p.id; s.nb_asked_offset = p.offset; s.tag_known = false; s.err = 0;
    s.sent_ms = millis(); s.deadline_ms = s.sent_ms + 5000;   // MeshCore answers RESP_SENT at once; 5 s is generous
    s.state = ST_SENDING; s.seq = ++rseq;
    inflight_req = p.req; inflight = true;
    if (!push(p.frame, p.len, true)) { s.err = 0xFF; finish(ST_ERROR); }
  }
}

void loop() {
  ensure();
  if (!reps) return;
  if (inflight) {
    Reply& s = SLOT(inflight_req);
    if ((int32_t)(millis() - s.deadline_ms) > 0) {
      // no answer: a "logged in" node may have restarted and forgotten us, so its login is unknown from now on
      login_mark_stale(s.prefix);
      finish(ST_TIMEOUT);
    }
  }
  start_next();
}

static void on_request_answer(const uint8_t* f, size_t len) {
  if (!inflight) return;
  Reply& s = SLOT(inflight_req);
  if (f[0] == RESP_SENT && len >= 10) {
    uint32_t est; memcpy(&est, f + 6, 4);
    memcpy(&s.tag, f + 2, 4); s.tag_known = true;
    s.sent_flood = f[1]; s.sent_timeout_ms = est;
    // MeshCore's own estimate plus 20 %, plus 2 s for the far node to work out its answer
    uint32_t wait = est + est / 5 + 2000;
    if (inflight_req == RQ_LOGIN && wait < 30000) wait = 30000;   // a refused password gets no answer at all
    s.sent_ms = millis(); s.deadline_ms = s.sent_ms + wait;
    s.state = ST_WAITING; s.seq = ++rseq;
    snprintf(note, sizeof(note), "Sent %s, waiting for the reply", f[1] ? "by flood" : "direct");
  } else if (f[0] == RESP_ERR) {
    s.err = len > 1 ? f[1] : 0;
    finish(ST_ERROR);
    snprintf(note, sizeof(note), "Not sent: %s", errText(s.err));
  } else {
    s.err = 0;
    finish(ST_ERROR);
  }
}

static bool inflight_for(Req r, const uint8_t* prefix6) { return inflight && inflight_req == r && memcmp(SLOT(r).prefix, prefix6, 6) == 0; }

static void parse_status(Reply& s, const uint8_t* d, size_t n) {
  memset(&s.status, 0, sizeof(s.status));
  auto u16 = [&](size_t o) -> uint16_t { return o + 2 <= n ? (uint16_t)(d[o] | d[o + 1] << 8) : 0; };
  auto u32 = [&](size_t o) -> uint32_t { return o + 4 <= n ? (uint32_t)(d[o] | d[o + 1] << 8 | d[o + 2] << 16 | d[o + 3] << 24) : 0; };
  RepeaterStatus& st = s.status;
  // RepeaterStats (simple_repeater/MyMesh.h, 56 bytes) and ServerStats (simple_room_server/MyMesh.cpp, 52 bytes) share
  // the first 48 bytes; a room then has n_posted and n_post_push, a repeater RX airtime and receive errors
  ContactInfo* c = the_mesh.lookupContactByPubKey(s.prefix, 6);
  st.room = c ? c->type == ADV_TYPE_ROOM : n == 52;
  st.batt_mv = u16(0); st.queue = u16(2); st.noise_floor = (int16_t)u16(4); st.last_rssi = (int16_t)u16(6);
  st.recv = u32(8); st.sent = u32(12); st.air_tx_s = u32(16); st.up_s = u32(20);
  st.sent_flood = u32(24); st.sent_direct = u32(28); st.recv_flood = u32(32); st.recv_direct = u32(36);
  st.errors = u16(40); st.last_snr4 = (int16_t)u16(42); st.dup_direct = u16(44); st.dup_flood = u16(46);
  if (st.room) { st.n_posted = u16(48); st.n_post_push = u16(50); }
  else { st.air_rx_s = u32(48); st.recv_errors = u32(52); }
}

void onFrame(const uint8_t* f, size_t len) {
  if (len < 1) return;
  ensure();
  if (!reps) return;
  if (f[0] < 0x80) {
    // an answer to a command: ours only straight after MeshCore read one of our frames
    bool ours = win_open && millis() - win_ms < 50;
    bool was_req = win_req; uint8_t cmd = win_cmd;
    win_open = false;
    if (!ours) return;
    if (was_req) { on_request_answer(f, len); return; }
    ack_cmd = cmd; ack_ok = f[0] != RESP_ERR; ack_err = f[0] == RESP_ERR && len > 1 ? f[1] : 0;
    switch (f[0]) {
      case RESP_CLI: {
        begin_reply(RK_OK);
        char t[200]; size_t n = len - 1 < sizeof(t) - 1 ? len - 1 : sizeof(t) - 1;
        memcpy(t, f + 1, n); t[n] = 0;
        Serial.printf("CLI %s\n", n ? t : "(no reply)");
        snprintf(note, sizeof(note), "Command done");
        break;
      }
      case RESP_OK: begin_reply(RK_OK); snprintf(note, sizeof(note), "Done"); break;
      case RESP_EXPORT_CONTACT:
        exp_len = (int)(len - 1) > 199 ? 199 : (int)(len - 1);
        memcpy(exp_blob, f + 1, exp_len);
        exp_seq++;
        begin_reply(RK_OK); snprintf(note, sizeof(note), "Contact exported");
        break;
      case RESP_ERR:
        if (cmd == CMD_EXPORT_CONTACT) { exp_len = 0; exp_seq++; }
        begin_reply(RK_ERR); rep.err = ack_err;
        snprintf(note, sizeof(note), "Error: %s", errText(rep.err));
        break;
      case RESP_STATS:
        if (len >= 2) {
          auto u32 = [&](size_t o) -> uint32_t { return o + 4 <= len ? (uint32_t)(f[o] | f[o + 1] << 8 | f[o + 2] << 16 | f[o + 3] << 24) : 0; };
          if (f[1] == 1 && len >= 14) {
            begin_reply(RK_STATS_RADIO);
            rep.noise_floor = (int16_t)(f[2] | f[3] << 8); rep.last_rssi = (int8_t)f[4]; rep.last_snr4 = (int8_t)f[5];
            rep.air_tx_s = u32(6); rep.air_rx_s = u32(10);
            rep_radio = rep; have_radio = true;
          } else if (f[1] == 2 && len >= 30) {
            begin_reply(RK_STATS_PACKETS);
            rep.pk_recv = u32(2); rep.pk_sent = u32(6); rep.pk_sent_flood = u32(10); rep.pk_sent_direct = u32(14);
            rep.pk_recv_flood = u32(18); rep.pk_recv_direct = u32(22); rep.pk_recv_err = u32(26);
            rep_pk = rep; have_pk = true;
          } else if (f[1] == 0 && len >= 11) {
            begin_reply(RK_STATS_CORE);
            rep.core_batt_mv = f[2] | f[3] << 8; rep.core_up_s = u32(4); rep.core_queue = f[10];
          }
        }
        break;
      default: break;
    }
    ack_seq++;
    return;
  }

  switch (f[0]) {
    case PUSH_LOGIN_OK:
      if (len >= 8) {
        // [0x85][permissions][prefix 6] + v7: [server time 4][ACL permissions][firmware level]. The ACL role is the real
        // one; the old byte 1 is only "admin or not" and means something else on room servers.
        const uint8_t* p = f + 2;
        uint8_t role = len >= 13 ? (f[12] & 3) : ((f[1] & 1) ? 3 : 0);
        uint8_t fw = len >= 14 ? f[13] : 0;
        int slot = login_find(p);
        if (slot < 0) { if (nlog == 8) { memmove(&logins[0], &logins[1], sizeof(Login) * 7); nlog--; } slot = nlog++; }
        memcpy(logins[slot].prefix, p, 6); logins[slot].role = role; logins[slot].fw = fw; logins[slot].at_ms = millis(); logins[slot].stale = false;
        logins_save();
        begin_reply(RK_LOGIN_OK); memcpy(rep.prefix, p, 6); rep.role = role; rep.admin = role == 3;
        snprintf(note, sizeof(note), "Logged in as %s", roleName(role));
        if (inflight_for(RQ_LOGIN, p)) { Reply& s = SLOT(RQ_LOGIN); s.kind = RK_LOGIN_OK; s.role = role; s.admin = role == 3; s.fw_level = fw; finish(ST_DONE); }
        else rseq++;   // the phone app logged in: same radio, same session on that node
      }
      break;
    case PUSH_LOGIN_FAIL:
      if (len >= 8) {
        login_forget(f + 2);
        begin_reply(RK_LOGIN_FAIL); memcpy(rep.prefix, f + 2, 6); snprintf(note, sizeof(note), "Login refused: wrong password?");
        if (inflight_for(RQ_LOGIN, f + 2)) { SLOT(RQ_LOGIN).kind = RK_LOGIN_FAIL; finish(ST_REFUSED); }
      }
      break;
    case PUSH_STATUS:   // MeshCore matches a status answer by key prefix only (legacy scheme)
      if (len >= 8 && inflight_for(RQ_STATUS, f + 2)) {
        Reply& s = SLOT(RQ_STATUS);
        s.kind = RK_STATUS;
        parse_status(s, f + 8, len - 8);
        finish(ST_DONE);
        rep_status = s; have_status = true;
        begin_reply(RK_STATUS); memcpy(rep.prefix, f + 2, 6); rep.status = s.status;
        snprintf(note, sizeof(note), "Status received");
      }
      break;
    case PUSH_TELEMETRY:
      if (len >= 8 && inflight_for(RQ_TELEMETRY, f + 2)) {
        Reply& s = SLOT(RQ_TELEMETRY);
        s.kind = RK_TELEMETRY;
        s.lpp_len = len - 8 > sizeof(s.lpp) ? sizeof(s.lpp) : len - 8;
        memcpy(s.lpp, f + 8, s.lpp_len);
        finish(ST_DONE);
        begin_reply(RK_TELEMETRY); memcpy(rep.prefix, f + 2, 6);
        snprintf(note, sizeof(note), "Telemetry received");
      }
      break;
    case PUSH_BINARY: {
      // [0x8C][0][tag 4][answer]. MeshCore also pushes answers it could not match with this code, so the tag from our
      // RESP_SENT has to match, not just "a binary request is pending".
      if (len < 6 || !inflight || (inflight_req != RQ_NEIGHBOURS && inflight_req != RQ_OWNER && inflight_req != RQ_REGIONS)) break;
      Reply& s = SLOT(inflight_req);
      if (!s.tag_known || memcmp(f + 2, &s.tag, 4) != 0) break;
      const uint8_t* d = f + 6; size_t n = len - 6;
      if (inflight_req == RQ_NEIGHBOURS) {
        s.kind = RK_NEIGHBOURS;
        s.nb_total = n >= 2 ? (d[0] | d[1] << 8) : 0;
        int cnt = n >= 4 ? (d[2] | d[3] << 8) : 0;
        if (s.nb_asked_offset == 0) s.nb_count = 0;
        size_t o = 4;
        for (int k = 0; k < cnt && s.nb_count < MAX_NB && o + 9 <= n; k++) {   // 4-byte prefix, heard seconds ago, SNR x4
          Neighbour& nb = s.nb[s.nb_count++];
          memcpy(nb.prefix, d + o, 4); memcpy(&nb.heard_ago_s, d + o + 4, 4); nb.snr4 = (int8_t)d[o + 8];
          o += 9;
        }
        finish(ST_DONE);
        begin_reply(RK_NEIGHBOURS); memcpy(rep.prefix, s.prefix, 6);
        snprintf(note, sizeof(note), "%d neighbors", s.nb_total);
      } else if (inflight_req == RQ_REGIONS) {
        s.kind = RK_REGIONS;
        s.lpp_len = n > sizeof(s.lpp) ? sizeof(s.lpp) : n;
        memcpy(s.lpp, d, s.lpp_len);
        finish(ST_DONE);
        begin_reply(RK_REGIONS); memcpy(rep.prefix, s.prefix, 6);
        snprintf(note, sizeof(note), "Regions received");
      } else {
        s.kind = RK_OWNER;
        size_t m = n < sizeof(s.owner) - 1 ? n : sizeof(s.owner) - 1;
        memcpy(s.owner, d, m); s.owner[m] = 0;
        finish(ST_DONE);
        begin_reply(RK_OWNER); memcpy(rep.prefix, s.prefix, 6);
        snprintf(note, sizeof(note), "Owner info received");
      }
      break;
    }
    default: break;
  }
}

// ------------------------------------------------------------------ request commands
uint32_t login(const uint8_t* pub, const char* pw) {
  uint8_t f[1 + 32 + 16]; f[0] = CMD_SEND_LOGIN; memcpy(f + 1, pub, 32);
  size_t pl = strnlen(pw ? pw : "", 15);
  memcpy(f + 33, pw ? pw : "", pl);
  return enqueue(RQ_LOGIN, pub, f, 33 + pl, 0);
}
uint32_t status(const uint8_t* pub) {
  uint8_t f[33]; f[0] = CMD_SEND_STATUS_REQ; memcpy(f + 1, pub, 32);
  return enqueue(RQ_STATUS, pub, f, sizeof(f), 0);
}
uint32_t telemetry(const uint8_t* pub) {
  uint8_t f[4 + 32] = { CMD_SEND_TELEMETRY_REQ, 0, 0, 0 }; memcpy(f + 4, pub, 32);
  return enqueue(RQ_TELEMETRY, pub, f, sizeof(f), 0);
}
uint32_t neighbours(const uint8_t* pub, uint16_t offset) {
  uint8_t f[1 + 32 + 11]; f[0] = CMD_SEND_BINARY_REQ; memcpy(f + 1, pub, 32);
  uint8_t* r = f + 33;
  r[0] = REQ_GET_NEIGHBOURS;
  r[1] = 0;               // request version
  r[2] = NB_PAGE;         // how many (14 fit in one answer)
  r[3] = offset & 0xFF; r[4] = offset >> 8;   // offset, little-endian
  r[5] = 2;               // strongest first
  r[6] = 4;               // 4-byte key prefixes
  the_mesh.getRNG()->random(r + 7, 4);   // makes the packet hash unique
  return enqueue(RQ_NEIGHBOURS, pub, f, sizeof(f), offset);
}
uint32_t ownerInfo(const uint8_t* pub) {
  uint8_t f[1 + 32 + 5]; f[0] = CMD_SEND_BINARY_REQ; memcpy(f + 1, pub, 32);
  f[33] = REQ_GET_OWNER_INFO;
  the_mesh.getRNG()->random(f + 34, 4);
  return enqueue(RQ_OWNER, pub, f, sizeof(f), 0);
}
uint32_t regions(const uint8_t* pub) {
  uint8_t f[1 + 32 + 2]; f[0] = CMD_SEND_ANON_REQ; memcpy(f + 1, pub, 32);
  f[33] = ANON_REQ_TYPE_REGIONS;
  f[34] = 0;   // reply path: 0 hops (the repeater answered a zero-hop discover, so it is in direct range)
  return enqueue(RQ_REGIONS, pub, f, sizeof(f), 0);
}
const Reply* result(Req r) { ensure(); return reps && r < RQ_COUNT ? &SLOT(r) : nullptr; }
bool busy() { return inflight || rq_n > 0; }
bool pending(Req r, const uint8_t* p) {
  if (inflight_for(r, p)) return true;
  for (int i = 0; i < rq_n; i++) if (rq[i].req == r && memcmp(rq[i].pub, p, 6) == 0) return true;
  return false;
}
int secondsLeft(Req r) {
  const Reply* s = result(r);
  if (!s || !inflight || inflight_req != r) return 0;
  int32_t left = (int32_t)(s->deadline_ms - millis());
  return left > 0 ? (left + 999) / 1000 : 0;
}

// ------------------------------------------------------------------ plain commands
static void with_key(uint8_t cmd, const uint8_t* pub) {
  uint8_t f[33]; f[0] = cmd; memcpy(f + 1, pub, 32);
  push(f, sizeof(f));
}
void resetPath(const uint8_t* pub) { with_key(CMD_RESET_PATH, pub); }
void removeContact(const uint8_t* pub) { with_key(CMD_REMOVE_CONTACT, pub); }
void shareContact(const uint8_t* pub) { with_key(CMD_SHARE_CONTACT, pub); }

static bool add_update(const ContactInfo& c, uint8_t flags, uint8_t path_len, const uint8_t* path) {
  uint8_t f[1 + 32 + 3 + MAX_PATH_SIZE + 32 + 4 + 8 + 4];
  int i = 0;
  f[i++] = CMD_ADD_UPDATE_CONTACT;
  memcpy(f + i, c.id.pub_key, 32); i += 32;
  f[i++] = c.type;
  f[i++] = flags;
  f[i++] = path_len;
  memcpy(f + i, path, MAX_PATH_SIZE); i += MAX_PATH_SIZE;
  memcpy(f + i, c.name, 32); i += 32;
  memcpy(f + i, &c.last_advert_timestamp, 4); i += 4;
  memcpy(f + i, &c.gps_lat, 4); i += 4;
  memcpy(f + i, &c.gps_lon, 4); i += 4;
  // last heard: without it MeshCore stamps "now" (MyMesh.cpp, CMD_ADD_UPDATE_CONTACT), which would move the contact
  // to the top of "last heard" just for being starred
  memcpy(f + i, &c.lastmod, 4); i += 4;
  return push(f, i);
}
void setFavourite(const ContactInfo& c, bool fav) { add_update(c, fav ? (c.flags | 1) : (c.flags & ~1), c.out_path_len, c.out_path); }
bool putContact(const ContactInfo& c) { return add_update(c, c.flags, c.out_path_len, c.out_path); }
int queueFree() { ensure(); portENTER_CRITICAL(&mux); int n = QN - qn; portEXIT_CRITICAL(&mux); return n; }
void setRoute(const ContactInfo& c, uint8_t path_len, const uint8_t* path) {
  uint8_t p[MAX_PATH_SIZE] = {};
  if (path && path_len != 0xFF) { size_t b = (size_t)(path_len & 63) * ((path_len >> 6) + 1); memcpy(p, path, b < sizeof(p) ? b : sizeof(p)); }
  add_update(c, c.flags, path_len, p);
}

void setChannel(int idx, const char* name, const uint8_t secret16[16]) {
  uint8_t f[2 + 32 + 16] = { CMD_SET_CHANNEL, (uint8_t)idx };
  strncpy((char*)f + 2, name, 31);
  memcpy(f + 34, secret16, 16);
  push(f, sizeof(f));
}

void setRadio(float freq_mhz, float bw_khz, uint8_t sf, uint8_t cr, bool repeat) {
  // the repeat byte must always be sent: MeshCore takes a missing one as "repeat off" (it used to switch repeating off
  // whenever the radio settings were changed on this screen)
  uint8_t f[12]; f[0] = CMD_SET_RADIO_PARAMS;
  uint32_t fr = (uint32_t)lroundf(freq_mhz * 1000.0f), bw = (uint32_t)lroundf(bw_khz * 1000.0f);
  memcpy(f + 1, &fr, 4); memcpy(f + 5, &bw, 4); f[9] = sf; f[10] = cr; f[11] = repeat ? 1 : 0;
  push(f, sizeof(f));
}
void setAutoAdd(uint8_t config, uint8_t max_hops) { uint8_t f[3] = { 58 /* CMD_SET_AUTOADD_CONFIG */, config, max_hops }; push(f, 3); }
bool setFloodScope(const char* name) {
  if (!name || !*name) { uint8_t f[1] = { 63 /* CMD_SET_DEFAULT_FLOOD_SCOPE */ }; push(f, 1); return true; }
  char c[MSScope::MAX_NAME + 2];
  if (!MSScope::canonical(name, c, sizeof(c))) return false;
  uint8_t f[1 + 31 + 16] = {}; f[0] = 63;
  strncpy((char*)f + 1, c, 30);
  // MeshCore TransportKeyStore::getAutoKeyFor: SHA-256 of "#name". Before 0.4 this hashed the name as typed, so "ohio"
  // (no '#') gave a key no repeater knew.
  SHA256 sha; sha.update(c, strlen(c)); uint8_t h[32]; sha.finalize(h, 32);
  memcpy(f + 32, h, 16);
  push(f, sizeof(f));
  return true;
}
void setTxPower(int8_t dbm) { uint8_t f[2] = { CMD_SET_RADIO_TX_POWER, (uint8_t)dbm }; push(f, 2); }
void setName(const char* name) {
  uint8_t f[33]; f[0] = CMD_SET_ADVERT_NAME;
  size_t n = strnlen(name, 31); memcpy(f + 1, name, n);
  push(f, 1 + n);
}
void advert(bool flood) { uint8_t f[2] = { CMD_SEND_SELF_ADVERT, (uint8_t)(flood ? 1 : 0) }; push(f, 2); }
void localCli(const char* cmd) {
  uint8_t f[160]; f[0] = CMD_RUN_CLI_COMMAND;
  size_t n = strnlen(cmd, 150); memcpy(f + 1, cmd, n);
  if (n < 2) { f[1 + n] = ' '; n++; }   // the handler wants at least 2 bytes of command
  push(f, 1 + n);
}
void setPathHashMode(uint8_t mode) { uint8_t f[3] = { 61 /* CMD_SET_PATH_HASH_MODE */, 0, (uint8_t)(mode > 2 ? 2 : mode) }; push(f, 3); }
void setBlePin(uint32_t pin) { uint8_t f[5]; f[0] = CMD_SET_DEVICE_PIN; memcpy(f + 1, &pin, 4); push(f, 5); }
void setOther(uint8_t manual_add, uint8_t tb, uint8_t tl, uint8_t te, uint8_t loc_policy, uint8_t multi_acks) {
  uint8_t f[5] = { CMD_SET_OTHER_PARAMS, manual_add, (uint8_t)((tb & 3) | ((tl & 3) << 2) | ((te & 3) << 4)), loc_policy, multi_acks };
  push(f, 5);
}
void exportContact(const uint8_t* pub) {
  ensure();
  uint8_t f[33]; f[0] = CMD_EXPORT_CONTACT;
  bool ok = pub ? (memcpy(f + 1, pub, 32), push(f, 33)) : push(f, 1);   // a 1-byte frame exports this radio's own advert
  if (!ok) { exp_len = 0; exp_seq++; }
}
void importContact(const uint8_t* advert, int len) {
  if (!advert || len <= 0 || len > 190) return;
  uint8_t f[200]; f[0] = CMD_IMPORT_CONTACT; memcpy(f + 1, advert, len);
  push(f, 1 + len);
}
void addContactByKey(const uint8_t* pub, uint8_t type, const char* name) {
  uint8_t f[1 + 32 + 3 + MAX_PATH_SIZE + 32 + 4 + 8];
  int i = 0;
  f[i++] = CMD_ADD_UPDATE_CONTACT;
  memcpy(f + i, pub, 32); i += 32;
  f[i++] = type; f[i++] = 0; f[i++] = 0xFF;   // no flags, path unknown: messages go by flood until a path is learnt
  memset(f + i, 0, MAX_PATH_SIZE); i += MAX_PATH_SIZE;
  memset(f + i, 0, 32); strncpy((char*)f + i, name ? name : "", 31); i += 32;
  memset(f + i, 0, 4 + 8); i += 4 + 8;         // advert time and position unknown
  push(f, i);
}
uint32_t exportSeq() { return exp_seq; }
const uint8_t* exportBlob(int* len) { if (len) *len = exp_len; return exp_len > 0 ? exp_blob : nullptr; }
const Reply* lastStatus() { return have_status ? &rep_status : nullptr; }
uint32_t ackSeq() { return ack_seq; }
uint8_t ackCmd() { return ack_cmd; }
bool ackOk() { return ack_ok; }
uint8_t ackErr() { return ack_err; }
uint32_t dropped() { return n_dropped; }

void reboot() { uint8_t f[7] = { CMD_REBOOT, 'r', 'e', 'b', 'o', 'o', 't' }; push(f, 7); }
void stats(uint8_t type) { uint8_t f[2] = { CMD_GET_STATS, type }; push(f, 2); }

const Reply& last() { ensure(); return rep; }
const Reply* lastRadio() { return have_radio ? &rep_radio : nullptr; }
const Reply* lastPackets() { return have_pk ? &rep_pk : nullptr; }
uint32_t seq() { return rseq; }
const char* lastNote() { return note; }

bool loggedIn(const uint8_t* p, bool* admin) {
  int i = login_find(p);
  if (i < 0 || logins[i].stale) return false;
  if (admin) *admin = logins[i].role == 3;
  return true;
}
bool loginInfo(const uint8_t* p, uint8_t* role, uint32_t* age_s, bool* stale, uint8_t* fw_level) {
  int i = login_find(p);
  if (i < 0) return false;
  if (role) *role = logins[i].role;
  if (age_s) *age_s = (millis() - logins[i].at_ms) / 1000;
  if (stale) *stale = logins[i].stale;
  if (fw_level) *fw_level = logins[i].fw;
  return true;
}
const char* roleName(uint8_t role) {
  switch (role & 3) { case 0: return "Guest"; case 1: return "Read-only"; case 2: return "Member"; default: return "Admin"; }
}

}  // namespace MSCmd
