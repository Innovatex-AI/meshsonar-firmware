#include "MSReact.h"
#include <ctype.h>
#include <stdio.h>
#include <string.h>

// The short form's emoji. The order is the wire format of MeshCore Open (MIT, see THIRD_PARTY_NOTICES.md): never change it.
static const char* const LIST[] = {
  "👍", "❤️", "😂", "🎉", "👏", "🔥", "😀", "😃", "😄", "😁", "😅", "😂", "🤣", "😊", "😇", "🙂", "🙃", "😉", "😌", "😍", "🥰", "😘",
  "😗", "😙", "😚", "😋", "😛", "😝", "😜", "🤪", "🤨", "🧐", "🤓", "😎", "🥸", "🤩", "🥳", "😏", "😒", "😞", "😔", "😟", "😕", "🙁",
  "😣", "😖", "😫", "😩", "🥺", "😢", "😭", "😤", "😠", "😡", "🤬", "🤯", "😳", "🥵", "🥶", "😱", "😨", "😰", "😥", "😓", "🤗", "🤔",
  "🤭", "🤫", "🤥", "😶", "👍", "👎", "👊", "✊", "🤛", "🤜", "🤞", "✌️", "🤟", "🤘", "👌", "🤌", "🤏", "👈", "👉", "👆", "👇", "☝️",
  "👋", "🤚", "🖐️", "✋", "🖖", "👏", "🙌", "👐", "🤲", "🤝", "🙏", "✍️", "💅", "🤳", "💪", "❤️", "🧡", "💛", "💚", "💙", "💜", "🖤",
  "🤍", "🤎", "💔", "❤️‍🔥", "❤️‍🩹", "💕", "💞", "💓", "💗", "💖", "💘", "💝", "💟", "💌", "💢", "💥", "💫", "💦", "💨", "🕳️", "💬",
  "👁️‍🗨️", "🗨️", "🗯️", "💭", "🎉", "🎊", "🎈", "🎁", "🎀", "🪅", "🪆", "🏆", "🥇", "🥈", "🥉", "⚽", "⚾", "🥎", "🏀", "🏐", "🏈",
  "🏉", "🎾", "🥏", "🎳", "🏏", "🏑", "🏒", "🥍", "🏓", "🏸", "🥊", "🥋", "🥅", "⛳", "🔥", "⭐", "🌟", "✨", "⚡", "💡", "🔦", "🏮",
  "🪔", "📱", "💻", "⌚", "📷", "📺", "📻", "🎵", "🎶", "🚀",
};
static const int LIST_N = sizeof(LIST) / sizeof(LIST[0]);
static_assert(LIST_N == 184, "the list of the short form has 184 emoji");

static uint32_t next_cp(const char*& s) {   // 0 at the end; a broken byte counts as itself
  const unsigned char* p = (const unsigned char*) s;
  if (!*p) return 0;
  int n = *p < 0x80 ? 0 : (*p & 0xE0) == 0xC0 ? 1 : (*p & 0xF0) == 0xE0 ? 2 : (*p & 0xF8) == 0xF0 ? 3 : 0;
  uint32_t c = n == 0 ? *p : *p & (0x3F >> n);
  for (int i = 1; i <= n; i++) { if ((p[i] & 0xC0) != 0x80) { s++; return *p; } c = c << 6 | (p[i] & 0x3F); }
  s += n + 1;
  return c;
}

static bool one_emoji(const char* s, size_t len) {
  char b[32];
  if (len == 0 || len >= sizeof(b)) return false;
  memcpy(b, s, len); b[len] = 0;
  const char* p = b;
  uint32_t first = next_cp(p), c;
  bool keycap = false, joined = false; int n = 1;
  while ((c = next_cp(p))) {
    if (c == 0xFE0F || c == 0x20E3) keycap = true;
    else if ((c >= 0x1F3FB && c <= 0x1F3FF) || (c >= 0xE0020 && c <= 0xE007F)) {}
    else if (c == 0x200D) joined = true;
    else if (joined) joined = false;
    else if (++n == 2 && first >= 0x1F1E6 && first <= 0x1F1FF && c >= 0x1F1E6 && c <= 0x1F1FF) {}   // a flag is two letters
    else return false;
  }
  return first >= 0x2000 || keycap;
}

static int hex(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; }

static void put(char* d, size_t n, const char* s, size_t len) { if (len >= n) len = n - 1; memcpy(d, s, len); d[len] = 0; }

