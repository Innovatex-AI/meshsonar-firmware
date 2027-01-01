// MeshSonar Firmware (GPL-3.0). T-Deck: the Analyze tab.
#ifdef MS_TDECK_UI
#include "MSKit.h"
namespace MSUI {
void build_analyze() { lv_obj_t* p = pages[P_ANALYZE] = make_page(false); (void)p; }
void refresh_analyze() { }
void analyze_release() { }
}
#endif
