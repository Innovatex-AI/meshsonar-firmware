#ifdef MS_BOARD_TDECK
#include "MSKeysTDeck.h"
#include "MSKeyboard.h"
#include "MSUI.h"
#include "MSUIHwCheck.h"
#include <Arduino.h>
#include <Preferences.h>
#include <Wire.h>

namespace MSKeysTDeck {

// ball: four Hall switches, one per direction; every edge counts
static const uint8_t PINS[4] = { PIN_BALL_LEFT, PIN_BALL_UP, PIN_BALL_DOWN, PIN_BALL_RIGHT };
static const uint8_t CODES[4] = { 0xB4, 0xB5, 0xB6, 0xB7 };
static const int EDGES_PER_STEP = 3;
static const uint32_t HOLD_MS = 600;
static volatile uint32_t edges[4];
static void IRAM_ATTR on_left() { edges[0]++; }
static void IRAM_ATTR on_up() { edges[1]++; }
static void IRAM_ATTR on_down() { edges[2]++; }
static void IRAM_ATTR on_right() { edges[3]++; }

static uint8_t q[32]; static volatile uint8_t qh = 0, qt = 0;
static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
static uint32_t steps[4], clicks = 0, nkeys = 0, probe_at = 0;
static uint8_t last = 0, fails = 0;
static bool kb = false, reversed = false;

static void put(uint8_t c) {
  portENTER_CRITICAL(&mux);
  uint8_t n = (qt + 1) % sizeof(q);
  if (n != qh) { q[qt] = c; qt = n; }
  portEXIT_CRITICAL(&mux);
}
bool next(uint8_t& c) {
  bool got = false;
  portENTER_CRITICAL(&mux);
  if (qh != qt) { c = q[qh]; qh = (qh + 1) % sizeof(q); got = true; }
  portEXIT_CRITICAL(&mux);
  return got;
}

void begin() {
  static bool on = false;
  if (on) return;
  on = true;
  Preferences p;
  if (p.begin("msui", true)) { reversed = p.getBool("ballrev", false); p.end(); }
  static void (*const ISR[4])() = { on_left, on_up, on_down, on_right };
  for (int i = 0; i < 4; i++) { pinMode(PINS[i], INPUT_PULLUP); attachInterrupt(digitalPinToInterrupt(PINS[i]), ISR[i], CHANGE); }
  pinMode(PIN_USER_BTN, INPUT_PULLUP);
}

static void ball(uint32_t now) {
  static uint32_t seen[4]; static int acc[4]; static uint32_t moved_at = 0;
  int d[4], best = -1;
  for (int i = 0; i < 4; i++) {
    uint32_t e = edges[i]; d[i] = (int)(e - seen[i]); seen[i] = e;
    if (d[i] > 0 && (best < 0 || d[i] > d[best])) best = i;
  }
  if (best < 0) { if (now - moved_at > 400) acc[0] = acc[1] = acc[2] = acc[3] = 0; return; }   // half a step left over is forgotten
  moved_at = now;
  for (int i = 0; i < 4; i++) if (i != best) acc[i] = 0;   // one direction at a time: a slanted roll moves along its main axis
  acc[best] += d[best];
  int n = acc[best] / EDGES_PER_STEP; acc[best] %= EDGES_PER_STEP;
  if (n > 4) n = 4;
  for (; n > 0; n--) { steps[best]++; put(CODES[reversed ? 3 - best : best]); }   // 3 - i is the opposite direction
}

static void click(uint32_t now) {
  static bool down = false, held = false; static uint32_t since = 0, change = 0;
  bool p = digitalRead(PIN_USER_BTN) == LOW;
  if (p != down) {
    if (now - change < 25) return;   // contact bounce
    change = now; down = p;
    if (p) { since = now; held = false; }
    else if (!held) { clicks++; put(KEY_OK); }
  } else if (down && !held && now - since > HOLD_MS) { held = true; put(KEY_MENU); }
}

// The keyboard is a small computer of its own. In key mode it gives one letter at a time and never tells about Alt (only Alt+C, as
// 0x0C). Since June 2025 it also has a raw mode: five bytes, one per column, a bit per key that is down. That is what Alt + letter,
// "several keys at once" and "held down" need. An older keyboard ignores the command and goes on giving letters, which look different.
enum { KM_ASK, KM_RAW, KM_KEY };
static uint8_t km = KM_ASK; static bool km_sure = false; static uint32_t km_at = 0;
static uint8_t was[5], n_down = 0; static uint32_t down_at = 0, space_at = 0;
struct Mod { bool down, latch, used; uint32_t at; };
static Mod sym, alt, shift;
static bool hints = false; static char rep = 0; static uint32_t rep_at = 0;
int keysDown() { return km == KM_RAW ? n_down : 0; }
uint32_t heldMs() { return km == KM_RAW && n_down ? millis() - down_at : 0; }
uint32_t spaceHeldMs() { return km == KM_RAW && space_at ? millis() - space_at : 0; }
bool rawKeys() { return km == KM_RAW && km_sure; }
const char* keyboardKind() { return !kb ? "no answer" : km == KM_RAW ? (km_sure ? "new, Alt works" : "press a key to check") : "older, Alt+C only"; }
static void command(uint8_t c, int v = -1) { Wire.beginTransmission(ADDR); Wire.write(c); if (v >= 0) Wire.write((uint8_t)v); Wire.endTransmission(); }
static volatile int light_want = -1;
void keyLight(uint8_t v) { light_want = v; }
void keyboardAsk() { km = KM_ASK; km_sure = false; }
static void mod(Mod& m, bool d, uint32_t now) {
  if (d && !m.down) { m.at = now; m.used = false; }
  if (!d && m.down && !m.used && now - m.at < 400) m.latch = !m.latch;   // a tap holds it for the next key
  m.down = d;
}
static const char BASE[5][8] = { "qw\1a\1 \1", "esdpxz\1", "rgt\1vcf", "uhy\1bnj", "oli\1$mk" };
static const char SYMS[5][8] = { "#1\1*\1\0010", "245@87\1", "3/(\1?96", "_:)\1!,;", "+\"-\1\1.'" };
static void key(char c) { nkeys++; last = c; put(c); }
static void raw(const uint8_t* f, uint32_t now) {
  auto on = [&](const uint8_t* v, int c, int r) { return (v[c] >> r & 1) != 0; };
  int n = 0; for (int c = 0; c < 5; c++) n += __builtin_popcount(f[c] & 0x7F);
  if (n && !n_down) down_at = now;
  n_down = n;
  bool sp = on(f, 0, 5); if (!sp) space_at = 0; else if (!space_at) space_at = now | 1;
  mod(sym, on(f, 0, 2), now); mod(shift, on(f, 1, 6) || on(f, 2, 3), now);
  bool alt_was = alt.down; mod(alt, on(f, 0, 4), now);
  if (alt.down && !alt.used && !hints && now - alt.at > 600 && n == 1) { hints = true; alt.used = true; put(0xDB); }
  if (alt_was && !alt.down) { if (hints) { hints = false; put(0xDC); } else if (!alt.used && now - alt.at < 400) put(0xDA); alt.latch = false; }
  for (int r = 0; r < 7; r++) for (int c = 0; c < 5; c++) {
    if (!on(f, c, r) || on(was, c, r)) continue;
    if ((c == 0 && (r == 2 || r == 4)) || (c == 1 && r == 6) || (c == 2 && r == 3)) continue;
    if (c == 3 && r == 3) { key(0x0D); sym.latch = shift.latch = false; continue; }
    if (c == 4 && r == 3) { if (alt.down) { alt.used = true; put(0x1B); } else { key(0x08); rep = 0x08; rep_at = now + 450; } sym.latch = shift.latch = false; continue; }
    if (alt.down) {
      alt.used = true; char b = BASE[c][r];
      if (b >= 'a' && b <= 'z' && b != 'b') { nkeys++; last = b; put(0xC0 + (b - 'a')); }   // Alt+B is the keyboard's own light
      continue;
    }
    char k = sym.down || sym.latch ? SYMS[c][r] : BASE[c][r];
    sym.used = true; shift.used = true;
    if (!sym.down && !sym.latch && (shift.down || shift.latch) && k >= 'a' && k <= 'z') k -= 32;
    sym.latch = shift.latch = false;
    if (k > 1) key(k);
  }
  if (rep) { if (!on(f, 4, 3)) rep = 0; else if ((int32_t)(now - rep_at) > 0) { put(rep); rep_at = now + 70; } }
  memcpy(was, f, 5);
}
static void keyboard(uint32_t now) {
  if (!kb && now < probe_at) return;
  if (light_want >= 0 && kb) { command(1, light_want); light_want = -1; }
  if (km != KM_KEY && (km == KM_ASK || now - km_at > 2000)) { command(3); km_at = now; if (km == KM_ASK) { km = KM_RAW; memset(was, 0, 5); } }   // said again: the keyboard may have started anew
  int want = km == KM_KEY ? 1 : 5;
  if (Wire.requestFrom((int)ADDR, want) != want) { if (++fails >= 8) { kb = false; fails = 0; probe_at = now + 1000; if (km != KM_KEY) km = KM_ASK; } return; }
  uint8_t f[5] = { 0 }; for (int i = 0; i < want; i++) f[i] = Wire.read();
  bool first = !kb; kb = true; fails = 0;
  if (first) return;
  if (km == KM_RAW) {
    bool rest = (f[1] | f[2] | f[3] | f[4]) != 0;
    if ((f[0] | f[1] | f[2] | f[3] | f[4]) & 0x80) { if (!km_sure) km = KM_KEY; }   // filled up with FF: one letter and nothing behind it
    else if (!km_sure && !rest && __builtin_popcount(f[0]) > 2) km = KM_KEY;        // a letter's code, not one key of the first column
    else { if (rest) km_sure = true; raw(f, now); return; }
    if (km != KM_KEY) return;
    command(4);
  }
  uint8_t c = f[0];
  if (c == 0 || c == 0xFF) return;
  nkeys++; last = c;
  if (c == 0x0D || c == 0x08 || c == 0x0C || (c >= 0x20 && c < 0x7F)) put(c);   // Shift with a symbol gives junk: only what can be typed passes
}

void sample(uint32_t now) { ball(now); click(now); keyboard(now); }

bool present() { return kb; }
uint8_t lastKey() { return last; }
uint32_t keyCount() { return nkeys; }
uint32_t ballSteps(int dir) { return dir >= 0 && dir < 4 ? steps[dir] : 0; }
uint32_t ballClicks() { return clicks; }
bool ballReversed() { return reversed; }
void setBallReversed(bool on) { reversed = on; Preferences p; if (p.begin("msui", false)) { p.putBool("ballrev", on); p.end(); } }

}  // namespace MSKeysTDeck

// the names the rest of the firmware uses for a keyboard (src/ui/MSKeyboard.h)
namespace MSKbd {
void poll(uint32_t) { uint8_t c; for (int i = 0; i < 16 && MSKeysTDeck::next(c); i++) MSUI::keyInput(c); }
bool present() { return MSKeysTDeck::present(); }
const char* busName() { return MSKeysTDeck::present() ? "built in" : "none"; }
uint32_t keyCount() { return MSKeysTDeck::keyCount(); }
uint8_t lastKey() { return MSKeysTDeck::lastKey(); }
void rescan() { }
}

void msHwRows(MSHwRow add) {
  char b[80];
  snprintf(b, sizeof(b), "left %u, up %u, down %u, right %u, clicks %u", (unsigned)MSKeysTDeck::ballSteps(0), (unsigned)MSKeysTDeck::ballSteps(1),
           (unsigned)MSKeysTDeck::ballSteps(2), (unsigned)MSKeysTDeck::ballSteps(3), (unsigned)MSKeysTDeck::ballClicks());
  add("Trackball", b);
  add("Keyboard", MSKeysTDeck::keyboardKind());
}
#endif
