// MeshSonar Firmware (GPL-3.0). T-Deck: map packs on the card: list, download, switch.
#ifdef MS_TDECK_UI
#include "MSKit.h"
namespace MSUI {
void build_packs() { lv_obj_t* p = pages[P_PACKS] = make_page(false); (void)p; }
void refresh_packs() { }
}
#endif
