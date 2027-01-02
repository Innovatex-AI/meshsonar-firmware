// MeshSonar Firmware (GPL-3.0). v2 Quick panel (Andy, 5 Dec 2026): tap the top status strip. Advert (zero hop),
// Advert (flood), brightness, screen off, Wi-Fi on/off, Bluetooth on/off, rotation lock. Drops from the top over a dim
// backdrop; a tap on the backdrop, the IO button or Esc closes it. Every control is at least 40 px tall.
#include "MSUIPriv.h"
#include "MSIcons.h"
#include "MSCmd.h"
#include "MSWifi.h"
#include "MSDrive.h"
#include "MSUplink.h"
#include "MSImu.h"

#ifdef MS_TDECK_UI
#define QK_GO C_ACCENT
#define QK_ADV C_SURF_HST   // one orange button: Start drive
#define QK_ADVT C_TEXT
#else
#define QK_GO C_GOOD
#define QK_ADV C_ACCENT
#define QK_ADVT C_ON_ACCENT
#endif
namespace MSUI {

static lv_obj_t *q_ov = nullptr, *q_bright_lbl = nullptr;
enum { QT_SCREEN, QT_WIFI, QT_BLE, QT_ROT, QT_COUNT };
#ifdef MS_BOARD_M9
static const int QT_SHOWN = QT_ROT;     // the keys fix which way up it is held
#else
static const int QT_SHOWN = QT_COUNT;
#endif
static lv_obj_t *q_tile[QT_COUNT], *q_state[QT_COUNT];

bool quick_is_open() { return q_ov != nullptr; }
void quick_close() { if (q_ov) { lv_obj_delete(q_ov); q_ov = nullptr; } }

static void q_refresh() {
  if (!q_ov) return;
  bool on[QT_COUNT] = { false, MSWifi::enabled(), T->bleOn(), rotationLocked() };
  char b[32];
  lbl_set(q_state[QT_SCREEN], "Screen off");
  if (MSWifi::connected()) snprintf(b, sizeof(b), "%s", MSWifi::ssid()); else snprintf(b, sizeof(b), "%s", MSWifi::enabled() ? "On" : "Off");
  lbl_set(q_state[QT_WIFI], b);
  lbl_set(q_state[QT_BLE], !T->bleOn() ? "Off" : T->appConnected() ? "Connected" : "On");
  bool imu_ok = imu() && imu()->isOk();
  lbl_set(q_state[QT_ROT], !imu_ok ? (rotation() & 1 ? "Portrait" : "Landscape") : rotationLocked() ? "Locked" : "Auto");
  for (int i = 0; i < QT_SHOWN; i++) {
    lv_obj_set_style_bg_color(q_tile[i], C(on[i] ? C_ACCENT_CT : C_SURF_HST), 0);
    lv_obj_set_style_text_color(lv_obj_get_child(q_tile[i], 0), C(on[i] ? C_ON_ACCENT_CT : C_TEXT), 0);
    lv_obj_set_style_text_color(lv_obj_get_child(q_tile[i], 1), C(on[i] ? C_ON_ACCENT_CT : C_TEXT), 0);
    lv_obj_set_style_text_color(q_state[i], C(on[i] ? C_ON_ACCENT_CT : C_MUTED), 0);
  }
  snprintf(b, sizeof(b), "%d %%", brightness_pct());
  lbl_set(q_bright_lbl, b);
}

static void q_advert(lv_event_t* e) {
  bool flood = lv_event_get_user_data(e) != nullptr;
  quick_close();
  MSCmd::advert(flood);
  toast(flood ? "Flood advert" : "Zero-hop advert", flood ? "Sent by flood across the mesh" : "Sent to nodes in direct range", -1);   // the app's words (2.1.0)
}

static void q_tile_cb(lv_event_t* e) {
  int id = (int)(intptr_t) lv_event_get_user_data(e);
  switch (id) {
    case QT_SCREEN: quick_close(); ui_sleep(); return;
    case QT_WIFI: MSWifi::setEnabled(!MSWifi::enabled()); if (MSWifi::enabled()) MSWifi::startScan(); break;
    case QT_BLE:
      if (T->bleOn() && T->appConnected()) {   // turning it off drops the phone: ask first
        askYesNo("Bluetooth off?", "The phone app is connected and will lose the radio.", "Turn off", "Keep on",
                 [](bool yes, void*) { if (yes) T->setBle(false); q_refresh(); }, nullptr);
        return;
      }
      T->setBle(!T->bleOn());
      break;
    case QT_ROT: {
      bool imu_ok = imu() && imu()->isOk();
      quick_close();   // rotating rebuilds every screen: close first
      if (!imu_ok) { setRotation((rotation() + 1) % 4, true); quick_open(); return; }   // each tap turns a quarter: the panel stays for the next one
      if (rotationLocked()) setAutoRotate();
      else setRotation(rotation(), true);
      toast("Rotation", rotationLocked() ? "Locked as it is now" : "Turns with the radio", -1);
      return;
    }
  }
  q_refresh();
}

static void q_bright_cb(lv_event_t* e) {
  lv_obj_t* s = (lv_obj_t*) lv_event_get_target(e);
  set_brightness((uint8_t) lv_slider_get_value(s));
  q_refresh();
}

void quick_open() {
  quick_close();
  ui_wake();
  int x0 = DW - SW, w = SW;
  q_ov = box(lv_layer_top(), DW, SH, NONE);
  lv_obj_set_style_bg_color(q_ov, lv_color_black(), 0); lv_obj_set_style_bg_opa(q_ov, LV_OPA_50, 0);
  lv_obj_add_flag(q_ov, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(q_ov, [](lv_event_t* ev) { if (lv_event_get_target_obj(ev) == q_ov) quick_close(); }, LV_EVENT_CLICKED, nullptr);
  lv_obj_t* pn = box(q_ov, w, LV_SIZE_CONTENT, C_SURF, 0);
  lv_obj_set_pos(pn, x0, 0);
  lv_obj_set_style_radius(pn, 12, 0);
  lv_obj_set_style_pad_all(pn, 6, 0);
  lv_obj_set_style_pad_top(pn, 4, 0);
  lv_obj_set_style_border_side(pn, LV_BORDER_SIDE_BOTTOM, 0);
  lv_obj_set_style_border_color(pn, C(C_OUTLINE_V), 0);
  lv_obj_set_style_border_width(pn, 1, 0);
  flex(pn, LV_FLEX_FLOW_ROW_WRAP, 6, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_row(pn, 6, 0);
  int iw = w - 12;
  // the title names the region the radio files under (from GPS or the map pack), so a wrong region is seen at a glance
  char qt[40];
  const char* rc = MSUplink::regionKnown() ? MSUplink::iata() : "";
  if (rc && rc[0]) snprintf(qt, sizeof(qt), "QUICK SETTINGS · %s", rc); else snprintf(qt, sizeof(qt), "QUICK SETTINGS");
  lv_obj_t* t = label(pn, &ms_font_11, C_MUTED, qt);
  lv_obj_set_width(t, iw);
  // adverts: two wide buttons
  int hw = (iw - 6) / 2;
  // two lines ("Advert" over "zero hop" / "flood"): one line was cut at 14 px in both orientations (uiaudit)
  lv_obj_t* a1 = button(pn, hw, KEYSZ(48, 24), QK_ADV, QK_ADVT, KEYSZ("Zero-hop\nadvert", "Zero-hop advert"), q_advert, nullptr);
  lv_obj_t* a2 = button(pn, iw - 6 - hw, KEYSZ(48, 24), C_SURF_HST, C_TEXT, KEYSZ("Flood\nadvert", "Flood advert"), q_advert, (void*)1);
  for (lv_obj_t* a : { a1, a2 }) { lv_obj_t* l = lv_obj_get_child(a, 0); lv_obj_set_style_text_font(l, &ms_font_11, 0); lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0); lv_obj_center(l); }
  // brightness: icon, slider, percent (the slider's knob row is 40 px tall)
  lv_obj_t* br = box(pn, iw, KEYSZ(40, 28), NONE);
  lv_obj_t* bi = label(br, &ms_icons_22, C_TEXT, MSI_BRIGHT);
  lv_obj_align(bi, LV_ALIGN_LEFT_MID, 4, 0);
  q_bright_lbl = label(br, &ms_font_13, C_MUTED, "");
  lv_obj_set_width(q_bright_lbl, 44); lv_obj_set_style_text_align(q_bright_lbl, LV_TEXT_ALIGN_RIGHT, 0);
  lv_obj_align(q_bright_lbl, LV_ALIGN_RIGHT_MID, -2, 0);
  lv_obj_t* sl = lv_slider_create(br);
  lv_obj_set_size(sl, iw - 34 - 52 - 12, 10);
  lv_obj_align(sl, LV_ALIGN_LEFT_MID, 38, 0);
  lv_obj_set_ext_click_area(sl, 15);
  lv_slider_set_range(sl, 10, 255);
  lv_slider_set_value(sl, brightness(), LV_ANIM_OFF);
  lv_obj_set_style_bg_color(sl, C(C_SURF_HST), LV_PART_MAIN);
  lv_obj_set_style_bg_color(sl, C(C_ACCENT), LV_PART_INDICATOR);
  lv_obj_set_style_bg_color(sl, C(C_ACCENT), LV_PART_KNOB);
  lv_obj_set_style_pad_all(sl, KEYSZ(7, 3), LV_PART_KNOB);
  lv_obj_add_event_cb(sl, q_bright_cb, LV_EVENT_VALUE_CHANGED, nullptr);
  // four toggles
  static const char* const IC[QT_COUNT] = { MSI_POWER, MSI_WIFI, MSI_BLUETOOTH, MSI_ROTATE };
  static const char* const NM[QT_COUNT] = { "Sleep", "Wi-Fi", "BT", "Rotate" };   // short: the 14 px font cut "Screen off" and "Bluetooth" in portrait
  int cols = w >= 260 ? QT_SHOWN : 2;   // all in one row, or two by two
  int tw = (iw - (cols - 1) * 6) / cols;
  for (int i = 0; i < QT_SHOWN; i++) {
    lv_obj_t* k = box(pn, tw, KEYSZ(52, 42), C_SURF_HST, 10);
    pressable(k);
    lv_obj_add_event_cb(k, q_tile_cb, LV_EVENT_CLICKED, (void*)(intptr_t)i);
    lv_obj_t* ic = label(k, &ms_icons_22, C_TEXT, IC[i]);
    static const char* const NM4[QT_COUNT] = { "Sleep", "Wi-Fi", "BT", "Rotate" };   // 4 across: short names
    lv_obj_t* nm = label(k, &ms_font_11, C_TEXT, cols == QT_SHOWN ? NM4[i] : NM[i]);
    q_state[i] = label(k, &ms_font_11, C_MUTED, "");
    if (cols == QT_SHOWN) {   // icon on top, name, state
      lv_obj_align(ic, LV_ALIGN_TOP_MID, 0, 2);
      lv_obj_align(nm, LV_ALIGN_BOTTOM_MID, 0, -2);
      lv_obj_add_flag(q_state[i], LV_OBJ_FLAG_HIDDEN);   // no room: the colour says on / off
    } else {           // icon left, name and state stacked beside it
      lv_obj_align(ic, LV_ALIGN_LEFT_MID, 8, 0);
      lv_obj_align(nm, LV_ALIGN_TOP_LEFT, 38, 8);
      lv_obj_set_size(q_state[i], tw - 44, lv_font_get_line_height(&ms_font_11)); lv_label_set_long_mode(q_state[i], LV_LABEL_LONG_DOT);
      lv_obj_set_size(nm, tw - 44, lv_font_get_line_height(&ms_font_11)); lv_label_set_long_mode(nm, LV_LABEL_LONG_DOT);
      lv_obj_align(q_state[i], LV_ALIGN_BOTTOM_LEFT, 38, -8);
    }
    q_tile[i] = k;
  }
  // Wi-Fi networks (the Wi-Fi page)
  // Wi-Fi networks and a drive button side by side (2.1.0: start or stop a drive without leaving the page you are on)
  int bw2 = (iw - 6) / 2;
  lv_obj_t* br2 = box(pn, iw, KEYSZ(40, 26), NONE);
  flex(br2, LV_FLEX_FLOW_ROW, 6, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER);
  lv_obj_t* wn = button(br2, bw2, KEYSZ(40, 26), C_SURF_HI, C_TEXT, "Networks", [](lv_event_t*) {
    quick_close(); settings_return = -1; if (MSWifi::enabled()) MSWifi::startScan(); showPage(P_WIFI); }, nullptr);
  lv_obj_set_style_text_font(lv_obj_get_child(wn, 0), &ms_font_13, 0);
  bool drv = MSDrive::state() != MSDrive::IDLE;
  lv_obj_t* db = button(br2, iw - 6 - bw2, KEYSZ(40, 26), drv ? C_DANGER : QK_GO, C_ON_ACCENT, drv ? LV_SYMBOL_STOP " Stop drive" : LV_SYMBOL_PLAY " Start drive", [](lv_event_t*) {
    if (MSDrive::state() == MSDrive::IDLE && !drive_confirm(false)) { toast("Start a drive?", MS_TOUCH " Start drive again", -1); return; }
    quick_close();
    if (MSDrive::state() != MSDrive::IDLE) MSDrive::stop();
    else if (!MSDrive::start()) toast("Drive", MSDrive::statusText(), -1);
    else { showPage(P_MAP); map_follow_me(); }
  }, nullptr);
  lv_obj_set_style_text_font(lv_obj_get_child(db, 0), &ms_font_13, 0);
  q_refresh();
}

bool quick_console(const char* cmd, const char* arg) {
  if (strcmp(cmd, "quick") != 0) return false;
  if (arg && strcmp(arg, "close") == 0) { quick_close(); Serial.println("OK quick closed"); return true; }
  quick_open();
  Serial.println("OK quick panel open (quick close)");
  return true;
}

}  // namespace MSUI
