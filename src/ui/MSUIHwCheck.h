// Hardware check page (MSUIHwCheck.cpp), only in builds with MS_HW_CHECK.
#pragma once
typedef void (*MSHwRow)(const char* name, const char* value);
void msHwRows(MSHwRow add);      // each board: its own lines (trackball, radio chip version, switches...)

namespace MSUI {
  void hwcheck_open();
  void hwcheck_print();          // console "hwcheck"
  bool hwcheck_back();           // closes it when it is open
}
