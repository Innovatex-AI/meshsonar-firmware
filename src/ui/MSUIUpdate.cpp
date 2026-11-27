// Firmware updates: check the MeshSonar feed, install over Wi-Fi.
// PLACEHOLDER created for parallel work: the owning branch replaces this whole file.
#include "MSUIPriv.h"

namespace MSUI {

static void update_back(lv_event_t* e) { (void)e; showPage(P_MORE); }
void build_update() {
  lv_obj_t* p = pages[P_UPDATE] = make_page(true);
  header(p, "Updates", update_back, nullptr, nullptr, nullptr);
}
void refresh_update(bool lists) { (void)lists; }

}  // namespace MSUI
