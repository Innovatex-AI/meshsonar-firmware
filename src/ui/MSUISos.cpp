// MeshSonar Firmware (GPL-3.0). SOS (0.4).
// A red SOS tile on Home. First tap picks the channel the SOS goes to (saved, NVS "mssos"); then hold to send:
// "SOS <name> <lat,lon> <HH:MM>Z" goes out now and every 2 minutes, 5 times in all, while a red bar across the top of
// every screen shows the state and a Cancel. A long press on the tile changes the channel. Nothing is ever sent
// without the hold. With no GPS fix the message says "no GPS fix" instead of a position.
#include "MSUIPriv.h"
#include "UITask.h"
#include "MyMesh.h"
#include <Preferences.h>
#include <esp_heap_caps.h>

namespace MSUI {
namespace {
const uint32_t SOS_EVERY_MS = 120000;
const int SOS_SENDS = 5;
int s_ch = -1;                 // target channel, -1 = not set
bool s_loaded = false;
bool s_active = false;
int s_sent = 0;
uint32_t s_next = 0;
lv_obj_t* s_bar = nullptr;     // top-layer banner
lv_obj_t* s_bar_lbl = nullptr;
lv_obj_t* s_tile_st = nullptr;
typedef char ChName[34];
ChName* s_names = nullptr;     // 40 channel names, in PSRAM, made when the list is first opened (internal memory is scarce)
const char* s_rows[40];
int s_row_ch[40];

void load() {
  if (s_loaded) return;
  s_loaded = true;
  Preferences p;
  if (p.begin("mssos", true)) { s_ch = p.getInt("ch", -1); p.end(); }
}
void save() { Preferences p; if (p.begin("mssos", false)) { p.putInt("ch", s_ch); p.end(); } }

bool ch_name(int idx, char* out, size_t n) {
  ChannelDetails d;
  if (idx < 0 || !the_mesh.getChannel(idx, d) || !d.name[0]) return false;
  snprintf(out, n, "%s", d.name);
  return true;
}

void update_tile() {
  if (!s_tile_st) return;
  char nm[34], st[48];
  if (s_active) snprintf(st, sizeof(st), "Sending %d/%d", s_sent, SOS_SENDS);
  else if (ch_name(s_ch, nm, sizeof(nm))) snprintf(st, sizeof(st), "to %s", nm);
  else snprintf(st, sizeof(st), "Not set up");
  tile_set_status(s_tile_st, st, s_active);
}

void update_bar() {
  if (!s_active) { if (s_bar) { lv_obj_delete(s_bar); s_bar = nullptr; s_bar_lbl = nullptr; } update_tile(); return; }
  if (!s_bar) {
    s_bar = box(lv_layer_top(), DW, 30, C_DANGER);
    lv_obj_align(s_bar, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_add_flag(s_bar, LV_OBJ_FLAG_CLICKABLE);
    s_bar_lbl = label(s_bar, &ms_font_15b, 0xFFFFFF, "");
    lv_obj_align(s_bar_lbl, LV_ALIGN_LEFT_MID, 8, 0);
    lv_obj_t* c = box(s_bar, 74, 24, 0xFFFFFF, 6);
    lv_obj_align(c, LV_ALIGN_RIGHT_MID, -4, 0);
    lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t* cl = label(c, &ms_font_15b, C_DANGER, "Cancel");
    lv_obj_center(cl);
    lv_obj_add_event_cb(c, [](lv_event_t*) {
      s_active = false; update_bar();
      toast("SOS", "Canceled. No more SOS messages will be sent.", -1);
    }, LV_EVENT_CLICKED, nullptr);
  }
  char t[64];
  uint32_t left = s_sent < SOS_SENDS ? (s_next - millis()) / 1000 : 0;
  if (s_sent < SOS_SENDS) snprintf(t, sizeof(t), LV_SYMBOL_WARNING " SOS sent %d/%d  next %lus", s_sent, SOS_SENDS, (unsigned long)left);
  else snprintf(t, sizeof(t), LV_SYMBOL_WARNING " SOS sent %d/%d", s_sent, SOS_SENDS);
  lv_label_set_text(s_bar_lbl, t);
  update_tile();
}

void send_one() {
  char msg[140], pos[40], tm[12];
  double la, lo;
  if (my_position(la, lo)) snprintf(pos, sizeof(pos), "%.5f,%.5f", la, lo);
  else snprintf(pos, sizeof(pos), "no GPS fix");
  uint32_t now = rtc_clock.getCurrentTime();
  if (now > 1700000000UL) snprintf(tm, sizeof(tm), "%02lu:%02luZ", (unsigned long)((now / 3600) % 24), (unsigned long)((now / 60) % 60));
  else snprintf(tm, sizeof(tm), "time unset");
  snprintf(msg, sizeof(msg), "SOS %s %s %s", T->prefs()->node_name, pos, tm);
  bool ok = T->sendChannel(s_ch, msg);
  s_sent++;
  s_next = millis() + SOS_EVERY_MS;
  Serial.printf("SOS %d/%d %s: %s\n", s_sent, SOS_SENDS, ok ? "sent" : "NOT sent", msg);
  if (!ok) toast("SOS", "Radio busy: this SOS was not sent. The next one follows in 2 min.", -1);
}

void start(void*) {
  s_active = true; s_sent = 0;
  send_one();
  update_bar();
}

void ask_send() {
  char nm[34], t[160];
  if (!ch_name(s_ch, nm, sizeof(nm))) return;
  snprintf(t, sizeof(t), "Sends your name, position and time to %s now, then every 2 minutes, %d times in all. "
                         "A red bar lets you cancel.", nm, SOS_SENDS);
  askHold("Send SOS", t, "send SOS", start, nullptr);
}

void pick_done(int i) {
  if (i < 0) return;
  s_ch = s_row_ch[i]; save(); update_tile();
  ask_send();
}

void pick_target(bool then_send) {
  int n = 0, cur = -1;
  if (!s_names) s_names = (ChName*) heap_caps_malloc(40 * sizeof(ChName), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  for (int i = 0; s_names && i < 40 && n < 40; i++) {
    if (!ch_name(i, s_names[n], sizeof(s_names[n]))) continue;
    if (i == s_ch) cur = n;
    s_rows[n] = s_names[n]; s_row_ch[n] = i; n++;
  }
  if (!n) { toast("SOS", "No channels yet. Add a channel in Chats first.", -1); return; }
  pickList("SOS channel", s_rows, n, cur, then_send ? pick_done : [](int i) {
    if (i < 0) return; s_ch = s_row_ch[i]; save(); update_tile();
  });
}

void tile_cb(lv_event_t* e) {
  load();
  if (lv_event_get_code(e) == LV_EVENT_LONG_PRESSED) { pick_target(false); return; }
  if (s_active) { toast("SOS", "SOS is already being sent. Use Cancel in the red bar to stop it.", -1); return; }
  char nm[34];
  if (!ch_name(s_ch, nm, sizeof(nm))) pick_target(true);
  else ask_send();
}
}  // namespace

void sos_tile(lv_obj_t* grid, int w) {
  load();
  lv_obj_t* t = tile(grid, w, LV_SYMBOL_WARNING, "SOS", tile_cb, nullptr, &s_tile_st, nullptr, C_MUTED);
  if (t) lv_obj_add_event_cb(t, tile_cb, LV_EVENT_LONG_PRESSED, nullptr);
  update_tile();
}

#ifdef MS_TDECK_UI
void sos_go() {   // the Tools list: as a press on the tile
  load();
  if (s_active) { toast("SOS", "SOS is already being sent. Use Cancel in the red bar to stop it.", -1); return; }
  char nm[34];
  if (!ch_name(s_ch, nm, sizeof(nm))) pick_target(true);
  else ask_send();
}
#endif
void sos_loop() {
  if (!s_active) return;
  static uint32_t last_ui = 0;
  if (s_sent < SOS_SENDS && (int32_t)(millis() - s_next) >= 0) send_one();
  if (millis() - last_ui >= 1000) { last_ui = millis(); update_bar(); }
}

bool sos_console(const char* cmd, const char* arg) {
  if (strcmp(cmd, "sos") != 0) return false;
  load();
  char nm[34];
  Serial.printf("SOS target=%d (%s) active=%d sent=%d\n", s_ch, ch_name(s_ch, nm, sizeof(nm)) ? nm : "-", s_active, s_sent);
  if (arg && strcmp(arg, "cancel") == 0) { s_active = false; update_bar(); }
  return true;
}

}  // namespace MSUI
