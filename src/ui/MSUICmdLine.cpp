// Command line (2.4.7): one node's commands and answers, and every command MeshCore takes from afar. A repeater is not
// someone to chat with, so none of this shows in Chats. As in MeshCore's app it belongs to the node: it opens from the
// node's page. The list is MeshCore's own (MSCliCore); typing offers what fits (MSUI.cpp, promptCommand).
#include "MSUIPriv.h"
#include "MSIcons.h"
#include "MSCliCore.h"
#include "MSCmd.h"
#include <esp_heap_caps.h>

namespace MSUI {

static lv_obj_t *cl_title, *cl_sub, *cl_list, *cl_bar, *cl_tab[2];
static uint8_t cl_key[32]; static bool cl_valid = false;
static bool cl_all = false;              // the list of all commands is shown, not the log
static int cl_group = -1;                // the open group of the list
static lv_obj_t* cl_open_row = nullptr; static bool cl_to_group = false;   // just opened: its row goes to the top
static uint32_t cl_seq = 0, cl_cmd_seq = 0;
static char cl_line[160];                // the command waiting for "hold to send"
static const int CL_SHOWN = 40;          // newest lines drawn

static ContactInfo* node() { return cl_valid ? the_mesh.lookupContactByPubKey(cl_key, 32) : nullptr; }
static uint8_t node_kind() {
  ContactInfo* c = node();
  if (!c) return MSCliCore::F_RPT;
  return c->type == ADV_TYPE_REPEATER ? MSCliCore::F_RPT : c->type == ADV_TYPE_ROOM ? MSCliCore::F_ROOM : c->type == ADV_TYPE_SENSOR ? MSCliCore::F_SENSOR : MSCliCore::F_COMP;
}
static bool takes_login() { return node_kind() != MSCliCore::F_COMP; }
static bool is_admin() { bool a = false; return MSCmd::loggedIn(cl_key, &a) && a; }

static int log_count() { int n = 0; for (int i = 0; i < T->messageCount(); i++) if (UITask::convMatch(T->message(i), 2, cl_key)) n++; return n; }

// ------------------------------------------------------------------ sending
static void redraw() { lv_async_call([](void*) { if (cur_page == P_CMD) refresh_cmdline(); }, nullptr); }   // after the event of a row that goes away
static void send_now(const char* line) {
  if (!T->sendCLI(cl_key, line)) toast("Not sent", "The radio is busy. Try again.", -1);
  cl_all = false;
  redraw();
}
static void typed(const char* line) {
  while (*line == ' ') line++;
  if (!*line) return;
  if (MSCliCore::asksForList(line)) { cl_all = true; cl_group = -1; redraw(); return; }
  strlcpy(cl_line, line, sizeof(cl_line));
  MSCliCore::tidy(cl_line);
  const char* why = MSCliCore::warning(cl_line);
  if (!why) { send_now(cl_line); return; }
  char q[64]; snprintf(q, sizeof(q), "Send \"%.40s\"?", cl_line);
  askHold(q, why, "send", [](void*) { send_now(cl_line); }, nullptr);
}
static void type_line(const char* start) {
  ContactInfo* c = node();
  promptCommand(c ? c->name : "", node_kind(), start, typed);
}

// What the keyboard offers (promptCommand): with nothing typed, this node's last commands first
int cmdline_offers(const char* text, uint8_t type, MSCliCore::Offer* out, int max) {
  int n = 0;
  if (!*text && cl_valid)
    for (int i = T->messageCount() - 1; i >= 0 && n < 3 && n < max; i--) {
      const MSMessage* m = T->message(i);
      if (m->kind != MK_CLI_OUT || !UITask::convMatch(m, 2, cl_key) || strlen(m->text) >= sizeof(out[0].text)) continue;
      const MSCliCore::Cmd* k = MSCliCore::find(m->text);
      if (!k || k->group == MSCliCore::G_ACCESS) continue;   // no typing mistakes, no password on a button
      strcpy(out[n].text, m->text); MSCliCore::tidy(out[n].text);
      bool dup = false; for (int j = 0; j < n; j++) dup |= !strcmp(out[j].text, out[n].text);
      if (dup) continue;
      out[n++].complete = true;
    }
  MSCliCore::Offer more[14];
  int k = MSCliCore::offers(text, type, more, 14);
  for (int i = 0; i < k && n < max; i++) {
    bool dup = false; for (int j = 0; j < n; j++) dup |= !strcmp(out[j].text, more[i].text);
    if (!dup) out[n++] = more[i];
  }
  return n;
}

// ------------------------------------------------------------------ the page
static void login_done(const char* pw) { if (!MSCmd::login(cl_key, pw)) toast("Log in", MSCmd::errText(0xFF), -1); redraw(); }
static void login_cb(lv_event_t*) { promptText("Admin password", "", login_done); }
void cmdline_type() { if (node()) type_line(""); }
static void field_cb(lv_event_t*) { type_line(""); }
static void tab_cb(lv_event_t* e) { cl_all = lv_event_get_user_data(e) != nullptr; refresh_cmdline(); }
static void group_cb(lv_event_t* e) { int g = (int)(intptr_t) lv_event_get_user_data(e); cl_group = cl_group == g ? -1 : g; cl_to_group = cl_group >= 0; redraw(); }
static void again_cb(lv_event_t* e) {   // a tap on a sent command puts it back in the field
  uint32_t id = (uint32_t)(uintptr_t) lv_event_get_user_data(e);
  for (int i = T->messageCount() - 1; i >= 0; i--) if (T->message(i)->id == id) { type_line(T->message(i)->text); return; }
}
static void get_cb(lv_event_t* e) { char l[48]; MSCliCore::line(MSCliCore::CMDS[(int)(intptr_t) lv_event_get_user_data(e)], true, l, sizeof(l)); typed(l); }
static void set_cb(lv_event_t* e) { char l[48]; MSCliCore::line(MSCliCore::CMDS[(int)(intptr_t) lv_event_get_user_data(e)], false, l, sizeof(l)); type_line(l); }

void open_cmdline(const uint8_t* key6) {
  ContactInfo* c = the_mesh.lookupContactByPubKey(key6, 6);
  if (!c) { toast("Command line", "That node is not in your contacts", -1); return; }
  memcpy(cl_key, c->id.pub_key, 32); cl_valid = true;
  cl_all = log_count() == 0; cl_group = -1;   // nothing sent yet: start with the list
  showPage(P_CMD);
}

void build_cmdline() {
  lv_obj_t* p = pages[P_CMD] = make_page(true);
  header(p, "", [](lv_event_t*) { nav_back(); }, nullptr, &cl_title, &cl_sub);
  int w = (SW - 18) / 2;
  const int by = KEYSZ(44, 32), ly = KEYSZ(72, 64);   // the command bar, and where the list starts
  static const char* TABS[2] = { "Log", "Commands" };
  for (int i = 0; i < 2; i++) {
    cl_tab[i] = button(p, w, KEYSZ(28, 23), C_SURF_HI, C_TEXT, TABS[i], tab_cb, (void*)(intptr_t)i);
    lv_obj_set_pos(cl_tab[i], 6 + i * (w + 6), KEYSZ(39, 38));
  }
  cl_list = scroll_list(p, SW, FH() - ly - by);
  lv_obj_set_pos(cl_list, 0, ly);
  cl_bar = box(p, SW, by, C_SURF);
  lv_obj_set_style_border_side(cl_bar, LV_BORDER_SIDE_TOP, 0);
  lv_obj_set_style_border_color(cl_bar, C(C_OUTLINE_V), 0);
  lv_obj_set_style_border_width(cl_bar, 1, 0);
  lv_obj_set_pos(cl_bar, 0, FH() - by);
}

static lv_obj_t* wrapped(lv_obj_t* parent, const lv_font_t* f, uint32_t col, const char* t, int w) {
  lv_obj_t* l = label(parent, f, col, t);
  lv_obj_set_width(l, w); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
  return l;
}

static void draw_log() {
  int total = log_count(), at = 0;
  const int W = SW - 12;
  if (!total) { wrapped(cl_list, &ms_font_13, C_MUTED, "Nothing sent yet. Type a command below, or pick one under Commands.", W); return; }
  for (int i = 0; i < T->messageCount() && !ui_mem_low(); i++) {
    const MSMessage* m = T->message(i);
    if (!UITask::convMatch(m, 2, cl_key) || at++ < total - CL_SHOWN) continue;
    char clk[12]; fmt_clock_ampm(clk, sizeof(clk), msWhen(m));
    if (m->kind == MK_CLI_OUT) {
      lv_obj_t* r = box(cl_list, W, LV_SIZE_CONTENT, NONE);
      flex(r, LV_FLEX_FLOW_COLUMN, 0, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
      lv_obj_set_style_pad_top(r, 6, 0);
      pressable(r);
      lv_obj_add_event_cb(r, again_cb, LV_EVENT_CLICKED, (void*)(uintptr_t)m->id);
      char t[172], st[48], s[64];
      snprintf(t, sizeof(t), "> %s", m->text);
      wrapped(r, &ms_font_13, C_ACCENT, t, W);
      cli_state(m, st, sizeof(st)); snprintf(s, sizeof(s), "%s · %s", clk, st);
      wrapped(r, &ms_font_11, m->status == MS_FAILED ? C_DANGER : C_MUTED, s, W);
    } else wrapped(cl_list, &ms_font_13, C_TEXT, strncmp(m->text, "> ", 2) == 0 ? m->text + 2 : m->text, W);   // an answer (MeshCore puts "> " before a value), or a line from this radio
  }
}

static void draw_all() {
  const int W = SW - 12;
  uint8_t kind = node_kind();
  cl_open_row = nullptr;
  for (int g = 0; g < MSCliCore::G_COUNT; g++) {
    int n = 0; for (int i = 0; i < MSCliCore::CMD_N; i++) if (MSCliCore::CMDS[i].group == g && (MSCliCore::CMDS[i].types & kind)) n++;
    if (!n) continue;
    bool open = g == cl_group;
    lv_obj_t* h = box(cl_list, W, KEYSZ(36, 28), open ? C_ACCENT_CT : C_SURF_HI, 8);
    pressable(h);
    lv_obj_set_style_bg_color(h, C(open ? C_ACCENT_CT : C_SURF_HI), 0);
    lv_obj_add_event_cb(h, group_cb, LV_EVENT_CLICKED, (void*)(intptr_t)g);
    char t[40]; snprintf(t, sizeof(t), "%s  %s", open ? LV_SYMBOL_DOWN : LV_SYMBOL_RIGHT, MSCliCore::groupName(g));
    lv_obj_align(label(h, &ms_font_13, open ? C_ON_ACCENT_CT : C_TEXT, t), LV_ALIGN_LEFT_MID, 10, 0);
    snprintf(t, sizeof(t), "%d", n);
    lv_obj_align(label(h, &ms_font_11, open ? C_ON_ACCENT_CT : C_MUTED, t), LV_ALIGN_RIGHT_MID, -10, 0);
    if (!open) continue;
    cl_open_row = h;
    for (int i = 0; i < MSCliCore::CMD_N && !ui_mem_low(); i++) {
      const MSCliCore::Cmd& c = MSCliCore::CMDS[i];
      if (c.group != g || !(c.types & kind)) continue;
      bool get = MSCliCore::canGet(c), set = MSCliCore::canSet(c);
      bool action = c.form == MSCliCore::PLAIN;
      int bw = 50, bx = (get ? bw : 0) + (set ? bw : 0) + (get && set ? 5 : 0);
      lv_obj_t* r = box(cl_list, W, LV_SIZE_CONTENT, NONE);
      flex(r, LV_FLEX_FLOW_ROW, 5, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER);
      lv_obj_set_style_pad_ver(r, 4, 0);
      lv_obj_set_style_border_side(r, LV_BORDER_SIDE_BOTTOM, 0);
      lv_obj_set_style_border_color(r, C(C_SURF_HI), 0);
      lv_obj_set_style_border_width(r, 1, 0);
      lv_obj_t* words = box(r, W - bx - 5, LV_SIZE_CONTENT, NONE);
      flex(words, LV_FLEX_FLOW_COLUMN, 0, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
      wrapped(words, &ms_font_13, C_TEXT, c.what, W - bx - 5);
      wrapped(words, &ms_font_11, C_MUTED, c.name, W - bx - 5);
      if (get) button(r, bw, KEYSZ(32, 24), C_SURF_HI, C_TEXT, action ? "Send" : "Get", get_cb, (void*)(intptr_t)i);
      if (set) button(r, bw, KEYSZ(32, 24), C_SURF_HI, C_ACCENT, c.form == MSCliCore::ARGS ? "Type" : "Set", set_cb, (void*)(intptr_t)i);
    }
  }
}

void refresh_cmdline() {
  ContactInfo* c = node();
  cl_seq = T->changeSeq(); cl_cmd_seq = MSCmd::seq();
  lbl_set(cl_title, c ? c->name : "Contact removed");
  bool login = c && takes_login(), adm = login && is_admin();
  bool busy = login && MSCmd::pending(MSCmd::RQ_LOGIN, cl_key);
  lbl_set(cl_sub, !c ? "" : !login ? "Command line" : adm ? "Command line · admin" : busy ? "Logging in..." : "Not logged in");
  lbl_color(cl_sub, adm ? C_ACCENT : C_MUTED);
  for (int i = 0; i < 2; i++) {
    bool on = cl_all == (i == 1);
    lv_obj_set_style_bg_color(cl_tab[i], C(on ? C_ACCENT : C_SURF_HI), 0);
    lbl_color(lv_obj_get_child(cl_tab[i], 0), on ? C_ON_ACCENT : C_TEXT);
  }
  // the field, and Log in beside it while this node does not know us as its admin
  lv_obj_clean(cl_bar);
  int lw = login && !adm ? 76 : 0;
  if (c) {
    lv_obj_t* f = button(cl_bar, SW - 12 - (lw ? lw + 6 : 0), KEYSZ(34, 24), C_SURF_HI, C_MUTED, "Command", field_cb, nullptr);
    lv_obj_set_style_radius(f, 17, 0);
    lv_obj_align(lv_obj_get_child(f, 0), LV_ALIGN_LEFT_MID, 12, 0);
    lv_obj_align(f, LV_ALIGN_LEFT_MID, 6, 0);
    if (lw) { lv_obj_t* l = button(cl_bar, lw, KEYSZ(34, 24), C_ACCENT, C_ON_ACCENT, "Log in", login_cb, nullptr); lv_obj_set_style_radius(l, 17, 0); lv_obj_align(l, LV_ALIGN_RIGHT_MID, -6, 0); }
  }
  // the log follows the newest line; the list stays where it was scrolled
  static bool was_all = false;
  int32_t y = lv_obj_get_scroll_y(cl_list);
  bool had = lv_obj_get_child_count(cl_list) > 0, bottom = !had || was_all || lv_obj_get_scroll_bottom(cl_list) <= 8;
  lv_obj_clean(cl_list);
  lv_obj_set_style_pad_hor(cl_list, 6, 0); lv_obj_set_style_pad_row(cl_list, cl_all ? 4 : 2, 0); lv_obj_set_style_pad_bottom(cl_list, 6, 0);
  if (cl_all) draw_all(); else draw_log();
  lv_obj_update_layout(cl_list);
  if (cl_all) lv_obj_scroll_to_y(cl_list, cl_to_group && cl_open_row ? lv_obj_get_y(cl_open_row) : was_all && had ? y : 0, LV_ANIM_OFF);
  else lv_obj_scroll_to_y(cl_list, bottom ? LV_COORD_MAX : y, LV_ANIM_OFF);
  was_all = cl_all; cl_to_group = false;
}

// a command sent, an answer, a login: seen at once
void cmdline_loop() {
  static uint32_t at = 0;
  if (cur_page != P_CMD || millis() - at < 250) return;
  at = millis();
  if (T->changeSeq() == cl_seq && MSCmd::seq() == cl_cmd_seq) return;
  if (cl_all) {   // the list itself does not change: only the title and the bar do, when a login ends
    static bool was = false; bool a = is_admin();
    cl_seq = T->changeSeq(); cl_cmd_seq = MSCmd::seq();
    if (a == was) return;
    was = a;
  }
  refresh_cmdline();
}
void cmdline_release() { if (cur_page != P_CMD && cl_list) lv_obj_clean(cl_list); }

}  // namespace MSUI
