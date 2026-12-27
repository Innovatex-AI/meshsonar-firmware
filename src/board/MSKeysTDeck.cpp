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

static void keyboard(uint32_t now) {
  if (!kb && now < probe_at) return;
  // one byte per read, 0 = nothing pressed. It holds a single key, so it is read on every pass
  if (Wire.requestFrom((int)ADDR, 1) != 1) { if (++fails >= 8) { kb = false; fails = 0; probe_at = now + 1000; } return; }
  uint8_t c = Wire.read();
  kb = true; fails = 0;
  if (c == 0 || c == 0xFF) return;
  nkeys++; last = c;
  if (c == 0x0D || c == 0x08 || (c >= 0x20 && c < 0x7F)) put(c);   // Shift with a symbol gives junk: only what can be typed passes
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
}
#endif
