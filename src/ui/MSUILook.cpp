// MeshSonar Firmware (GPL-3.0). T-Deck: Settings > Look.
#ifdef MS_TDECK_UI
#include "MSKit.h"
namespace MSUI {
void build_look() { lv_obj_t* p = pages[P_LOOK] = make_page(false); (void)p; }
void refresh_look() { }
}
#endif
