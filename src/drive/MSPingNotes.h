// MeshSonar notes in wardriving pings (2.2.0), the same rules and the same 20 notes as the phone app
// (meshsonar lib/radio/ping_notes.dart, Andy approved the notes on Dec 7 2026). Pure logic, no Arduino: the native tests
// (test/test_ping_notes) run it with a fake clock.
//
//  * the first ping of a drive carries a start note, the last one an end note (drives of 10 minutes or more);
//  * during a drive, one note every 12 to 18 minutes (random, so it never reads like a timer);
//  * a due note waits for a ping that a repeater heard, so it actually gets out; after 10 minutes of nothing heard that
//    window passes;
//  * no note repeats within a drive, and the order is shuffled per drive;
//  * the city and the link come from the radio's MeshSonar region ("Columbus", cmh.meshsonar.com). An unknown region, or a
//    name that is not a plain place name, uses only the notes without a city and the link meshsonar.com.
//
// The ping text stays "MS:" + tag at the start; a note adds one space and the line, so echo matching (the whole text),
// the drive upload (by tag) and observers are unchanged.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <ctype.h>

namespace MSPingNotes {

enum Kind : uint8_t { START = 0, MID = 1, END = 2 };
struct Note { Kind kind; const char* t; };

static const int COUNT = 20;
static const Note CATALOGUE[COUNT] = {
  { START, "Mapping the {city} mesh with MeshSonar. See the map: {url}" },
  { START, "Out mapping {city} coverage. Live map: {url}" },
  { START, "Coverage drive starting. Who hears this? {url}" },
  { END, "Drive done. Your repeaters are on the {city} map: {url}" },
  { END, "Thanks, {city} repeaters! See what you covered: {url}" },
  { END, "Coverage drive wrapped. Results soon at {url}" },
  { MID, "Try MeshSonar: drive and map your mesh. Free, iPhone and Android. {url}" },
  { MID, "Where does your repeater reach? MeshSonar maps it: {url}" },
  { MID, "MeshSonar needs observers in {city}. Run one: {url}" },
  { MID, "Repeater on a hill? Plan links with MeshSonar: {url}" },
  { MID, "Map your mesh while you drive. MeshSonar is free: {url}" },
  { MID, "{city} coverage map, built by drivers like you: {url}" },
  { MID, "Help fill in the {city} map: drive with MeshSonar. {url}" },
  { MID, "Is your node heard? Check the {city} mesh map: {url}" },
  { MID, "Propagation for {city} right now: {url}/propagation" },
  { MID, "Turn a spare radio into an observer. How: {url}" },
  { MID, "MeshSonar: chats, contacts and coverage for MeshCore. {url}" },
  { MID, "New to MeshCore in {city}? Start here: {url}" },
  { MID, "Every ping is a data point. Add yours: {url}" },
  { MID, "Planning a repeater? Use real drive data: {url}" },
};

static const uint32_t MIN_GAP_MS = 12UL * 60 * 1000, MAX_GAP_MS = 18UL * 60 * 1000;
static const uint32_t MIN_DRIVE_FOR_END_MS = 10UL * 60 * 1000;
static const uint32_t MAX_HOLD_MS = 10UL * 60 * 1000;
static const size_t MAX_CITY = 22;
static const size_t LINE_MAX = 96;   // the longest note with a 22-letter city and a long region host fits

inline bool needsCity(const char* t) { return strstr(t, "{city}") != nullptr; }

// The city word from a MeshSonar region name ("Columbus, OH" -> "Columbus", "Connecticut Statewide" -> "Connecticut"):
// letters, spaces and . ' - & / only (UTF-8 letters pass), at most 22 characters, and not all capitals. false = no city.
inline bool cityOf(const char* name, char* out, size_t n) {
  if (!name || !n) return false;
  out[0] = 0;
  char c[64]; size_t k = 0;
  for (const char* p = name; *p && *p != ',' && k < sizeof(c) - 1; p++) c[k++] = *p;
  while (k && c[k - 1] == ' ') k--;
  c[k] = 0;
  const char* sw = " Statewide"; size_t sl = strlen(sw);
  if (k > sl && strcmp(c + k - sl, sw) == 0) { k -= sl; c[k] = 0; while (k && c[k - 1] == ' ') c[--k] = 0; }
  const char* s = c; while (*s == ' ') s++;
  size_t len = strlen(s);
  if (len < 2 || len > MAX_CITY) return false;
  bool lower = false;
  for (size_t i = 0; i < len; i++) {
    unsigned char ch = (unsigned char)s[i];
    if (ch >= 0x80) { lower = true; continue; }   // a letter of another script (Almería, Düsseldorf)
    if (isalpha(ch)) { if (islower(ch)) lower = true; continue; }
    if (i > 0 && (ch == ' ' || ch == '.' || ch == '\'' || ch == '-' || ch == '&' || ch == '/')) continue;
    return false;
  }
  unsigned char last = (unsigned char)s[len - 1];
  if (!(isalpha(last) || last == '.' || last >= 0x80) || !lower) return false;
  if (len + 1 > n) return false;
  memcpy(out, s, len + 1);
  return true;
}

// The note with {city} and {url} filled in; false when it does not fit.
inline bool render(const char* t, const char* city, const char* url, char* out, size_t n) {
  size_t o = 0;
  for (const char* p = t; *p; ) {
    const char* rep = nullptr; size_t skip = 0;
    if (strncmp(p, "{city}", 6) == 0) { rep = city ? city : ""; skip = 6; }
    else if (strncmp(p, "{url}", 5) == 0) { rep = url; skip = 5; }
    if (rep) {
      size_t l = strlen(rep);
      if (o + l >= n) return false;
      memcpy(out + o, rep, l); o += l; p += skip;
    } else {
      if (o + 1 >= n) return false;
      out[o++] = *p++;
    }
  }
  out[o] = 0;
  return true;
}

// One per drive: begin() at the drive's start.
struct Planner {
  uint32_t started = 0, last_note = 0, gap = MIN_GAP_MS;
  bool has_last = false, start_sent = false, last_heard = false;
  uint32_t pings = 0, used = 0;   // used: one bit per catalogue entry
  uint8_t order[COUNT];
  int pending = -1;
  uint32_t (*rnd)() = nullptr;

