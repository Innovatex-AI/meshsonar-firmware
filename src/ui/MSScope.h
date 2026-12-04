// Flood scopes (MeshCore 1.19 "regions"): pure helpers, unit-tested natively in test/test_scope.
//
// A repeater with regions configured only passes on a flood whose transport code was made with the key of a region it
// allows. A public region's key is the first 16 bytes of SHA-256 of "#" + its name (MeshCore RegionMap::getTransportKeysFor
// and TransportKeyStore::getAutoKeyFor), with or without the "#" in the name as typed. Private "$" regions have keys that
// cannot be worked out from the name, and "*" is the wildcard (no scope): neither can be chosen here.
// The canonical form kept on this radio is "#name": letters, digits, '-', '_' and '.', at most 29 characters after the '#'
// (NodePrefs::default_scope_name is 31 bytes). Case is kept: MeshCore's key is case-sensitive.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace MSScope {
  static const size_t MAX_NAME = 29;   // characters after '#'

  inline bool nameChar(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.';
  }
  // in: what was typed or received (spaces around and one leading '#' allowed); out: "#name". false = not a public scope
  // name. An empty input is valid only when allow_empty (out = "": no scope).
  inline bool canonical(const char* in, size_t len, char* out, size_t out_n, bool allow_empty = false) {
    if (!in || !out || out_n < 2) return false;
    out[0] = 0;
    size_t b = 0, e = len;
    while (b < e && (in[b] == ' ' || in[b] == '\t' || in[b] == '\r' || in[b] == '\n')) b++;
    while (e > b && (in[e - 1] == ' ' || in[e - 1] == '\t' || in[e - 1] == '\r' || in[e - 1] == '\n' || in[e - 1] == 0)) e--;
    if (b == e) return allow_empty;
    if (in[b] == '#') b++;
    size_t n = e - b;
    if (n == 0 || n > MAX_NAME || n + 2 > out_n) return false;
    for (size_t i = b; i < e; i++) if (!nameChar(in[i])) return false;   // also refuses '$' (private) and '*' (wildcard)
    out[0] = '#'; memcpy(out + 1, in + b, n); out[n + 1] = 0;
    return true;
  }
  inline bool canonical(const char* in, char* out, size_t out_n, bool allow_empty = false) {
    return canonical(in, in ? strlen(in) : 0, out, out_n, allow_empty);
  }

  // A list of distinct canonical names (region discovery results), fixed size, no heap.
  struct List {
    static const int MAX = 16;
    char name[MAX][MAX_NAME + 2];
    int n;
    void clear() { n = 0; }
    bool has(const char* c) const { for (int i = 0; i < n; i++) if (strcmp(name[i], c) == 0) return true; return false; }
    bool add(const char* raw, size_t len) {
      char c[MAX_NAME + 2];
      if (!canonical(raw, len, c, sizeof(c))) return false;
      if (has(c) || n >= MAX) return false;
      strcpy(name[n++], c);
      return true;
    }
    // MeshCore REGIONS answer after the tag: repeater clock (4 bytes), then names separated by commas (each without its
    // '#', a trailing comma, no NUL needed); "*" (the repeater floods unscoped packets too) and private names are skipped.
    // Returns how many new names were added.
    int addAnswer(const uint8_t* d, size_t len) {
      if (!d || len <= 4) return 0;
      int before = n;
      const char* p = (const char*)d + 4; size_t m = len - 4, s = 0;
      for (size_t i = 0; i <= m; i++) {
        if (i == m || p[i] == ',' || p[i] == 0) {
          if (i > s) add(p + s, i - s);
          s = i + 1;
          if (i < m && p[i] == 0) break;
        }
      }
      return n - before;
    }
  };

  // NVS key for a channel's own scope: "c" + the first 6 bytes of its secret in hex (13 characters, NVS allows 15)
  inline void channelKey(const uint8_t* secret, char out[14]) {
    static const char H[] = "0123456789abcdef";
    out[0] = 'c';
    for (int i = 0; i < 6; i++) { out[1 + 2 * i] = H[secret[i] >> 4]; out[2 + 2 * i] = H[secret[i] & 15]; }
    out[13] = 0;
  }
}
