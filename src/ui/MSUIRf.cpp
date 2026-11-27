// Spectrum scan and signal probe.
// PLACEHOLDER created for parallel work: the owning branch replaces this whole file.
#include "MSUIPriv.h"

namespace MSUI {

static void spectrum_back(lv_event_t* e) { (void)e; showPage(P_TOOLS); }
void build_spectrum() {
  lv_obj_t* p = pages[P_SPECTRUM] = make_page(true);
  header(p, "Spectrum scan", spectrum_back, nullptr, nullptr, nullptr);
}
void refresh_spectrum(bool lists) { (void)lists; }

static void probe_back(lv_event_t* e) { (void)e; showPage(P_TOOLS); }
void build_probe() {
  lv_obj_t* p = pages[P_PROBE] = make_page(true);
  header(p, "Signal probe", probe_back, nullptr, nullptr, nullptr);
}
void refresh_probe(bool lists) { (void)lists; }

}  // namespace MSUI
