#ifdef MS_DATA_GUARD
#include "MSGuard.h"
#include "MSGuardCore.h"
#include "MSSd.h"
#include <Arduino.h>
#include <Preferences.h>
#include <SPIFFS.h>
#include "MSFsNames.h"
#include <esp_heap_caps.h>
#include <esp_partition.h>
#include <target.h>

using namespace MSGuardCore;

#if MS_BOARD_M9
#define GUARD_OK "OK"      // the key's name on the radio
#else
#define GUARD_OK "Enter"
#endif

namespace MSGuard {

static const char ID_FILE[] = "/identity/_main.id";
static char rep[400] = "";
static void note(const char* fmt, ...) {
  char b[120]; va_list a; va_start(a, fmt); vsnprintf(b, sizeof(b), fmt, a); va_end(a);
  Serial.printf("GUARD %s\n", b);
  size_t n = strlen(rep);
  snprintf(rep + n, sizeof(rep) - n, "%s%s", n ? "\n" : "", b);
}
const char* report() { return rep; }

// ---- the guard's own screens: a title, lines, and one or two words to type (on the keyboard or over USB)
static void draw(const char* title, const char* const* lines, const char* typed) {
  display.startFrame();
  display.setTextSize(2);
  display.setColor(UIColor::primary_txt);
  display.drawTextCentered(160, 24, title);
  display.setTextSize(1);
  int y = 62;
  for (; *lines; lines++, y += 18) display.drawTextCentered(160, y, *lines);
  char t[24]; snprintf(t, sizeof(t), "> %s_", typed);
  display.setTextSize(2);
  display.drawTextCentered(160, 206, t);
  display.endFrame();
}
// returns the index of the word that was typed and confirmed with Enter; there is no time limit, switching off is a safe way out
static int ask(const char* title, const char* const* lines, const char* w0, const char* w1 = nullptr) {
  char typed[12] = ""; size_t n = 0;
  draw(title, lines, typed);
  uint32_t said = 0;
  for (;;) {
    if (!said || millis() - said > 10000) { said = millis() | 1; Serial.printf("GUARD waiting: %s. Type %s%s%s and " GUARD_OK "\n", title, w0, w1 ? " or " : "", w1 ? w1 : ""); }
    int c = Serial.available() ? Serial.read() : msGuardKey();
    if (c <= 0) { delay(15); continue; }
    if (c == '\n') c = 0x0D;
    if (c == 0x0D) {
      if (strcasecmp(typed, w0) == 0) return 0;
      if (w1 && strcasecmp(typed, w1) == 0) return 1;
      n = 0; typed[0] = 0;
    } else if (c == 0x08 || c == 0x7F) { if (n) typed[--n] = 0; }
    else if (isalpha(c) && n < sizeof(typed) - 1) { typed[n++] = toupper(c); typed[n] = 0; }
    else continue;
    draw(title, lines, typed);
  }
}
static void message(const char* text) {
  display.startFrame(); display.setTextSize(2); display.setColor(UIColor::primary_txt);
  display.drawTextCentered(160, 110, text); display.endFrame();
}

// ---- files
static size_t size_of(fs::FS& f, const char* path) {
  if (!f.exists(path)) return 0;
  File h = f.open(path); size_t n = h ? h.size() : 0; if (h) h.close();
  return n;
}
static uint8_t* load(fs::FS& f, const char* path, size_t& n) {   // whole file in PSRAM, free with heap_caps_free
  n = size_of(f, path);
  if (!n || n > 1024 * 1024) { n = 0; return nullptr; }
  uint8_t* p = (uint8_t*) heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  File h = p ? f.open(path) : File();
  bool ok = h && h.read(p, n) == n;
  if (h) h.close();
  if (!ok) { if (p) heap_caps_free(p); n = 0; return nullptr; }
  return p;
}
// writes next to the target, reads it back, and only then takes the target's name: a power cut leaves the old file
static bool store(const char* path, const uint8_t* p, size_t n) {
  char tmp[40]; snprintf(tmp, sizeof(tmp), "%s.new", path);
  File h = SPIFFS.open(tmp, "w", true);
  bool ok = h && h.write(p, n) == n;
  if (h) h.close();
  if (ok) {
    size_t m; uint8_t* back = load(SPIFFS, tmp, m);
    ok = back && m == n && memcmp(back, p, n) == 0;
    if (back) heap_caps_free(back);
  }
  if (ok) { if (SPIFFS.exists(path)) SPIFFS.remove(path); ok = SPIFFS.rename(tmp, path); }
  else SPIFFS.remove(tmp);
  return ok;
}
static bool read_id(fs::FS& f, const char* path, uint8_t id[ID_LEN]) {
  size_t n; uint8_t* p = load(f, path, n);
  bool ok = p && identityFrom(p, n, id);
  if (p) { memset(p, 0, n); heap_caps_free(p); }
  return ok;
}

// ---- steps
static bool partition_blank() {
  const esp_partition_t* p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS, nullptr);
  if (!p) return false;
  // all of it: some firmwares keep their own storage a little further in
  const size_t N = 4096;
  uint8_t* b = (uint8_t*) malloc(N);
  bool blank = b != nullptr;
  for (size_t at = 0; blank && at < p->size; at += N) blank = esp_partition_read(p, at, b, N) == ESP_OK && isBlank(b, N);
  free(b);
  return blank;
}

