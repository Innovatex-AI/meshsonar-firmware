// Firmware updates page (More > Updates): this firmware, channel (stable / beta), check now, what is new, install
// with progress, restart, last result, daily check, and how to update from a computer or over USB. The work is in
// src/net/MSOta.cpp; a 300 ms timer here keeps the page live and raises the banner / restart question / upload page.
#include "MSUIPriv.h"
#include "MSOta.h"
#include "MSWifi.h"
#include "MyMesh.h"   // FIRMWARE_VERSION (MeshCore core)
#include <esp_heap_caps.h>

#ifndef FIRMWARE_VERSION
#define FIRMWARE_VERSION "?"
#endif

namespace MSUI {

static lv_obj_t *u_sub, *u_this, *u_stable, *u_beta, *u_auto, *u_check, *u_status;
static lv_obj_t *u_offer, *u_offer_title, *u_offer_notes, *u_install, *u_restart;
static lv_obj_t *u_bar, *u_pct, *u_local;
static lv_timer_t* u_timer = nullptr;
static int u_last_state = -1, u_last_prog = -1;

static void set_btn_text(lv_obj_t* b, const char* t) { lv_obj_t* l = lv_obj_get_child(b, 0); if (l) lv_label_set_text(l, t); }
static void set_btn_colors(lv_obj_t* b, bool on) {
  lv_obj_set_style_bg_color(b, C(on ? C_ACCENT : C_SURF_HI), 0);
  lv_obj_t* l = lv_obj_get_child(b, 0);
  if (l) lv_obj_set_style_text_color(l, C(on ? C_ON_ACCENT : C_TEXT), 0);
}
static void show(lv_obj_t* o, bool on) { if (on) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN); }

static void update_back(lv_event_t* e) { (void)e; showPage(P_MORE); }
static void chan_cb(lv_event_t* e) {
  bool b = lv_event_get_user_data(e) != nullptr;
  if (MSOta::busy() || b == MSOta::beta()) return;
  MSOta::setBeta(b);
  refresh_update(true);
}
static void auto_cb(lv_event_t* e) { (void)e; MSOta::setAutoCheck(!MSOta::autoCheck()); refresh_update(true); }
static void check_cb(lv_event_t* e) {
  (void)e;
  if (!MSOta::checkNow(false)) toast("Updates", MSOta::lastResult());
  refresh_update(true);
}
static void restart_answer(bool yes, void* ud) { (void)ud; if (yes) MSOta::restartNow(); refresh_update(true); }
static void install_answer(bool yes, void* ud) {
  (void)ud;
  if (yes && !MSOta::install(false)) toast("Updates", MSOta::lastResult());
  refresh_update(true);
}
static void install_cb(lv_event_t* e) {
  (void)e;
  const MSOta::Offer& o = MSOta::offer();
  char q[200];
  snprintf(q, sizeof(q), "Download MeshSonar %s (%u KB) over Wi-Fi and install it? The radio keeps working while it downloads. "
           "Settings, contacts, messages and maps are kept.", o.version, (unsigned)(o.size / 1024));
  askYesNo("Install update?", q, "Install", "Cancel", install_answer, nullptr);
}
static void restart_cb(lv_event_t* e) { (void)e; MSOta::restartNow(); refresh_update(true); }

static void tick(lv_timer_t* t) {
  (void)t;
  if (MSOta::takeReceiveStart()) {          // a computer started sending firmware: show it on the radio
    showPage(P_UPDATE);
    toast("Firmware update", "Receiving new firmware from a computer");
  }
  if (MSOta::takeBanner()) {
    char b[64];
    snprintf(b, sizeof(b), "MeshSonar %s: More > Updates", MSOta::offer().version);
    toast("Update available", b);
  }
  if (MSOta::takeReady()) {
    char q[200];
    snprintf(q, sizeof(q), "MeshSonar %s is installed. Restart to start it. If it does not start, the radio goes back to %s by itself.",
             MSOta::offer().version, MS_FW_VERSION);
    askYesNo("Restart now?", q, "Restart", "Later", restart_answer, nullptr);
  }
  int s = (int)MSOta::state(), p = MSOta::progress();
  if (MSOta::busy()) last_activity = millis();   // keep the screen on while an update runs
  if (cur_page == P_UPDATE && pages[P_UPDATE] && (s != u_last_state || p != u_last_prog || MSOta::pendingVerify()))
    refresh_update(false);
}

