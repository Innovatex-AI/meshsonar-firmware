// UTF-8 helpers for the message store and the compose field (pure, unit-tested natively in test/test_utf8). MeshCore
// limits text by BYTES (MAX_TEXT_LEN 160); an accented letter is 2 bytes and most emoji 4, so a cut by bytes must never
// land inside a character, or the receiver shows a broken glyph.
#pragma once
#include <stddef.h>
#include <string.h>

namespace MSUtf8 {
  // the length of the longest prefix of s, at most max bytes, that ends on a character boundary
  inline size_t fitLen(const char* s, size_t max) {
    size_t n = strlen(s);
    if (n <= max) return n;
    size_t k = max;
    while (k > 0 && (((unsigned char)s[k]) & 0xC0) == 0x80) k--;   // s[k] is a continuation byte: back to its lead byte
    return k;
  }
}

// copies at most n-1 bytes of s into d without cutting a character in half; always terminated
inline void utf8_copy(char* d, const char* s, size_t n) {
  if (!d || n == 0) return;
  if (!s) { d[0] = 0; return; }
  size_t k = MSUtf8::fitLen(s, n - 1);
  memcpy(d, s, k);
  d[k] = 0;
}
