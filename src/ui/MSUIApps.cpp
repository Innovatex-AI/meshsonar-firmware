// Lua app host: app list and the running app.
// PLACEHOLDER created for parallel work: the owning branch replaces this whole file.
#include "MSUIPriv.h"

namespace MSUI {

static void apps_back(lv_event_t* e) { (void)e; showPage(P_TOOLS); }
void build_apps() {
  lv_obj_t* p = pages[P_APPS] = make_page(true);
  header(p, "Apps", apps_back, nullptr, nullptr, nullptr);
}
void refresh_apps(bool lists) { (void)lists; }

static void app_back(lv_event_t* e) { (void)e; showPage(P_APPS); }
void build_app() {
  lv_obj_t* p = pages[P_APP] = make_page(true);
  header(p, "App", app_back, nullptr, nullptr, nullptr);
}
void refresh_app(bool lists) { (void)lists; }

}  // namespace MSUI
