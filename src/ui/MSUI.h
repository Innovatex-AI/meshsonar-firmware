#pragma once
#include <stdint.h>

class UITask;
class MSDisplay;
class MSTouch;

namespace MSUI {
  enum Event { EV_MESSAGE, EV_NODES };
  enum Page { P_HOME, P_CHATS, P_THREAD, P_NODES, P_MAP, P_MORE, P_INFO, P_COUNT };

  void begin(UITask* task, MSDisplay* display);
  void loop();
  void onEvent(Event e);

  // debug console hooks
  void injectTap(int x, int y, uint32_t hold_ms);
  void showPage(Page p);
  bool pageByName(const char* name);
  MSTouch* touch();
  void screenshot();          // writes the current frame to Serial
  void setTouchLog(bool on);
}
