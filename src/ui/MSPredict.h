#pragma once
// Word suggestions for the screen keyboard, and the word search of the T9 keypad. No screen code: tested on the host
// (test/test_predict). The 5,000 words are in flash (MSWordsData.h, made by tools/words_gen.py); a search walks the words
// of the first letter and takes well under a millisecond, with nothing kept in memory.
#include <stddef.h>
#include <stdint.h>

namespace MSPredict {

static const int WORD_MAX = 17;   // longest word 15 letters, and the end mark
typedef char Word[WORD_MAX];

// Words that begin with `typed`, the most common first. An apostrophe need not be typed ("dont" finds "don't").
// They follow the capitals of `typed` ("Rep" gives "Repeater", "REP" gives "REPEATER"). What is typed is not repeated.
int complete(const char* typed, Word* out, int max);

// Words for a row of keypad digits ("43556"): first those that are exactly that long, then longer ones, the most common first.
// `exact` gets how many are exactly that long.
int fromDigits(const char* digits, Word* out, int max, int* exact);

// How likely each letter (p[0] = a) comes after `typed`, by the words that begin with it; they add up to 1. false: no word
// goes on from here (a name, an abbreviation), p is not set.
bool nextLetters(const char* typed, float p[26]);

// The keypad digit of a letter ('a' gives '2'), 0 for anything else
char digitOf(char letter);
// The letters of a digit ("abc" for '2'), "" for 0 and 1
const char* lettersOf(char digit);

// One word being typed on the keypad: the digits so far and which of the found words is chosen.
class Keypad {
 public:
  static const int SHOWN = 5;          // words offered at a time
  enum Case : uint8_t { LOWER, FIRST, ALL };

  void clear();
  bool active() const { return _n > 0; }
  bool press(char digit);              // '2' to '9'; false: the word is as long as it can be
  bool back();                         // take the last digit off; false: there was none
  void next();                         // the next of the found words
  void choose(int i) { if (i >= 0 && i < _count) _pick = i; }
  void setCase(Case c) { _case = c; }
  const char* text();                  // what stands in the message now
  int count() const { return _count; }
  int picked() const { return _pick; }
  const char* found(int i);            // found word i, with the capitals asked for

 private:
  void search();
  void caps(Word w) const;
  char _digits[WORD_MAX] = "";
  char _letters[WORD_MAX] = "";        // shown while no word fits: the letters that did fit, then the first of each key
  int _n = 0, _count = 0, _exact = 0, _pick = 0;
  Case _case = LOWER;
  Word _words[SHOWN], _text;
};

}  // namespace MSPredict