  uint32_t nextGap() { return MIN_GAP_MS + (rnd ? rnd() % (MAX_GAP_MS - MIN_GAP_MS + 1000) / 1000 * 1000 : 0); }

  void begin(uint32_t now, uint32_t (*random32)()) {
    rnd = random32; started = now; has_last = false; start_sent = false; last_heard = false; pings = 0; used = 0;
    pending = -1;
    for (int i = 0; i < COUNT; i++) order[i] = (uint8_t)i;
    for (int i = COUNT - 1; i > 0; i--) { int j = rnd ? (int)(rnd() % (uint32_t)(i + 1)) : i; uint8_t t = order[i]; order[i] = order[j]; order[j] = t; }
    gap = nextGap();
  }

  // the line for the ping about to go out (true) or a plain ping (false); then sent() once the ping is on the air
  bool next(uint32_t now, bool enabled, const char* city, const char* url, char* out, size_t n) {
    pending = -1;
    if (!enabled) return false;
    if (!start_sent && pings == 0 && pick(START, city, url, out, n)) return true;
    uint32_t last = has_last ? last_note : started;
    uint32_t since = now - last;
    if (since < gap) return false;
    if (since > gap + MAX_HOLD_MS) { last_note = now; has_last = true; gap = nextGap(); return false; }   // nothing heard for long: this window passes
    if (pings > 0 && !last_heard) return false;   // due: wait for a ping a repeater heard
    return pick(MID, city, url, out, n);
  }

  void sent(uint32_t now) {
    if (pending < 0) return;
    used |= 1UL << pending;
    Kind k = CATALOGUE[pending].kind;
    if (k == START) start_sent = true;
    if (k != END) { last_note = now; has_last = true; gap = nextGap(); }
    pending = -1;
  }

  void result(int heard_by) { pings++; last_heard = heard_by > 0; }

  // the end note for the drive's last ping (drives of 10 minutes or more)
  bool end(uint32_t now, bool enabled, const char* city, const char* url, char* out, size_t n) {
    pending = -1;
    if (!enabled || now - started < MIN_DRIVE_FOR_END_MS) return false;
    return pick(END, city, url, out, n);
  }

  bool pick(Kind k, const char* city, const char* url, char* out, size_t n) {
    for (int i = 0; i < COUNT; i++) {
      int c = order[i];
      if (CATALOGUE[c].kind != k || (used & (1UL << c))) continue;
      if (needsCity(CATALOGUE[c].t) && (!city || !city[0])) continue;
      if (!render(CATALOGUE[c].t, city, url, out, n)) continue;
      pending = c;
      return true;
    }
    return false;
  }
};

}  // namespace MSPingNotes
