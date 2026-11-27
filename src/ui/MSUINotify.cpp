// Notification settings: buzzer patterns, quiet hours.
// PLACEHOLDER created for parallel work: the owning branch replaces this whole file.
#include "MSUIPriv.h"

namespace MSUI {

static void notify_back(lv_event_t* e) { (void)e; showPage(P_SETTINGS); }
void build_notify() {
  lv_obj_t* p = pages[P_NOTIFY] = make_page(true);
  header(p, "Notifications", notify_back, nullptr, nullptr, nullptr);
}
void refresh_notify(bool lists) { (void)lists; }

}  // namespace MSUI
