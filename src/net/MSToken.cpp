#include "MSToken.h"
#include <stdio.h>
#include <string.h>

namespace MSToken {

void hexUpper(const uint8_t* b, int n, char* out) {
  static const char* H = "0123456789ABCDEF";
  for (int i = 0; i < n; i++) { out[2 * i] = H[b[i] >> 4]; out[2 * i + 1] = H[b[i] & 15]; }
  out[2 * n] = 0;
}

int b64url(const uint8_t* in, int n, char* out) {
  static const char* T = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
  int o = 0;
  for (int i = 0; i < n; i += 3) {
    uint32_t v = in[i] << 16 | (i + 1 < n ? in[i + 1] << 8 : 0) | (i + 2 < n ? in[i + 2] : 0);
    out[o++] = T[(v >> 18) & 63]; out[o++] = T[(v >> 12) & 63];
    if (i + 1 < n) out[o++] = T[(v >> 6) & 63];
    if (i + 2 < n) out[o++] = T[v & 63];
  }
  out[o] = 0;
  return o;
}

bool normalizeKey(const char* in, char out[65]) {
  if (!in) return false;
  while (*in == ' ' || *in == '\t') in++;
  int n = 0;
  for (; in[n] && in[n] != ' ' && in[n] != '\t' && in[n] != '\r' && in[n] != '\n'; n++) {
    char c = in[n];
    bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
    if (!hex || n >= 64) return false;
    out[n] = (c >= 'a' && c <= 'f') ? (char)(c - 32) : c;
  }
  for (const char* t = in + n; *t; t++) if (*t != ' ' && *t != '\t' && *t != '\r' && *t != '\n') return false;
  out[n < 65 ? n : 64] = 0;
  return n == 64;
}

int payload(char* out, size_t n, const char* key_hex, uint32_t iat, const char* fw_version, const char* owner_hex) {
  return payloadFor(out, n, key_hex, iat, fw_version, owner_hex, AUD, LIFETIME_S);
}

int payloadFor(char* out, size_t n, const char* key_hex, uint32_t iat, const char* fw_version, const char* owner_hex,
               const char* aud, uint32_t lifetime_s) {
  int pl = snprintf(out, n, "{\"publicKey\":\"%s\",\"aud\":\"%s\",\"iat\":%lu,\"exp\":%lu,\"client\":\"meshsonar-fw/%s\"",
                    key_hex, aud, (unsigned long)iat, (unsigned long)(iat + lifetime_s), fw_version);
  if (pl < 0 || (size_t)pl >= n) return -1;
  if (owner_hex && *owner_hex) {
    int k = snprintf(out + pl, n - pl, ",\"owner\":\"%s\"", owner_hex);
    if (k < 0 || (size_t)(pl + k) >= n) return -1;
    pl += k;
  }
  if ((size_t)pl + 2 > n) return -1;
  out[pl++] = '}'; out[pl] = 0;
  return pl;
}

int signingInput(char* tok, size_t n, const char* pl, int pl_len) {
  size_t hl = strlen(HEADER_B64);
  size_t need = hl + 1 + 4 * ((pl_len + 2) / 3) + 1;
  if (pl_len < 0 || need > n) return -1;
  memcpy(tok, HEADER_B64, hl);
  tok[hl] = '.';
  int b = b64url((const uint8_t*)pl, pl_len, tok + hl + 1);
  return (int)hl + 1 + b;
}

int finish(char* tok, size_t n, int sl, const uint8_t sig[64]) {
  if (sl < 0 || (size_t)sl + 1 + 128 + 1 > n) return -1;
  tok[sl] = '.';
  hexUpper(sig, 64, tok + sl + 1);
  return sl + 1 + 128;
}

}  // namespace MSToken