bool MSReact::parse(const char* t, Reaction& r) {
  size_t len = strlen(t);
  r.target[0] = 0;
  if (len == 9 && t[0] == 'r' && t[1] == ':' && t[6] == ':') {
    for (int i = 2; i < 9; i++) if (i != 6 && hex(t[i]) < 0) return false;
    int i = hex(t[7]) * 16 + hex(t[8]);
    if (i >= LIST_N) return false;
    put(r.emoji, sizeof(r.emoji), LIST[i], strlen(LIST[i])); put(r.hash, sizeof(r.hash), t + 2, 4);
    return r.isShort = true;
  }
  const char* nl = strchr(t, '\n');
  if (!nl || strlen(nl + 1) != 8) return false;
  for (int i = 0; i < 8; i++) {
    unsigned char c = nl[1 + i];
    if (c >= 0x80 || !isalnum(c)) return false;
    c = tolower(c);
    r.hash[i] = c == 'o' ? '0' : c == 'i' || c == 'l' ? '1' : c;   // what people may read in its place
  }
  r.hash[8] = 0; r.isShort = false;
  const char *e = t, *e_end = nl, *name = nullptr, *name_end = nullptr;
  if (t[0] == '@' && t[1] == '[') {
    for (const char* p = nl - 1; p > t + 1; p--) if (*p == ']') { name = t + 2; name_end = p; e = p + 1; break; }
  } else if (nl > t && nl[-1] == ']') {
    const char* at = strstr(t, "@[");
    if (at && at < nl) { name = at + 2; name_end = nl - 1; e_end = at; }
  }
  if (!one_emoji(e, e_end - e)) return false;
  put(r.emoji, sizeof(r.emoji), e, e_end - e);
  if (name) put(r.target, sizeof(r.target), name, name_end - name);
  return true;
}

const char* MSReact::shown(const char* text, char* buf, size_t n) {
  Reaction r;
  if (!parse(text, r)) return text;
  snprintf(buf, n, "Reacted %s", r.emoji);
  return buf;
}

// one-at-a-time hash over UTF-16 units of "{time}{sender}{first 5 units of the text}"
static void mix(uint32_t& h, uint32_t u) { h += u; h += h << 10; h ^= h >> 6; }
static void mix_text(uint32_t& h, const char* s, int max) {
  uint32_t c;
  while (max > 0 && (c = next_cp(s))) {
    if (c < 0x10000) { mix(h, c); max--; continue; }
    c -= 0x10000;
    mix(h, 0xD800 | c >> 10);
    if (--max > 0) { mix(h, 0xDC00 | (c & 0x3FF)); max--; }
  }
}
void MSReact::shortHash(const char* text, uint32_t ts, const char* sender, char out[5]) {
  char d[12]; snprintf(d, sizeof(d), "%lu", (unsigned long) ts);
  uint32_t h = 0;
  mix_text(h, d, 99);
  if (sender) mix_text(h, sender, 999);
  mix_text(h, text, 5);
  h += h << 3; h ^= h >> 11; h += h << 15;
  snprintf(out, 5, "%04x", (unsigned)(h & 0xFFFF));
}

void MSReact::longHash(const char* text, uint32_t ts, bool room, Sha256 sha, char out[9]) {
  uint8_t d[5], one = 1, t4[4] = { (uint8_t) ts, (uint8_t)(ts >> 8), (uint8_t)(ts >> 16), (uint8_t)(ts >> 24) };
  if (room) sha(d, 5, &one, 1, (const uint8_t*) text, strlen(text)); else sha(d, 5, (const uint8_t*) text, strlen(text), t4, 4);
  uint64_t v = 0;
  for (uint8_t b : d) v = v << 8 | b;
  for (int i = 0; i < 8; i++) out[i] = "0123456789abcdefghjkmnpqrstvwxyz"[v >> (35 - 5 * i) & 31];
  out[8] = 0;
}

bool MSReact::names(const Reaction& r, const char* text, uint32_t ts, const char* sender, bool room, Sha256 sha) {
  char h[9];
  if (r.isShort) { shortHash(text, ts, sender, h); return strcmp(h, r.hash) == 0; }
  if (r.target[0] && sender && !room && strcmp(sender, r.target) != 0 &&
      !(strlen(sender) >= 20 && strncmp(sender, r.target, strlen(sender)) == 0)) return false;   // the store shortens long names
  longHash(text, ts, room, sha, h);
  return strcmp(h, r.hash) == 0;
}
