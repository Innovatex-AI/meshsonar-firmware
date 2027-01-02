#pragma once
#include <stdint.h>

class UITask;
struct MSMessage;
class MSDisplay;
class MSTouch;
class MSImu;

namespace MSUI {
  enum Event { EV_MESSAGE, EV_NODES };
  enum Page { P_HOME, P_CHATS, P_THREAD, P_NODES, P_MAP, P_MORE, P_INFO, P_WIFI, P_SONAR, P_NEWCHAT, P_CONTACT, P_TOOLS, P_RFMON, P_RADIO, P_DISCOVER, P_SETTINGS, P_GPS, P_SENSORS, P_NOTIFY, P_UPDATE, P_LINK, P_RFTOOLS, P_CMD,
#ifdef MS_TDECK_UI
    P_DRIVE, P_ANALYZE, P_PACKS, P_TOOL2, P_LOOK, P_KEYS, P_PEOPLE,
#endif
    P_COUNT };

  void begin(UITask* task, MSDisplay* display);
  void sos_loop();   // MSUISos.cpp: repeats a running SOS every 2 min
  void loop();
  void onEvent(Event e);
  void onIncoming(const MSMessage* m);   // new message: banner, wake the screen
  bool clockTrusted();                   // set by GPS, internet, the phone or by hand (not restored or guessed)
  void clockSetByApp();                  // a phone app set the time and the radio took it
  void textSent();                      // a text of ours went to the radio: its answer goes before drawing and flash writes
  void sendWait(int mode);              // console: 0 to 3, -1 = show (MSUI.cpp)
  void textAnswered();                  // its answer is here
  void onDelivery(bool delivered);       // a DM of ours was delivered (ACK) or finally failed: sound / flash
  bool keyInput(uint8_t key);            // hardware keyboard key (CardKB codes); true when used

  // debug console hooks
  void injectTap(int x, int y, uint32_t hold_ms);   // x,y in the current (rotated) UI frame
  void injectDrag(int x1, int y1, int x2, int y2, uint32_t ms);
  void showPage(Page p);
  bool pageByName(const char* name);
  MSTouch* touch();
#ifdef MS_TOUCH_SHARES_LCD_RESET
  void taptest_open();                // V4-R8: crosses to press, then how far off each press landed (MSTapTest.h)
  void taptest_fix(const char* arg);
  void taptest_ram();
  void reach_console(const char* arg);
  void touchWake(int on);
#endif
  MSDisplay* display();
  MSImu* imu();
  void screenshot();          // writes the current frame to Serial
  void setTouchLog(bool on);
  void setImuLog(bool on);
  void setTouchStream(bool on);
  void setRotation(int quarter_turns, bool lock);   // 0..3 = 0/90/180/270 degrees; lock stops auto-rotate
  void setAutoRotate();
  void setRotationMap(const uint8_t map[4]);
  int  rotation();
  bool rotationLocked();
  bool consoleExtra(const char* cmd, const char* arg);   // Home and chat console commands; false = not one of them
  bool mapConsole(const char* cmd, const char* arg);   // map test commands (MSUIMap.cpp); false = not a map command
}
