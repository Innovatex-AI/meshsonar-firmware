// Link this radio to a MeshSonar account (owner claim).
// PLACEHOLDER created for parallel work: the owning branch replaces this whole file.
#include "MSUIPriv.h"

namespace MSUI {

static void link_back(lv_event_t* e) { (void)e; showPage(P_SONAR); }
void build_link() {
  lv_obj_t* p = pages[P_LINK] = make_page(true);
  header(p, "MeshSonar account", link_back, nullptr, nullptr, nullptr);
}
void refresh_link(bool lists) { (void)lists; }

}  // namespace MSUI
