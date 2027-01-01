// MeshSonar Firmware (GPL-3.0). T-Deck: the radio notices that it moved into another MeshSonar region (MSRegionWatch), says so, and
// loads that region's repeaters, coverage and map pack. Runs with the screen off too. It never changes the radio's own settings.
#ifdef MS_TDECK_UI
#include "MSUIPriv.h"
#include "MSKit.h"
#include "MSRegionWatch.h"
#include "MSRegions.h"
#include "MSMapNet.h"
#include "MSMapDl.h"
#include "MSNetStats.h"
#include "MSWifi.h"
#include "MSBuzzer.h"

namespace MSUI {
static MSRegionWatch rw; static bool rw_fetch = false;

// "Columbus" for "cmh": from the map list or MeshSonar's answer, else the code in capitals
void region_name(const char* slug, char* out, int n) {
  out[0] = 0;
  if (!slug || !slug[0]) return;
  for (int i = 0; i < MSMapDl::count(); i++) { const MSMapDl::Region* r = MSMapDl::at(i); if (r && !strcasecmp(r->slug, slug)) { snprintf(out, n, "%s", r->name); return; } }
  const MSNetStats::Data& d = MSNetStats::data();
  if (d.name[0] && !strcasecmp(d.slug, slug)) { snprintf(out, n, "%s", d.name); return; }
  int i = 0; for (; slug[i] && i < n - 1; i++) out[i] = toupper((unsigned char)slug[i]); out[i] = 0;
}
void region_cross_loop(uint32_t now) {
  static uint32_t last = 0;
  if (now - last < 2000) return;
  last = now;
  double la, lo; bool gps = my_position(la, lo) && my_position_source() == POS_GPS;
  if (gps && !MSNetStats::manualRegion()[0]) {   // a region set by hand stays
    char code[4] = "", up[4] = ""; const char* now_r = MSMapNet::region();
    for (int i = 0; i < 3 && now_r[i]; i++) up[i] = toupper((unsigned char)now_r[i]);
    if (strcmp(up, rw.cur) && up[0]) rw.set(up);
    if (!MSRegions::lookup(la, lo, code)) code[0] = 0;
    bool first = !rw.cur[0];
    if (rw.feed(code, la, lo, now) || (first && rw.cur[0])) {
      char slug[4]; for (int i = 0; i < 4; i++) slug[i] = tolower((unsigned char)rw.cur[i]);
      MSMapNet::setRegion(slug); MSNetStats::forgetRegion(); rw_fetch = true;
      if (!first) {
        char nm[48], t[72]; region_name(slug, nm, sizeof(nm)); snprintf(t, sizeof(t), "Now in %s", nm);
        toast(t, MSWifi::connected() ? "Loading its repeaters and coverage" : "Its repeaters load when Wi-Fi is there", -1);
        if (!notify_quiet_now()) MSBuzzer::tone(1760, 90, 2);
      }
    }
  }
  if (rw_fetch && gps && MSWifi::connected() && !MSMapNet::overlayBusy() && MSMapNet::fetchOverlays(la, lo)) rw_fetch = false;
}
}
#endif