static void storage_step() {
  bool mounted = SPIFFS.begin(false);
  Storage s = storage(mounted, mounted ? false : partition_blank());
  if (s == STORE_OK) { note("Storage: read"); return; }
  if (s == STORE_STOP) {
    static const char* const L[] = { "MeshSonar can't read the data on this radio.", "Nothing was changed.", "",
                                     "To keep it, switch the radio off and put your", "backup back with the install page.", "",
                                     "To start fresh, type ERASE and press " GUARD_OK ".", nullptr };
    ask("Data from other firmware", L, "ERASE");
    note("Storage: erased by the owner");
  } else note("Storage: new, prepared");
  message("Preparing storage");
  if (!SPIFFS.begin(true)) note("Storage: can't be prepared");
}

void run() {
  storage_step();
  MSFsNames::begin();     // before the first look for a file
  Preferences pr;
  bool first = true;
  if (pr.begin("msguard", true)) { first = !pr.getBool("done", false); pr.end(); }

  // a power cut in the middle of a save leaves only the .tmp file (MSDataStore), or our own .new file
  if (!SPIFFS.exists("/contacts3") && SPIFFS.exists("/contacts3.tmp")) SPIFFS.rename("/contacts3.tmp", "/contacts3");
  if (!SPIFFS.exists("/channels2") && SPIFFS.exists("/channels2.tmp")) SPIFFS.rename("/channels2.tmp", "/channels2");
  if (!SPIFFS.exists("/contacts3") && SPIFFS.exists("/contacts3.new")) SPIFFS.rename("/contacts3.new", "/contacts3");
  if (!SPIFFS.exists("/channels2") && SPIFFS.exists("/channels2.new")) SPIFFS.rename("/channels2.new", "/channels2");

  size_t n_contacts = contactCount(size_of(SPIFFS, "/contacts3"));
  size_t n_channels = size_of(SPIFFS, "/channels2");
  bool prefs_json = SPIFFS.exists("/prefs.json"), new_prefs = SPIFFS.exists("/new_prefs");
  // files of a firmware that keeps its lists on the card when there is one
  bool other = SPIFFS.exists("/prefs/touch.kv") || SPIFFS.exists("/ui_chat_history_v1.bin");

  // identity. A file of the right length is left alone whatever it holds, as MeshCore would use it
  uint8_t id[ID_LEN], card_id[ID_LEN];
  bool in_flash = size_of(SPIFFS, ID_FILE) >= ID_LEN;
  fs::FS* card = (first || !in_flash) && MSSd::begin() ? MSSd::fs() : nullptr;
  static const char* const ROOTS[] = { "", "/meshcomod", "/inw" };
  const char* root = nullptr;
  char path[48];
  if (card) for (const char* r : ROOTS) {
    snprintf(path, sizeof(path), "%s/identity/_main.id", r);
    if (read_id(*card, path, card_id)) { root = r; break; }
  }
  bool in_radio = false;
  if (!in_flash) {
    in_radio = read_id(SPIFFS, "/mesh_id", id);
    if (!in_radio && pr.begin("mc_id", true)) {
      uint8_t b[ID_LEN + 16]; size_t n = pr.getBytesLength("main");
      if (n && n <= sizeof(b) && pr.getBytes("main", b, sizeof(b)) == n) in_radio = identityFrom(b, n, id);
      memset(b, 0, sizeof(b));
      pr.end();
    }
  }
  bool from_card = false;
  switch (identity(in_flash, in_radio, root != nullptr, n_contacts || n_channels || prefs_json || new_prefs)) {
    case ID_KEEP: note("Identity: kept"); break;
    case ID_RESTORE:
      if (store(ID_FILE, id, ID_LEN)) note("Identity: restored from a copy in the radio");
      else note("Identity: copy found, but it can't be saved");
      break;
    case ID_ASK_CARD: {
      static const char* const L[] = { "This radio has no key, but its memory card has", "one. If the card is from this radio, use it: your", "contacts will know you as before.", "",
                                       "Type USE to take the key from the card.", "Type NEW if the card is from another radio.", nullptr };
      if (ask("Key found on the card", L, "USE", "NEW") == 0) {
        from_card = store(ID_FILE, card_id, ID_LEN);
        note(from_card ? "Identity: taken from the card" : "Identity: the card's key can't be saved");
      } else { root = nullptr; note("Identity: new, chosen by the owner"); }
      break;
    }
    case ID_ASK_NEW: {
      static const char* const L[] = { "This radio has contacts or settings, but the key", "that makes it yours is missing.", "",
                                       "Switch it off to keep everything as it is, or", "type NEW and press " GUARD_OK " for a new key. Your", "contacts will see a new radio.", nullptr };
      ask("Key not found", L, "NEW");
      note("Identity: new, chosen by the owner");
      break;
    }
    case ID_NEW: note("Identity: new radio"); break;
  }

  // contacts and channels that were kept on the card
  bool ours = from_card || other;
  if (!ours && root && in_flash && read_id(SPIFFS, ID_FILE, id)) ours = memcmp(id, card_id, ID_LEN) == 0;
  if (card && first && ours) {
    static const struct { const char* file; size_t rec; const char* what; } F[] = { { "/contacts3", CONTACT_LEN, "Contacts" }, { "/channels2", 68, "Channels" } };
    for (const auto& f : F) {
      size_t have = size_of(SPIFFS, f.file) / f.rec;
      for (const char* r : ROOTS) {
        snprintf(path, sizeof(path), "%s%s", r, f.file);
        size_t on_card = size_of(*card, path) / f.rec;
        if (!takeFromCard(first, ours, have, on_card)) continue;
        size_t n, m; uint8_t* p = load(*card, path, n);
        bool ok = p != nullptr;
        if (ok && have) {   // the shorter list in the radio is kept as .old
          uint8_t* o = load(SPIFFS, f.file, m); char old[24]; snprintf(old, sizeof(old), "%s.old", f.file);
          ok = o && store(old, o, m); if (o) heap_caps_free(o);
        }
        ok = ok && store(f.file, p, n);
        if (p) heap_caps_free(p);
        note(ok ? "%s: %u from the card" : "%s: %u on the card, not copied", f.what, (unsigned)on_card);
        break;
      }
    }
  }

  // more contacts than this radio holds: MeshCore would load the first ones and its next save would drop the rest
  size_t n; n_contacts = contactCount(size_of(SPIFFS, "/contacts3"));
  if (n_contacts > MAX_CONTACTS) {
    char full[24] = "/contacts3.full";
    for (int i = 2; i < 100 && SPIFFS.exists(full); i++) snprintf(full, sizeof(full), "/contacts3.full%d", i);
    uint8_t* p = load(SPIFFS, "/contacts3", n);
    bool ok = p && store(full, p, n);
    if (ok) { size_t k = trimContacts(p, n_contacts, MAX_CONTACTS); ok = k && store("/contacts3", p, k * CONTACT_LEN); }
    if (p) heap_caps_free(p);
    if (ok) note("Contacts: %u of %u loaded, all kept in %s", (unsigned)MAX_CONTACTS, (unsigned)n_contacts, full + 1);
    else {
      static const char* const L[] = { "This radio holds more contacts than MeshSonar", "can load, and there is no room for a copy.", "",
                                       "Switch it off to keep them all, or type GO to", "keep the first 350.", nullptr };
      ask("Too many contacts", L, "GO");
      note("Contacts: first %u of %u, chosen by the owner", (unsigned)MAX_CONTACTS, (unsigned)n_contacts);
    }
  } else note("Contacts: %u", (unsigned)n_contacts);

  if (setOldPrefsAside(first, other, prefs_json, new_prefs)) {
    if (SPIFFS.exists("/prefs.json.old")) SPIFFS.remove("/prefs.json.old");
    if (SPIFFS.rename("/prefs.json", "/prefs.json.old")) note("Settings: the newer file is used");
  }
  memset(id, 0, sizeof(id)); memset(card_id, 0, sizeof(card_id));
  if (first && pr.begin("msguard", false)) { pr.putBool("done", true); pr.end(); }
}

}  // namespace MSGuard
#endif
