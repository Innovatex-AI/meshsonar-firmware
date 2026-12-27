#include "MSPredict.h"
#include "MSWordsData.h"
#include <string.h>

namespace MSPredict {

static bool upper(char c) { return c >= 'A' && c <= 'Z'; }
static char low(char c) { return upper(c) ? (char)(c + 32) : c; }
static char up(char c) { return c >= 'a' && c <= 'z' ? (char)(c - 32) : c; }

static const char DIGIT[] = "22233344455566677778889999";   // a to z
char digitOf(char c) { c = low(c); return c >= 'a' && c <= 'z' ? DIGIT[c - 'a'] : 0; }
const char* lettersOf(char d) {
  static const char* const L[] = { "abc", "def", "ghi", "jkl", "mno", "pqrs", "tuv", "wxyz" };
  return d >= '2' && d <= '9' ? L[d - '2'] : "";
}

// every word of one first letter, in ASCII order
template <class F> static void each(char first, F f) {
  if (first < 'a' || first > 'z') return;
  Word w = "";
  for (int i = MS_WORD_FIRST[first - 'a'], end = MS_WORD_FIRST[first - 'a' + 1]; i < end; ) {
    int keep = MS_WORDS[i] >> 4, add = MS_WORDS[i] & 15; i++;
    memcpy(w + keep, MS_WORDS + i, add); w[keep + add] = 0;
    i += add;
    f((const char*)w, MS_WORDS[i++]);
  }
}

// The best few seen so far, sorted. A place is a number: smaller is better.
struct Best {
  static const int N = 8;
  Word w[N]; uint16_t at[N]; int n = 0, max;
  explicit Best(int m) : max(m > N ? N : m) {}
  void add(const char* s, uint16_t place) {
    if (max <= 0 || (n == max && place >= at[n - 1])) return;
    int i = n < max ? n++ : n - 1;
    for (; i > 0 && at[i - 1] > place; i--) { at[i] = at[i - 1]; memcpy(w[i], w[i - 1], WORD_MAX); }
    at[i] = place; strcpy(w[i], s);
  }
};

// "monday" to "Monday": how a word with capital letters is written
static void spelling(Word w) {
  size_t n = strlen(w);
  for (const char* p = MS_WORD_CASE; *p; ) {
    const char* e = strchr(p, ' ');
    if ((size_t)(e - p) == n) {
      size_t k = 0;
      while (k < n && low(p[k]) == w[k]) k++;
      if (k == n) { memcpy(w, p, n); return; }
    }
    p = e + 1;
  }
}
static bool hasUpper(const char* s) { for (; *s; s++) if (upper(*s)) return true; return false; }

int complete(const char* typed, Word* out, int max) {
  char key[WORD_MAX]; int n = 0, letters = 0, capitals = 0;
  for (const char* p = typed; *p; p++) {
    if (*p == '\'') continue;
    if (n >= WORD_MAX - 1 || !digitOf(*p)) return 0;
    letters++; if (upper(*p)) capitals++;
    key[n++] = low(*p);
  }
  key[n] = 0;
  if (!n) return 0;
  char typedLow[WORD_MAX * 2]; size_t tl = 0;
  for (; typed[tl] && tl < sizeof(typedLow) - 1; tl++) typedLow[tl] = low(typed[tl]);
  typedLow[tl] = 0;

  Best best(max + 1 > Best::N ? Best::N : max + 1);   // one more: the typed word itself may drop out
  bool isWord = false; Word same = "";                // `same`: these letters, with an apostrophe in between
  each(key[0], [&](const char* w, uint8_t rank) {
    const char* p = w; int k = 0;
    for (; k < n && *p; p++) { if (*p == '\'') continue; if (*p != key[k]) return; k++; }
    if (k < n || ((int)tl > n && strncmp(w, typedLow, tl) != 0)) return;   // an apostrophe that is typed counts
    if (!*p) { if (strcmp(w, typedLow) == 0) isWord = true; else strcpy(same, w); }
    best.add(w, (uint16_t)(rank + 1));
  });
  // the typed letters are no word but would be with an apostrophe (or with its capital, below): that one leads
  if (*same && !isWord) {
    Best again(best.max);
    again.add(same, 0);
    for (int i = 0; i < best.n; i++) if (strcmp(best.w[i], same) != 0) again.add(best.w[i], best.at[i]);
    best = again;
  }
  int c = 0;
  for (int pass = 0; pass < 2; pass++)   // the typed word in its right capitals ("monday") goes first
    for (int i = 0; i < best.n && c < max; i++) {
      Word w; strcpy(w, best.w[i]);
      bool self = strcmp(w, typedLow) == 0;
      if (self != (pass == 0)) continue;
      spelling(w);
      bool named = hasUpper(w);
      if (letters > 1 && capitals == letters) {
        if (!named || strncmp(w, typed, strlen(typed)) != 0) for (char* q = w; *q; q++) *q = up(*q);
      } else if (upper(typed[0]) && !named) w[0] = up(w[0]);
      if (strcmp(w, typed) == 0) continue;
      strcpy(out[c++], w);
    }
  return c;
}

bool nextLetters(const char* typed, float p[26]) {
  char key[WORD_MAX]; int n = 0;
  for (; *typed; typed++) {
    if (*typed == '\'') continue;
    if (n >= WORD_MAX - 1 || !digitOf(*typed)) return false;
    key[n++] = low(*typed);
  }
  float sum = 0;
  for (int i = 0; i < 26; i++) p[i] = 0;
  auto count = [&](const char* w, uint8_t rank) {
    int k = 0;
    for (; k < n && *w; w++) { if (*w == '\'') continue; if (low(*w) != key[k]) return; k++; }
    while (*w == '\'') w++;
    if (k < n || !*w) return;
    float often = 1.0f / (rank + 1);
    p[low(*w) - 'a'] += often; sum += often;
  };
  if (n) each(key[0], count); else for (char c = 'a'; c <= 'z'; c++) each(c, count);
  if (sum <= 0) return false;
  for (int i = 0; i < 26; i++) p[i] /= sum;
  return true;
}

int fromDigits(const char* digits, Word* out, int max, int* exact) {
  int n = (int)strlen(digits);
  Best best(max);
  if (n > 0 && n < WORD_MAX)
    for (const char* l = lettersOf(digits[0]); *l; l++)
      each(*l, [&](const char* w, uint8_t rank) {
        const char* p = w; int k = 0;
        for (; k < n && *p; p++) { if (*p == '\'') continue; if (DIGIT[*p - 'a'] != digits[k]) return; k++; }
        if (k < n) return;
        best.add(w, (uint16_t)(rank + (*p ? 256 : 0)));
      });
  int ex = 0;
  for (int i = 0; i < best.n; i++) { strcpy(out[i], best.w[i]); spelling(out[i]); if (best.at[i] < 256) ex++; }
  if (exact) *exact = ex;
  return best.n;
}

void Keypad::clear() { _n = _count = _exact = _pick = 0; _digits[0] = _letters[0] = 0; }

void Keypad::search() {
  _pick = 0;
  _count = _n ? fromDigits(_digits, _words, SHOWN, &_exact) : 0;
  if (_count) {   // the letters that fit so far, without apostrophes: the first _n of the best word
    const char* p = _words[0]; int k = 0;
    for (; *p && k < _n; p++) if (*p != '\'') _letters[k++] = low(*p);
    _letters[k] = 0;
  }
}

bool Keypad::press(char d) {
  if (_n >= 15 || !*lettersOf(d)) return false;
  _digits[_n++] = d; _digits[_n] = 0;
  _letters[_n - 1] = lettersOf(d)[0]; _letters[_n] = 0;
  search();
  return true;
}

bool Keypad::back() {
  if (!_n) return false;
  _digits[--_n] = 0; _letters[_n] = 0;
  search();
  return true;
}

void Keypad::next() { if (_count) _pick = (_pick + 1) % _count; }

void Keypad::caps(Word w) const {
  if (_case == ALL) for (char* p = w; *p; p++) *p = up(*p);
  else if (_case == FIRST && !hasUpper(w)) w[0] = up(w[0]);
}

const char* Keypad::found(int i) {
  if (i < 0 || i >= _count) return "";
  strcpy(_text, _words[i]); caps(_text);
  return _text;
}

const char* Keypad::text() {
  if (_n && _count && (_pick > 0 || _exact > 0)) return found(_pick);
  strcpy(_text, _letters);   // no word of this length: as many letters as keys pressed
  caps(_text);
  return _text;
}

}  // namespace MSPredict