void build_update() {
  lv_obj_t* p = pages[P_UPDATE] = make_page(true);
  header(p, "Updates", update_back, nullptr, nullptr, &u_sub);
  int W = SW - 16;
  lv_obj_t* l = scroll_list(p, SW, FH() - 34);
  lv_obj_set_pos(l, 0, 34);
  lv_obj_set_style_pad_all(l, 8, 0);
  flex(l, LV_FLEX_FLOW_COLUMN, 8, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

  // this firmware
  lv_obj_t* c = card(l, W, LV_SIZE_CONTENT);
  lv_obj_set_style_pad_all(c, 8, 0);
  u_this = label(c, &ms_font_13, C_TEXT, "");
  lv_obj_set_width(u_this, W - 18);
  lv_label_set_long_mode(u_this, LV_LABEL_LONG_WRAP);

  // channel
  lv_obj_t* row = box(l, W, 36, NONE);
  lv_obj_t* cl = label(row, &ms_font_13, C_MUTED, "Channel");
  lv_obj_align(cl, LV_ALIGN_LEFT_MID, 0, 0);
  int bw = (W - 70 - 6) / 2;
  u_stable = button(row, bw, 34, C_SURF_HI, C_TEXT, "Stable", chan_cb, nullptr);
  lv_obj_align(u_stable, LV_ALIGN_LEFT_MID, 70, 0);
  u_beta = button(row, bw, 34, C_SURF_HI, C_TEXT, "Beta", chan_cb, (void*)1);
  lv_obj_align(u_beta, LV_ALIGN_RIGHT_MID, 0, 0);

  // check now + daily check
  lv_obj_t* row2 = box(l, W, 40, NONE);
  int cw = (W - 6) * 3 / 5;
  u_check = button(row2, cw, 40, C_ACCENT, C_ON_ACCENT, LV_SYMBOL_REFRESH "  Check now", check_cb, nullptr);
  lv_obj_align(u_check, LV_ALIGN_LEFT_MID, 0, 0);
  u_auto = button(row2, W - 6 - cw, 40, C_SURF_HI, C_TEXT, "Daily: on", auto_cb, nullptr);
  lv_obj_align(u_auto, LV_ALIGN_RIGHT_MID, 0, 0);
  lv_obj_add_flag(u_auto, LV_OBJ_FLAG_HIDDEN);   // no daily check any more

  // progress
  u_bar = lv_bar_create(l);
  lv_obj_set_size(u_bar, W, 12);
  lv_bar_set_range(u_bar, 0, 100);
  lv_obj_set_style_bg_color(u_bar, C(C_SURF_HST), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(u_bar, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_bg_color(u_bar, C(C_ACCENT), LV_PART_INDICATOR);
  lv_obj_set_style_radius(u_bar, 6, LV_PART_MAIN);
  lv_obj_set_style_radius(u_bar, 6, LV_PART_INDICATOR);
  u_pct = label(l, &ms_font_13, C_ACCENT, "");

  // status / last result
  u_status = label(l, &ms_font_13, C_TEXT, "");
  lv_obj_set_width(u_status, W);
  lv_label_set_long_mode(u_status, LV_LABEL_LONG_WRAP);

  // restart (installed, waiting)
  u_restart = button(l, W, 40, C_ACCENT, C_ON_ACCENT, LV_SYMBOL_POWER "  Restart to finish", restart_cb, nullptr);

  // the offer
  u_offer = card(l, W, LV_SIZE_CONTENT);
  lv_obj_set_style_pad_all(u_offer, 8, 0);
  flex(u_offer, LV_FLEX_FLOW_COLUMN, 6, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  u_offer_title = label(u_offer, &ms_font_15b, C_TEXT, "");
  lv_obj_set_width(u_offer_title, W - 18);
  lv_label_set_long_mode(u_offer_title, LV_LABEL_LONG_WRAP);
  u_offer_notes = label(u_offer, &ms_font_13, C_MUTED, "");
  lv_obj_set_width(u_offer_notes, W - 18);
  lv_label_set_long_mode(u_offer_notes, LV_LABEL_LONG_WRAP);
  u_install = button(u_offer, W - 18, 40, C_ACCENT, C_ON_ACCENT, LV_SYMBOL_DOWNLOAD "  Install", install_cb, nullptr);

  // other ways
  u_local = label(l, &ms_font_11, C_ON_ACCENT_CT, "");
  lv_obj_set_width(u_local, W);
  lv_label_set_long_mode(u_local, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_bg_color(u_local, C(C_ACCENT_CT), 0);
  lv_obj_set_style_bg_opa(u_local, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(u_local, 8, 0);
  lv_obj_set_style_pad_all(u_local, 8, 0);
  lv_obj_t* usb = label(l, &ms_font_11, C_MUTED,
    "No Wi-Fi? Plug the radio into a computer and open meshsonar.com/firmware in Chrome or Edge.");
  lv_obj_set_width(usb, W);
  lv_label_set_long_mode(usb, LV_LABEL_LONG_WRAP);

  u_last_state = -1; u_last_prog = -1;
  if (!u_timer) u_timer = lv_timer_create(tick, 300, nullptr);
}

void refresh_update(bool lists) {
  (void)lists;
  if (!pages[P_UPDATE]) return;
  MSOta::State s = MSOta::state();
  bool busy = MSOta::busy();
  int pr = MSOta::progress();
  u_last_state = (int)s; u_last_prog = pr;
  const MSOta::Offer& o = MSOta::offer();

  lv_label_set_text_fmt(u_sub, "MeshSonar %s · %s channel", MS_FW_VERSION, MSOta::beta() ? "beta" : "stable");
  char t[220];
  uint32_t vin = MSOta::validInSeconds();
  if (MSOta::pendingVerify())
    snprintf(t, sizeof(t), "MeshSonar firmware %s\nMeshCore core %s (unchanged)\nSlot %s · new: kept in %u s if it keeps running",
             MS_FW_VERSION, FIRMWARE_VERSION, MSOta::runningSlot(), (unsigned)vin);
  else
    snprintf(t, sizeof(t), "MeshSonar firmware %s\nMeshCore core %s (unchanged)\nSlot %s", MS_FW_VERSION, FIRMWARE_VERSION, MSOta::runningSlot());
  lv_label_set_text(u_this, t);

  set_btn_colors(u_stable, !MSOta::beta());
  set_btn_colors(u_beta, MSOta::beta());
  set_btn_text(u_auto, MSOta::autoCheck() ? "Daily: on" : "Daily: off");
  bool wifi = MSWifi::connected();
  set_btn_text(u_check, s == MSOta::CHECKING ? "Checking..." : LV_SYMBOL_REFRESH "  Check now");
  lv_obj_set_style_bg_color(u_check, C(wifi && !busy ? C_ACCENT : C_SURF_HST), 0);

  bool show_bar = s == MSOta::DOWNLOADING || s == MSOta::RECEIVING || (s == MSOta::REBOOTING && pr > 0);
  show(u_bar, show_bar); show(u_pct, show_bar);
  if (show_bar) {
    lv_bar_set_value(u_bar, pr, LV_ANIM_OFF);
    lv_label_set_text_fmt(u_pct, "%d %%", pr);
  }

  const char* line = MSOta::stateText();
  if (!line[0]) line = MSOta::lastResult();
  if (!line[0]) line = wifi ? "Tap Check now to see if there is a newer MeshSonar firmware." : "Connect to Wi-Fi (More > Wi-Fi) to check for updates.";
  lv_label_set_text(u_status, line);

  show(u_restart, s == MSOta::READY);

  bool offer_vis = o.valid && !busy && s != MSOta::READY && s != MSOta::REBOOTING;
  show(u_offer, offer_vis);
  if (offer_vis) {
    if (o.newer) lv_label_set_text_fmt(u_offer_title, "New: MeshSonar %s (%s) · %u KB", o.version, o.channel, (unsigned)(o.size / 1024));
    else lv_label_set_text_fmt(u_offer_title, "Up to date · newest %s is %s", o.channel, o.version);
    if (o.newer && !o.allowed) {
      static char* n2 = nullptr;   // PSRAM: the notes can be long
      if (!n2) n2 = (char*)heap_caps_malloc(600, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
      if (!n2) { lv_label_set_text(u_offer_notes, o.notes); show(u_install, false); return; }
      snprintf(n2, 600, "This radio needs %s or newer first. Install it with the USB web flasher.\n\n%s", o.min_version, o.notes);
      lv_label_set_text(u_offer_notes, n2);
    } else {
      lv_label_set_text(u_offer_notes, o.notes[0] ? o.notes : "No notes for this build.");
    }
    show(u_install, o.newer && o.allowed);
  }

  if (s == MSOta::RECEIVING) lv_label_set_text(u_local, "Receiving firmware from a computer. Keep the radio powered.");
  else if (wifi) lv_label_set_text_fmt(u_local, "From a computer on this Wi-Fi: open  http://%s/update  and enter code  %s",
                                       MSWifi::ip().c_str(), MSWeb::code());
  else lv_label_set_text(u_local, "From a computer: connect the radio to Wi-Fi, then open its address /update in a browser.");
}

}  // namespace MSUI
