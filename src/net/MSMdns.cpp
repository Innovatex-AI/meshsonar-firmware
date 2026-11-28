#include "MSMdns.h"
#include <esp_heap_caps.h>
#include <lwip/sockets.h>
#include <lwip/inet.h>
#include <string.h>
#include <ctype.h>

namespace MSMdns {

static const uint16_t MDNS_PORT = 5353;
static const uint32_t MDNS_GROUP = 0xFB0000E0;   // 224.0.0.251 in network byte order (lwIP s_addr)
static const uint32_t TTL_HOST = 120, TTL_SHARED = 4500;
static const int BUF = 1500;

static char label[40] = "";
static char host[48] = "";        // label.local
static char inst[72] = "";        // label._meshsonar._tcp.local
static const char* SVC = "_meshsonar._tcp.local";
static const char* ENUM = "_services._dns-sd._udp.local";
static uint16_t svc_port = 80;
typedef char TxtEnt[48];
static TxtEnt* txt = nullptr; static int ntxt_ = 0;   // PSRAM (8 x 48 bytes)

static int sock = -1;
static uint32_t cur_ip = 0;
static uint8_t* rx = nullptr;     // PSRAM
static uint8_t* tx = nullptr;     // PSRAM
static uint32_t n_answered = 0;
static bool on = true;
static uint32_t announce_at[2] = { 0, 0 };

void configure(const char* l, uint16_t port, const char* const* t, int n) {
  strlcpy(label, l, sizeof(label));
  snprintf(host, sizeof(host), "%s.local", label);
  snprintf(inst, sizeof(inst), "%s.%s", label, SVC);
  svc_port = port;
  if (!txt) txt = (TxtEnt*)heap_caps_calloc(8, sizeof(TxtEnt), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  ntxt_ = !txt ? 0 : (n > 8 ? 8 : n);
  for (int i = 0; i < ntxt_; i++) strlcpy(txt[i], t[i], sizeof(txt[i]));
}
bool running() { return sock >= 0; }
const char* hostName() { return host; }
uint32_t answered() { return n_answered; }
void setEnabled(bool v) { on = v; }
bool enabled() { return on; }

static void close_sock() {
  if (sock < 0) return;
  struct ip_mreq mr; mr.imr_multiaddr.s_addr = MDNS_GROUP; mr.imr_interface.s_addr = htonl(INADDR_ANY);
  setsockopt(sock, IPPROTO_IP, IP_DROP_MEMBERSHIP, &mr, sizeof(mr));
  close(sock); sock = -1;
}

static bool open_sock() {
  if (!rx) rx = (uint8_t*)heap_caps_malloc(BUF, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!tx) tx = (uint8_t*)heap_caps_malloc(BUF, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!rx || !tx) return false;
  sock = socket(AF_INET, SOCK_DGRAM, 0);
  if (sock < 0) return false;
  int yes = 1; setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
  struct sockaddr_in a; memset(&a, 0, sizeof(a));
  a.sin_family = AF_INET; a.sin_port = htons(MDNS_PORT); a.sin_addr.s_addr = htonl(INADDR_ANY);
  if (bind(sock, (struct sockaddr*)&a, sizeof(a)) < 0) { close(sock); sock = -1; return false; }
  struct ip_mreq mr; mr.imr_multiaddr.s_addr = MDNS_GROUP; mr.imr_interface.s_addr = htonl(INADDR_ANY);
  if (setsockopt(sock, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mr, sizeof(mr)) < 0) { close(sock); sock = -1; return false; }
  uint8_t ttl = 255; setsockopt(sock, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof(ttl));
  fcntl(sock, F_SETFL, O_NONBLOCK);
  return true;
}

// ------------------------------------------------------------------ names
// reads a (possibly compressed) name at off into out as lower-case "a.b.c"; returns the offset after it, or -1
static int read_name(const uint8_t* p, int len, int off, char* out, int cap) {
  int o = 0, next = -1, jumps = 0;
  out[0] = 0;
  while (off < len) {
    uint8_t l = p[off];
    if (l == 0) { off++; break; }
    if ((l & 0xC0) == 0xC0) {
      if (off + 1 >= len || ++jumps > 16) return -1;
      if (next < 0) next = off + 2;
      off = ((l & 0x3F) << 8) | p[off + 1];
      continue;
    }
    if (l > 63 || off + 1 + l > len) return -1;
    if (o && o < cap - 1) out[o++] = '.';
    for (int i = 0; i < l && o < cap - 1; i++) out[o++] = (char)tolower(p[off + 1 + i]);
    out[o] = 0;
    off += 1 + l;
  }
  return next >= 0 ? next : off;
}

struct W {
  uint8_t* p; int n; bool full;
  void u8(uint8_t v) { if (n < BUF) p[n++] = v; else full = true; }
  void u16(uint16_t v) { u8(v >> 8); u8(v & 255); }
  void u32(uint32_t v) { u16(v >> 16); u16(v & 0xFFFF); }
  void name(const char* s) {   // dotted name, no compression
    while (*s) {
      const char* d = strchr(s, '.'); int l = d ? (int)(d - s) : (int)strlen(s);
      if (l > 63) l = 63;
      u8(l); for (int i = 0; i < l; i++) u8((uint8_t)s[i]);
      s += l; if (*s == '.') s++;
    }
    u8(0);
  }
  bool legacy;   // one-shot query answer (RFC 6762 6.7): no cache-flush bit, TTL at most 10 s
  int rr(const char* nm, uint16_t type, bool flush, uint32_t ttl) {   // returns the offset of rdlength
    name(nm); u16(type); u16(flush && !legacy ? 0x8001 : 0x0001); u32(legacy && ttl > 10 ? 10 : ttl); int at = n; u16(0); return at;
  }
  void end_rr(int at) { int l = n - at - 2; if (at + 1 < BUF) { p[at] = l >> 8; p[at + 1] = l & 255; } }
};

enum { R_PTR_SVC = 1, R_SRV = 2, R_TXT = 4, R_A = 8, R_PTR_ENUM = 16 };

static void put_records(W& w, int mask, uint32_t ip) {
  if (mask & R_PTR_ENUM) { int a = w.rr(ENUM, 12, false, TTL_SHARED); w.name(SVC); w.end_rr(a); }
  if (mask & R_PTR_SVC) { int a = w.rr(SVC, 12, false, TTL_SHARED); w.name(inst); w.end_rr(a); }
  if (mask & R_SRV) { int a = w.rr(inst, 33, true, TTL_HOST); w.u16(0); w.u16(0); w.u16(svc_port); w.name(host); w.end_rr(a); }
  if (mask & R_TXT) {
    int a = w.rr(inst, 16, true, TTL_SHARED);
    for (int i = 0; i < ntxt_; i++) { int l = strlen(txt[i]); w.u8(l); for (int k = 0; k < l; k++) w.u8((uint8_t)txt[i][k]); }
    if (!ntxt_) w.u8(0);
    w.end_rr(a);
  }
  if (mask & R_A) { int a = w.rr(host, 1, true, TTL_HOST); w.u32(ntohl(ip)); w.end_rr(a); }
}

static int count_bits(int m) { int c = 0; while (m) { c += m & 1; m >>= 1; } return c; }

static void send_to(const uint8_t* buf, int n, uint32_t addr, uint16_t port) {
  struct sockaddr_in d; memset(&d, 0, sizeof(d));
  d.sin_family = AF_INET; d.sin_port = htons(port); d.sin_addr.s_addr = addr;
  if (sendto(sock, buf, n, 0, (struct sockaddr*)&d, sizeof(d)) > 0) n_answered++;
}

// answers (an) go in the answer section, extras (ad) in the additional section
static void respond(uint16_t id, int an, int ad, uint32_t ip, const char* qname, uint16_t qtype, uint32_t to_addr, uint16_t to_port, bool legacy) {
  ad &= ~an;
  W w = { tx, 0, false, legacy };
  w.u16(legacy ? id : 0); w.u16(0x8400);
  w.u16(legacy ? 1 : 0); w.u16(count_bits(an)); w.u16(0); w.u16(count_bits(ad));
  if (legacy) { w.name(qname); w.u16(qtype); w.u16(1); }
  put_records(w, an, ip);
  put_records(w, ad, ip);
  if (w.full) return;
  send_to(tx, w.n, to_addr, to_port);
}

static void announce(uint32_t ip) {
  respond(0, R_PTR_SVC | R_SRV | R_TXT | R_A, 0, ip, nullptr, 0, MDNS_GROUP, MDNS_PORT, false);
}

static void handle(int len, uint32_t from_addr, uint16_t from_port, uint32_t ip) {
  if (len < 12) return;
  uint16_t id = (rx[0] << 8) | rx[1], flags = (rx[2] << 8) | rx[3];
  if (flags & 0x8000) return;              // a response, not a query
  int qd = (rx[4] << 8) | rx[5];
  bool legacy = from_port != MDNS_PORT;    // one-shot (legacy unicast) query: answer to the sender with its ID
  int off = 12, an = 0, ad = 0;
  char qname[96]; uint16_t first_type = 0; char first_name[96] = "";
  for (int q = 0; q < qd && q < 8; q++) {
    off = read_name(rx, len, off, qname, sizeof(qname));
    if (off < 0 || off + 4 > len) return;
    uint16_t type = (rx[off] << 8) | rx[off + 1];
    off += 4;
    int got = 0;
    bool any = type == 255;
    if (strcmp(qname, SVC) == 0 && (type == 12 || any)) { got = R_PTR_SVC; ad |= R_SRV | R_TXT | R_A; }
    else if (strcmp(qname, ENUM) == 0 && (type == 12 || any)) got = R_PTR_ENUM;
    else if (strcasecmp(qname, inst) == 0) {
      if (type == 33 || any) { got |= R_SRV; ad |= R_A; }
      if (type == 16 || any) got |= R_TXT;
    } else if (strcasecmp(qname, host) == 0 && (type == 1 || any)) got = R_A;
    if (got && !first_type) { first_type = type; strlcpy(first_name, qname, sizeof(first_name)); }
    an |= got;
  }
  if (!an) return;
  if (legacy) respond(id, an, ad, ip, first_name, first_type, from_addr, from_port, true);
  else respond(0, an, ad, ip, nullptr, 0, MDNS_GROUP, MDNS_PORT, false);
}

void tick(bool wifi_up, uint32_t ip) {
  bool want = on && wifi_up && ip != 0 && label[0];
  if (!want) { if (sock >= 0) { close_sock(); Serial.println("MDNS off"); } cur_ip = 0; return; }
  if (sock >= 0 && ip != cur_ip) close_sock();   // new address (reconnect): join again and announce the new one
  if (sock < 0) {
    static uint32_t last_try = 0;
    if (last_try && millis() - last_try < 10000) return;
    last_try = millis();
    if (!open_sock()) { Serial.println("MDNS could not open its socket"); return; }
    cur_ip = ip;
    announce_at[0] = millis() + 200; announce_at[1] = millis() + 1200;   // RFC 6762 8.3: at least two announcements, 1 s apart
    char a[16]; inet_ntoa_r(*(struct in_addr*)&ip, a, sizeof(a));
    Serial.printf("MDNS %s -> %s, service _meshsonar._tcp port %u\n", host, a, svc_port);
  }
  for (int i = 0; i < 2; i++) if (announce_at[i] && (int32_t)(millis() - announce_at[i]) >= 0) { announce_at[i] = 0; announce(ip); }
  for (int k = 0; k < 4; k++) {
    struct sockaddr_in from; socklen_t fl = sizeof(from);
    int n = recvfrom(sock, rx, BUF, MSG_DONTWAIT, (struct sockaddr*)&from, &fl);
    if (n <= 0) break;
    handle(n, from.sin_addr.s_addr, ntohs(from.sin_port), ip);
  }
}

}  // namespace MSMdns
