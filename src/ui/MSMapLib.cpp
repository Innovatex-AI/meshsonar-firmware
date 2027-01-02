// MeshSonar Firmware (GPL-3.0). T-Deck: map packs on the card, see MSMapLib.h.
#ifdef MS_TDECK_UI
#include "MSMapLib.h"
#include "MSMapIndex.h"
#include "MSMapDl.h"
#include "MSMapCat.h"
#include "MSSd.h"
#include <Arduino.h>
#include <FS.h>
#include <Preferences.h>
#include <esp_heap_caps.h>

namespace MSMapLib {
static const int MAX_P = 320;   // as many as the catalog can hold
static Pack* P = nullptr; static int np = 0; static uint32_t ver = 1;
static bool want_scan = true, in_scan = false, was_card = false; static File dir;
static bool loaded = false, autom = true; static char pick[40] = "";

static void load() {
  if (loaded) return;
  loaded = true;
  Preferences p; if (!p.begin("mspacks", true)) return;
  autom = p.getBool("auto", true); p.getString("file", pick, sizeof(pick)); p.end();
}
static void save() { Preferences p; if (!p.begin("mspacks", false)) return; p.putBool("auto", autom); p.putString("file", pick); p.end(); }

bool scanning() { return in_scan || want_scan; }
void rescan() { want_scan = true; }
int count() { return np; }
const Pack* pack(int i) { return i >= 0 && i < np ? &P[i] : nullptr; }
int bySlug(const char* s) { for (int i = 0; i < count(); i++) if (!strcmp(pack(i)->slug, s)) return i; return -1; }
uint32_t version() { return ver; }
bool automatic() { load(); return autom; }
void setAutomatic() { load(); autom = true; save(); ver++; }
void choose(const char* f) { load(); autom = false; strlcpy(pick, f, sizeof(pick)); save(); ver++; }
const char* chosen() { load(); return pick; }
void path(int i, char* o, int n) { const Pack* p = pack(i); snprintf(o, n, "%s/%s", MSMapDl::DIR, p ? p->file : ""); }

static void boxes() {   // the exact area from the catalog, else about 1 degree around the middle
  for (int i = 0; i < np; i++) {
    Pack& p = P[i]; p.w = p.lon - 1; p.e = p.lon + 1; p.s = p.lat - 1; p.n = p.lat + 1;
    for (int k = 0; k < MSMapDl::count(); k++) { const MSMapDl::Region* r = MSMapDl::at(k); if (r && !strcmp(r->slug, p.slug)) { p.w = r->w; p.e = r->e; p.s = r->s; p.n = r->n; strlcpy(p.name, r->name, sizeof(p.name)); break; } }
  }
}
static bool read_pack(File& f, Pack& p) {
  const char* nm = strrchr(f.name(), '/'); nm = nm ? nm + 1 : f.name();
  size_t l = strlen(nm); uint8_t h[256]; MSMapIndex::Header hd;
  if (f.isDirectory() || l <= 5 || l >= sizeof(p.file) || strcmp(nm + l - 5, ".msmp") || nm[0] == '.' || f.read(h, 256) != 256 || !MSMapIndex::parseHeader(h, f.size(), hd)) return false;
  memset(&p, 0, sizeof(p)); strcpy(p.file, nm); MSMapCat::slugOf(nm, p.slug, sizeof(p.slug)); strlcpy(p.name, hd.name, sizeof(p.name));
  p.bytes = f.size(); p.lat = hd.lat; p.lon = hd.lon; return true;
}
static void arrived(const char* file) {   // one new file: the others are known already
  Pack n; char q[72]; snprintf(q, sizeof(q), "%s/%s", MSMapDl::DIR, file);
  MSSd::lock(); File f = MSSd::fs()->open(q, FILE_READ); bool ok = f && read_pack(f, n); if (f) f.close(); MSSd::unlock();
  if (!ok) { want_scan = true; return; }
  int i = bySlug(n.slug); if (i < 0) { if (np >= MAX_P) return; i = np++; }
  P[i] = n; boxes(); ver++;
}
void loop(uint32_t now) {
  static uint32_t last = 0; static int cat = -1;
  if (now - last < 60) return;
  last = now;
  bool card = MSSd::mounted();
  if (card != was_card) { was_card = card; if (card) want_scan = true; else { np = 0; in_scan = false; ver++; } }
  if (!card) { want_scan = false; return; }
  if (MSMapDl::takeCardChanged()) { if (P && !in_scan && !want_scan) arrived(MSMapDl::lastCardFile()); else want_scan = true; }
  if (!in_scan && cat != MSMapDl::count()) { cat = MSMapDl::count(); boxes(); ver++; }
  if (!in_scan && !want_scan) return;
  if (!P) { P = (Pack*)heap_caps_calloc(MAX_P, sizeof(Pack), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); if (!P) return; }
  MSSd::lock();
  if (!in_scan) {
    want_scan = false; np = 0;
    if (dir) dir.close();
    if (MSSd::fs()->exists(MSMapDl::DIR)) dir = MSSd::fs()->open(MSMapDl::DIR);
    in_scan = (bool)dir;
    if (!in_scan) ver++;
  } else {
    for (uint32_t t0 = millis(); millis() - t0 < 25; ) {
      File f = dir.openNextFile();
      if (!f || np >= MAX_P) { if (f) f.close(); dir.close(); in_scan = false; boxes(); ver++; break; }
      if (read_pack(f, P[np])) np++;
      f.close();
    }
  }
  MSSd::unlock();
}
bool remove(int i) {
  if (!pack(i) || !MSSd::mounted()) return false;
  char p[72]; path(i, p, sizeof(p));
  MSSd::lock(); bool ok = MSSd::fs()->remove(p); MSSd::unlock();
  if (ok && !strcmp(pick, P[i].file)) setAutomatic();
  want_scan = true; ver++;
  return ok;
}
int want(bool have, double la, double lo, const char* region, const char* open, bool built, double bla, double blo) {
  load();
  if (!autom) { for (int i = 0; i < count(); i++) if (!strcmp(pack(i)->file, pick)) return i; if (!pick[0] && built) return BUILT_IN; }
  int cur = -1, best = -1; double bd = 1e9;
  for (int i = 0; i < count(); i++) if (!strcmp(pack(i)->file, open)) cur = i;
  if (!have) return cur >= 0 ? cur : built ? BUILT_IN : count() ? 0 : BUILT_IN;
  auto covers = [&](int i) { const Pack* p = pack(i); return MSMapCat::inBox(p->w, p->s, p->e, p->n, la, lo); };
  int r = region && region[0] ? bySlug(region) : -1;
  if (r >= 0 && covers(r)) return r;
  if (cur >= 0 && covers(cur)) return cur;
  for (int i = 0; i < count(); i++) { double d = MSMapCat::km(la, lo, pack(i)->lat, pack(i)->lon); if (covers(i) && d < bd) { bd = d; best = i; } }
  if (best >= 0) return best;
  double b = built ? MSMapCat::km(la, lo, bla, blo) : 1e9; if (b < 120) return BUILT_IN;
  for (int i = 0; i < count(); i++) { double d = MSMapCat::km(la, lo, pack(i)->lat, pack(i)->lon); if (d < b) { b = d; best = i; } }
  return best;
}
}  // namespace MSMapLib
#endif
