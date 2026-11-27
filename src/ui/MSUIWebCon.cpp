// Web console status and approved browsers.
// PLACEHOLDER created for parallel work: the owning branch replaces this whole file.
#include "MSUIPriv.h"

namespace MSUI {

static void webcon_back(lv_event_t* e) { (void)e; showPage(P_MORE); }
void build_webcon() {
  lv_obj_t* p = pages[P_WEBCON] = make_page(true);
  header(p, "Web console", webcon_back, nullptr, nullptr, nullptr);
}
void refresh_webcon(bool lists) { (void)lists; }

}  // namespace MSUI
