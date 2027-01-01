// MeshSonar Firmware (GPL-3.0). T-Deck: heard people, block list, clean-up.
#ifdef MS_TDECK_UI
#include "MSKit.h"
namespace MSUI {
void build_people() { lv_obj_t* p = pages[P_PEOPLE] = make_page(false); (void)p; }
void refresh_people() { }
}
#endif
