#include "MSCmd.h"
#include <esp_heap_caps.h>
#include <target.h>
#include "MyMesh.h"

extern MyMesh the_mesh;

namespace MSCmd {

// companion protocol codes (examples/companion_radio/MyMesh.cpp)
enum : uint8_t {
  CMD_SEND_SELF_ADVERT = 7, CMD_SET_ADVERT_NAME = 8, CMD_ADD_UPDATE_CONTACT = 9, CMD_SET_RADIO_PARAMS = 11, CMD_SET_RADIO_TX_POWER = 12,
  CMD_RESET_PATH = 13, CMD_REMOVE_CONTACT = 15, CMD_SHARE_CONTACT = 16, CMD_EXPORT_CONTACT = 17, CMD_IMPORT_CONTACT = 18, CMD_SEND_LOGIN = 26, CMD_SEND_STATUS_REQ = 27,
  CMD_SET_CHANNEL = 32, CMD_REBOOT = 19, CMD_SET_DEVICE_PIN = 37, CMD_SET_OTHER_PARAMS = 38, CMD_RUN_CLI_COMMAND = 66, RESP_CLI = 29, CMD_SEND_TELEMETRY_REQ = 39, CMD_SEND_BINARY_REQ = 50, CMD_GET_STATS = 56,
  RESP_OK = 0, RESP_ERR = 1, RESP_SENT = 6, RESP_EXPORT_CONTACT = 11, RESP_STATS = 24,
  PUSH_LOGIN_OK = 0x85, PUSH_LOGIN_FAIL = 0x86, PUSH_STATUS = 0x87, PUSH_TELEMETRY = 0x8B, PUSH_BINARY = 0x8C,
};

static uint8_t (*q)[200] = nullptr; static size_t qlen[4]; static int qh = 0, qn = 0;
static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
// replies and the queue live in PSRAM (internal RAM is kept for Wi-Fi and Bluetooth)
static Reply* reps = nullptr;   // [0] newest, [1] radio stats, [2] packet stats, [3] repeater status
#define rep (reps[0])
#define rep_radio (reps[1])
#define rep_pk (reps[2])
#define rep_status (reps[3])
static uint32_t rseq = 0;
static bool have_radio = false, have_pk = false, have_status = false;
// contact export result (PSRAM)
static uint8_t* exp_blob = nullptr; static int exp_len = 0; static uint32_t exp_seq = 0; static bool exp_pending = false;
static void ensure() {
  if (!reps) reps = (Reply*) heap_caps_calloc(4, sizeof(Reply), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!exp_blob) exp_blob = (uint8_t*) heap_caps_calloc(1, 200, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!q) q = (uint8_t (*)[200]) heap_caps_calloc(4, 200, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}
static uint8_t pending_prefix[6];
static bool neighbours_pending = false;
static char note[64] = "";
struct Login { uint8_t prefix[6]; bool admin; uint32_t at_ms; };
static Login logins[8]; static int nlog = 0;

static void push(const uint8_t* f, size_t n) {
  ensure();
  portENTER_CRITICAL(&mux);
  if (qn < 4) { int slot = (qh + qn) % 4; memcpy(q[slot], f, n); qlen[slot] = n; qn++; }
  portEXIT_CRITICAL(&mux);
}

size_t takeFrame(uint8_t* dest) {
  size_t n = 0;
  if (!q) return 0;
  portENTER_CRITICAL(&mux);
  if (qn > 0) { n = qlen[qh]; memcpy(dest, q[qh], n); qh = (qh + 1) % 4; qn--; }
  portEXIT_CRITICAL(&mux);
  return n;
}

// terminal log (PSRAM): 40 lines of up to 120 characters
static char (*cli_log)[120] = nullptr; static int cli_n = 0;
static void cli_add(const char* s) {
  if (!cli_log) cli_log = (char (*)[120]) heap_caps_calloc(40, 120, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!cli_log) return;
  // multi-line replies become several lines
  while (*s) {
    const char* nl = strchr(s, '\n');
    size_t n = nl ? (size_t)(nl - s) : strlen(s);
    char* dst = cli_log[cli_n % 40];
    size_t m = n < 119 ? n : 119; memcpy(dst, s, m); dst[m] = 0;
    cli_n++;
    s += n; if (*s == '\n') s++;
  }
}
int cliLines() { return cli_n < 40 ? cli_n : 40; }
const char* cliLine(int i) { if (!cli_log) return ""; int first = cli_n < 40 ? 0 : cli_n - 40; return cli_log[(first + i) % 40]; }

static void begin_reply(Kind k) { rep.kind = k; rep.at_ms = millis(); rep.seq = ++rseq; }

void onFrame(const uint8_t* f, size_t len) {
  if (len < 1) return;
  ensure();
  switch (f[0]) {
    case RESP_SENT:
      if (len >= 10) { begin_reply(RK_SENT); rep.sent_flood = f[1]; memcpy(&rep.sent_timeout_ms, f + 6, 4); snprintf(note, sizeof(note), "Sent %s, waiting for the reply", f[1] ? "by flood" : "direct"); }
      break;
    case RESP_CLI: {
      begin_reply(RK_OK);
      char t[200]; size_t n = len - 1 < sizeof(t) - 1 ? len - 1 : sizeof(t) - 1;
      memcpy(t, f + 1, n); t[n] = 0;
      cli_add(n ? t : "(no reply)");
      snprintf(note, sizeof(note), "Command done");
      break;
    }
    case RESP_OK: begin_reply(RK_OK); snprintf(note, sizeof(note), "Done"); break;
    case RESP_EXPORT_CONTACT:
      exp_pending = false;
      exp_len = (int)(len - 1) > 199 ? 199 : (int)(len - 1);
      memcpy(exp_blob, f + 1, exp_len);
      exp_seq++;
      begin_reply(RK_OK); snprintf(note, sizeof(note), "Contact exported");
      break;
    case RESP_ERR: if (exp_pending) { exp_pending = false; exp_len = 0; exp_seq++; }
      begin_reply(RK_ERR); rep.err = len > 1 ? f[1] : 0;
      snprintf(note, sizeof(note), rep.err == 2 ? "Not found" : rep.err == 3 ? "Busy: try again" : rep.err == 6 ? "Not allowed" : "Error %d", rep.err);
      break;
    case PUSH_LOGIN_OK:
      if (len >= 8) {
        begin_reply(RK_LOGIN_OK); rep.admin = f[1] & 1; memcpy(rep.prefix, f + 2, 6);
        int slot = -1;
        for (int i = 0; i < nlog; i++) if (memcmp(logins[i].prefix, rep.prefix, 6) == 0) slot = i;
        if (slot < 0) { if (nlog == 8) { memmove(&logins[0], &logins[1], sizeof(Login) * 7); nlog--; } slot = nlog++; }
        memcpy(logins[slot].prefix, rep.prefix, 6); logins[slot].admin = rep.admin; logins[slot].at_ms = millis();
        snprintf(note, sizeof(note), rep.admin ? "Logged in as admin" : "Logged in as guest");
      }
      break;
    case PUSH_LOGIN_FAIL:
      if (len >= 8) { begin_reply(RK_LOGIN_FAIL); memcpy(rep.prefix, f + 2, 6); snprintf(note, sizeof(note), "Login refused: wrong password?"); }
      break;
    case PUSH_STATUS:
      if (len >= 8) {
        begin_reply(RK_STATUS); memcpy(rep.prefix, f + 2, 6);
        memset(&rep.status, 0, sizeof(rep.status));
        const uint8_t* d = f + 8; size_t n = len - 8;
        // RepeaterStats layout (examples/simple_repeater/MyMesh.h), packed little-endian
        auto u16 = [&](size_t o) -> uint16_t { return o + 2 <= n ? (uint16_t)(d[o] | d[o + 1] << 8) : 0; };
        auto u32 = [&](size_t o) -> uint32_t { return o + 4 <= n ? (uint32_t)(d[o] | d[o + 1] << 8 | d[o + 2] << 16 | d[o + 3] << 24) : 0; };
        RepeaterStatus& s = rep.status;
        s.batt_mv = u16(0); s.queue = u16(2); s.noise_floor = (int16_t)u16(4); s.last_rssi = (int16_t)u16(6);
        s.recv = u32(8); s.sent = u32(12); s.air_tx_s = u32(16); s.up_s = u32(20);
        s.sent_flood = u32(24); s.sent_direct = u32(28); s.recv_flood = u32(32); s.recv_direct = u32(36);
        s.errors = u16(40); s.last_snr4 = (int16_t)u16(42); s.dup_direct = u16(44); s.dup_flood = u16(46);
        s.air_rx_s = u32(48); s.recv_errors = u32(52);
        snprintf(note, sizeof(note), "Status received");
        rep_status = rep; have_status = true;
      }
      break;
    case PUSH_TELEMETRY:
      if (len >= 8) {
        begin_reply(RK_TELEMETRY); memcpy(rep.prefix, f + 2, 6);
        rep.lpp_len = len - 8 > sizeof(rep.lpp) ? sizeof(rep.lpp) : len - 8;
        memcpy(rep.lpp, f + 8, rep.lpp_len);
        snprintf(note, sizeof(note), "Telemetry received");
      }
      break;
    case PUSH_BINARY:
      if (len >= 6 && neighbours_pending) {
        neighbours_pending = false;
        begin_reply(RK_NEIGHBOURS); memcpy(rep.prefix, pending_prefix, 6);
        const uint8_t* d = f + 6; size_t n = len - 6;
        rep.nb_total = n >= 2 ? (d[0] | d[1] << 8) : 0;
        int cnt = n >= 4 ? (d[2] | d[3] << 8) : 0;
        rep.nb_count = 0;
        size_t o = 4;
        while (rep.nb_count < cnt && rep.nb_count < 24 && o + 9 <= n) {   // 4-byte prefix, heard seconds ago, SNR x4
          Neighbour& nb = rep.nb[rep.nb_count++];
          memcpy(nb.prefix, d + o, 4); memcpy(&nb.heard_ago_s, d + o + 4, 4); nb.snr4 = (int8_t)d[o + 8];
          o += 9;
        }
        snprintf(note, sizeof(note), "%d neighbours", rep.nb_total);
      }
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
}

static void with_key(uint8_t cmd, const uint8_t* pub) {
  uint8_t f[33]; f[0] = cmd; memcpy(f + 1, pub, 32);
  memcpy(pending_prefix, pub, 6);
  push(f, sizeof(f));
}

void login(const uint8_t* pub, const char* pw) {
  uint8_t f[1 + 32 + 16]; f[0] = CMD_SEND_LOGIN; memcpy(f + 1, pub, 32);
  size_t pl = strnlen(pw ? pw : "", 15);
  memcpy(f + 33, pw ? pw : "", pl);
  memcpy(pending_prefix, pub, 6);
  push(f, 33 + pl);
}
void status(const uint8_t* pub) { with_key(CMD_SEND_STATUS_REQ, pub); }
void telemetry(const uint8_t* pub) {
  uint8_t f[4 + 32] = { CMD_SEND_TELEMETRY_REQ, 0, 0, 0 }; memcpy(f + 4, pub, 32);
  memcpy(pending_prefix, pub, 6);
  push(f, sizeof(f));
}
void neighbours(const uint8_t* pub) {
  uint8_t f[1 + 32 + 11]; f[0] = CMD_SEND_BINARY_REQ; memcpy(f + 1, pub, 32);
  uint8_t* r = f + 33;
  r[0] = 0x06;            // REQ_TYPE_GET_NEIGHBOURS
  r[1] = 0;               // request version
  r[2] = 20;              // how many
  r[3] = 0; r[4] = 0;     // offset
  r[5] = 2;               // strongest first
  r[6] = 4;               // 4-byte key prefixes
  the_mesh.getRNG()->random(r + 7, 4);   // makes the packet hash unique
  memcpy(pending_prefix, pub, 6);
  neighbours_pending = true;
  push(f, sizeof(f));
}
void resetPath(const uint8_t* pub) { with_key(CMD_RESET_PATH, pub); }
void removeContact(const uint8_t* pub) { with_key(CMD_REMOVE_CONTACT, pub); }
void shareContact(const uint8_t* pub) { with_key(CMD_SHARE_CONTACT, pub); }

void setFavourite(const ContactInfo& c, bool fav) {
  uint8_t f[1 + 32 + 3 + MAX_PATH_SIZE + 32 + 4 + 8];
  int i = 0;
  f[i++] = CMD_ADD_UPDATE_CONTACT;
  memcpy(f + i, c.id.pub_key, 32); i += 32;
  f[i++] = c.type;
  f[i++] = fav ? (c.flags | 1) : (c.flags & ~1);
  f[i++] = c.out_path_len;
  memcpy(f + i, c.out_path, MAX_PATH_SIZE); i += MAX_PATH_SIZE;
  memcpy(f + i, c.name, 32); i += 32;
  memcpy(f + i, &c.last_advert_timestamp, 4); i += 4;
  memcpy(f + i, &c.gps_lat, 4); i += 4;
  memcpy(f + i, &c.gps_lon, 4); i += 4;
  push(f, i);
}

void setChannel(int idx, const char* name, const uint8_t secret16[16]) {
  uint8_t f[2 + 32 + 16] = { CMD_SET_CHANNEL, (uint8_t)idx };
  strncpy((char*)f + 2, name, 31);
  memcpy(f + 34, secret16, 16);
  push(f, sizeof(f));
}

void setRadio(float freq_mhz, float bw_khz, uint8_t sf, uint8_t cr) {
  uint8_t f[11]; f[0] = CMD_SET_RADIO_PARAMS;
  uint32_t fr = (uint32_t)lroundf(freq_mhz * 1000.0f), bw = (uint32_t)lroundf(bw_khz * 1000.0f);
  memcpy(f + 1, &fr, 4); memcpy(f + 5, &bw, 4); f[9] = sf; f[10] = cr;
  push(f, sizeof(f));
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
  char echo[124]; snprintf(echo, sizeof(echo), "$ %s", cmd); cli_add(echo);
  push(f, 1 + n);
}
void setBlePin(uint32_t pin) { uint8_t f[5]; f[0] = CMD_SET_DEVICE_PIN; memcpy(f + 1, &pin, 4); push(f, 5); }
void setOther(uint8_t manual_add, uint8_t tb, uint8_t tl, uint8_t te, uint8_t loc_policy, uint8_t multi_acks) {
  uint8_t f[5] = { CMD_SET_OTHER_PARAMS, manual_add, (uint8_t)((tb & 3) | ((tl & 3) << 2) | ((te & 3) << 4)), loc_policy, multi_acks };
  push(f, 5);
}
void exportContact(const uint8_t* pub) {
  ensure();
  uint8_t f[33]; f[0] = CMD_EXPORT_CONTACT;
  exp_pending = true;
  if (pub) { memcpy(f + 1, pub, 32); push(f, 33); } else push(f, 1);   // a 1-byte frame exports this radio's own advert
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

void reboot() { uint8_t f[7] = { CMD_REBOOT, 'r', 'e', 'b', 'o', 'o', 't' }; push(f, 7); }
void stats(uint8_t type) { uint8_t f[2] = { CMD_GET_STATS, type }; push(f, 2); }

const Reply& last() { ensure(); return rep; }
const Reply* lastRadio() { return have_radio ? &rep_radio : nullptr; }
const Reply* lastPackets() { return have_pk ? &rep_pk : nullptr; }
uint32_t seq() { return rseq; }
const char* lastNote() { return note; }

bool loggedIn(const uint8_t* p, bool* admin) {
  for (int i = 0; i < nlog; i++) if (memcmp(logins[i].prefix, p, 6) == 0) { if (admin) *admin = logins[i].admin; return true; }
  return false;
}

}  // namespace MSCmd
