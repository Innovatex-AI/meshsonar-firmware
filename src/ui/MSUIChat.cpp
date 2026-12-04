// Chats: conversation list (filters, unread counts), the thread (bubbles, delivery, resend, rooms) and starting new chats
// (message a contact, join a #hashtag channel, add a private channel).
#include "MSUIPriv.h"
#include "MSCmd.h"
#include "MSRetry.h"
#include "MSScopes.h"
#include "MSMapNet.h"
#include <esp_heap_caps.h>
#include <SHA256.h>
#include <helpers/AdvertDataHelpers.h>

namespace MSUI {

// ------------------------------------------------------------------ state
static int t_kind = 0;            // 0 = contact (DM or room), 1 = channel
static uint8_t t_key[6];
static char t_name[32];
static Page t_back = P_CHATS;
static lv_obj_t *t_title, *t_sub, *t_list, *t_bar, *t_login, *t_bell, *t_extra, *t_field_lbl;
static lv_obj_t *c_list, *c_chip[5];
static int c_filter = 0;          // 0 all, 1 unread, 2 unread and not replied, 3 direct, 4 channels
// PSRAM, allocated on first use (Arduino adds PSRAM to the heap after static constructors run)
static MSConv* convs_buf = nullptr;
static MSConv* conv_table() { if (!convs_buf) convs_buf = (MSConv*) heap_caps_calloc(40, sizeof(MSConv), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); return convs_buf; }
#define convs (conv_table())
static int conv_n = 0;
static lv_obj_t* nc_list;
static int t_unread_open = 0;     // unread in this chat when it was opened: the "N new" line and where the view starts
static bool t_scroll_unread = false;
static lv_obj_t* t_menu = nullptr;

bool thread_is_open(int kind, const uint8_t* key) {
  if (cur_page != P_THREAD || kind != t_kind) return false;
  return kind == 1 ? key[0] == t_key[0] : memcmp(key, t_key, 6) == 0;
}

void open_thread(int kind, const uint8_t* key, const char* name) {
  t_kind = kind; memcpy(t_key, key, 6);
  strncpy(t_name, name ? name : "", sizeof(t_name) - 1); t_name[sizeof(t_name) - 1] = 0;
  if (cur_page != P_THREAD) t_back = cur_page;
  t_unread_open = T->unreadFor(kind, key);
  t_scroll_unread = t_unread_open > 0;
  T->markRead(kind, key);
  showPage(P_THREAD);
}

static bool thread_is_repeater() {
  if (t_kind != 0) return false;
  ContactInfo* c = the_mesh.lookupContactByPubKey(t_key, 6);
  return c && c->type == ADV_TYPE_REPEATER;
}

bool thread_last_rx(int8_t& snr4, uint8_t& hops) {
  for (int i = T->messageCount() - 1; i >= 0; i--) {
    const MSMessage* m = T->message(i);
    if (m->flags & 1) continue;
    bool in = t_kind == 0 ? ((m->kind == MK_DM_IN || m->kind == MK_ROOM_IN) && memcmp(m->key, t_key, 6) == 0)
                          : (m->kind == MK_CH_IN && m->key[0] == t_key[0]);
    if (!in) continue;
    snr4 = m->snr4; hops = m->hops;
    return true;
  }
  return false;
}

void thread_send_text(const char* text) {
  if (thread_is_repeater()) T->sendCLI(t_key, text);   // a repeater's thread is its command line
  else if (t_kind == 0) T->sendDM(t_key, text); else T->sendChannel(t_key[0], text);
}

// ------------------------------------------------------------------ conversation list
static void conv_cb(lv_event_t* e) {
  MSConv* c = (MSConv*) lv_event_get_user_data(e);
  if (lv_event_get_code(e) == LV_EVENT_LONG_PRESSED) {   // long-press: mark read
    T->markRead(c->kind, c->key);
    list_dirty = true;
    return;
  }
  open_thread(c->kind, c->key, c->name);
}

static void filter_cb(lv_event_t* e) { c_filter = (int)(intptr_t) lv_event_get_user_data(e); refresh_chats(); }
static void readall_cb(lv_event_t* e) { (void)e; T->markAllRead(); refresh_chats(); }
static void new_cb(lv_event_t* e) { (void)e; showPage(P_NEWCHAT); }

void build_chats() {
  lv_obj_t* p = pages[P_CHATS] = make_page(false);
  lv_obj_t* h = box(p, SW, 34, C_BG);
  lv_obj_t* row = box(h, SW - 86, 34, NONE);
  lv_obj_set_pos(row, 4, 0);
  flex(row, LV_FLEX_FLOW_ROW, 4, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER);
  lv_obj_add_flag(row, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(row, LV_DIR_HOR);
  lv_obj_set_scrollbar_mode(row, LV_SCROLLBAR_MODE_OFF);
  static const char* names[5] = { "All", "Unread", "Not replied", "Direct", "Channels" };
  for (int i = 0; i < 5; i++) {
    c_chip[i] = button(row, LV_SIZE_CONTENT, 26, C_SURF_HI, C_MUTED, names[i], filter_cb, (void*)(intptr_t)i);
    lv_obj_set_style_pad_hor(c_chip[i], 9, 0);
    lv_obj_set_style_radius(c_chip[i], 13, 0);
  }
  lv_obj_t* ra = button(h, 36, 28, C_SURF_HI, C_MUTED, LV_SYMBOL_OK, readall_cb, nullptr);
  lv_obj_align(ra, LV_ALIGN_RIGHT_MID, -44, 0);
  lv_obj_t* nb = button(h, 36, 28, C_ACCENT, C_ON_ACCENT, LV_SYMBOL_PLUS, new_cb, nullptr);
  lv_obj_align(nb, LV_ALIGN_RIGHT_MID, -4, 0);
  c_list = scroll_list(p, SW, CH() - 34);
  lv_obj_set_pos(c_list, 0, 34);
}

void refresh_chats() {
  for (int i = 0; i < 5; i++) {
    lv_obj_set_style_bg_color(c_chip[i], C(i == c_filter ? C_ACCENT : C_SURF_HI), 0);
    lv_obj_set_style_text_color(lv_obj_get_child(c_chip[i], 0), C(i == c_filter ? C_ON_ACCENT : C_MUTED), 0);
  }
  conv_n = T->conversations(convs, 40, true);
  lv_obj_clean(c_list);
  int shown = 0;
  for (int i = 0; i < conv_n; i++) {
    MSConv& c = convs[i];
    if (c_filter == 1 && c.unread == 0) continue;
    if (c_filter == 2 && !c.awaiting_reply) continue;
    if (c_filter == 3 && c.kind != 0) continue;
    if (c_filter == 4 && c.kind != 1) continue;
    char tag[4], age[12] = "";
    ContactInfo* ci = c.kind == 0 ? the_mesh.lookupContactByPubKey(c.key, 6) : nullptr;
    bool room = ci && ci->type == ADV_TYPE_ROOM;
    if (c.kind == 1) snprintf(tag, sizeof(tag), "#");
    else if (room) snprintf(tag, sizeof(tag), "RM");
    else if (ci && ci->type == ADV_TYPE_REPEATER) snprintf(tag, sizeof(tag), "RPT");
    else snprintf(tag, sizeof(tag), "%c%c", c.name[0] ? c.name[0] : '?', c.name[1] && c.name[1] != ' ' ? c.name[1] : ' ');
    if (c.ts) fmt_age(age, sizeof(age), c.ts);
    char sub[96];
    const char* tick = "";
    if (c.last_mine && c.kind == 0) tick = c.last_status == MS_DELIVERED ? LV_SYMBOL_OK " " : c.last_status == MS_FAILED ? "Not delivered: " : "";
    snprintf(sub, sizeof(sub), "%s%s", tick, c.last);
    lv_obj_t* r = list_row(c_list, tag, c.kind == 1 ? C_ACCENT_CT : (room ? C_SURF_HI : C_SURF_HST),
                           c.kind == 1 ? C_ON_ACCENT_CT : (room ? C_ACCENT : C_TEXT), c.name, sub, c.ts ? age : nullptr);
    lv_obj_add_event_cb(r, conv_cb, LV_EVENT_CLICKED, &convs[i]);
    lv_obj_add_event_cb(r, conv_cb, LV_EVENT_LONG_PRESSED, &convs[i]);
    if (c.unread > 0) {
      lv_obj_t* b = box(r, LV_SIZE_CONTENT, 18, C_ACCENT, 9);
      lv_obj_set_style_pad_hor(b, 6, 0);
      lv_obj_t* bl = label(b, &ms_font_11, C_ON_ACCENT, "");
      lv_label_set_text_fmt(bl, "%d", c.unread > 99 ? 99 : c.unread);
      lv_obj_center(bl);
      lv_obj_align(b, LV_ALIGN_BOTTOM_RIGHT, -8, -5);
    }
    shown++;
  }
  if (shown == 0) {
    lv_obj_t* l = label(c_list, &ms_font_13, C_MUTED, c_filter == 1 ? "No unread messages." : c_filter == 2 ? "Nothing waiting for your reply." : "No chats yet. Tap + to message a contact or join a channel.");
    lv_obj_set_width(l, SW - 20); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP); lv_obj_set_style_pad_all(l, 10, 0);
  }
}

// ------------------------------------------------------------------ thread
static void thread_back(lv_event_t* e) { (void)e; showPage(t_back == P_THREAD ? P_CHATS : t_back); }
static void thread_info(lv_event_t* e) { (void)e; if (t_kind == 0) open_contact(t_key); }
static void compose_cb(lv_event_t* e) { (void)e; compose_open_for_thread(t_name); }
// declared in MSUIPriv.h; the hardware keyboard opens the thread's compose when typing starts (weak: one definition wins)
__attribute__((weak)) void thread_compose_open() { compose_open_for_thread(t_name); }
static void extra_cb(lv_event_t* e) {
  (void)e;
  if (thread_is_repeater()) {
    ContactInfo* c = the_mesh.lookupContactByPubKey(t_key, 6);
    if (c) ping_repeater(c->id.pub_key);
    refresh_thread();
  } else share_card_picker(t_kind, t_key);
}

static void login_done(const char* pw) {
  ContactInfo* c = the_mesh.lookupContactByPubKey(t_key, 6);
  if (c) MSCmd::login(c->id.pub_key, pw);
  toast("Room", "Logging in...", -1);
}
static void login_cb(lv_event_t* e) { (void)e; promptText("Room password (blank for guest)", "", login_done); }

static void resend_cb(lv_event_t* e) {
  uint32_t id = (uint32_t)(uintptr_t) lv_event_get_user_data(e);
  T->resend(id);
  refresh_thread();
}

// leaving a channel or deleting a chat: hold to confirm (it used to ask to type "leave" / "delete")
static void leave_done(void*) {
  uint8_t zero[16] = { 0 };
  MSCmd::setChannel(t_key[0], "", zero);
  T->deleteConversation(1, t_key);
  showPage(P_CHATS);
}
static void clear_done(void*) {
  T->deleteConversation(t_kind, t_key);
  showPage(P_CHATS);
}
static void chan_menu_pick(int i) {
  if (i == 0) scope_pick_channel(t_key[0]);
  else if (i == 1) askHold("Leave this channel?", "Its messages are deleted from this radio and the channel slot is freed. To come back you need its name and key again.", "leave", leave_done, nullptr);
}
static void thread_menu_cb(lv_event_t* e) {
  (void)e;
  if (t_kind == 1) {   // channel: its flood scope, or leave it
    static char r0[64]; static const char* rows[2] = { r0, "Leave this channel" };
    ChannelDetails d; char nm[34], b[56];
    if (!the_mesh.getChannel(t_key[0], d)) return;
    MSScopes::Mode m = MSScopes::channelScope(d.channel.secret, nm, sizeof(nm));
    snprintf(r0, sizeof(r0), "Flood scope: %s", MSScopes::describe(m, nm, b, sizeof(b)));
    pickList(t_name, rows, 2, -1, chan_menu_pick);
  }
  else askHold("Delete this chat?", "Every message in it is deleted from this radio. The contact stays.", "delete", clear_done, nullptr);
}

static void bell_cb(lv_event_t* e) {
  (void)e;
  bool m = toggle_chat_mute(t_kind, t_key);
  toast(t_name, m ? "Muted: no banners, still counted as unread" : "Unmuted", -1);
  refresh_thread();
}
// ------------------------------------------------------------------ message details sheet
// Long-press > Details: everything known about how the message travelled. Incoming: route, hops, the path with
// repeater names, SNR, RSSI, size. Sent DM: status, round trip, tries, the route used. Sent channel post: every repeat
// heard (which repeater, how many hops, SNR, RSSI, how long after sending).
static lv_obj_t* d_sheet = nullptr;
static void d_close() { if (d_sheet) { lv_obj_delete(d_sheet); d_sheet = nullptr; } }
// name for a path hash (1-3 bytes of a public key); "?" when no contact matches, "(n match)" when several do
static void hop_name(const uint8_t* h, int sz, char* out, size_t n) {
  int hits = 0; char first[24] = "";
  for (int i = 0; i < the_mesh.getNumContacts(); i++) {
    ContactInfo c;
    if (!the_mesh.getContactByIdx(i, c) || memcmp(c.id.pub_key, h, sz) != 0) continue;
    if (!hits) strncpy(first, c.name, sizeof(first) - 1);
    hits++;
  }
  char hex[8]; int k = 0; for (int i = 0; i < sz && i < 3; i++) k += snprintf(hex + k, sizeof(hex) - k, "%02X", h[i]);
  if (!hits) {   // not a contact: MeshSonar's repeater list for the region (cached on the radio) often knows it
    const MSMapNet::Rpt* rp = MSMapNet::rpts();
    for (int i = 0; rp && i < MSMapNet::rptCount() && sz <= 4; i++) if (memcmp(rp[i].key, h, sz) == 0 && rp[i].name[0]) { snprintf(out, n, "%s %s", hex, rp[i].name); return; }
    snprintf(out, n, "%s (not in your contacts)", hex);
  }
  else if (hits == 1) snprintf(out, n, "%s %s", hex, first);
  else snprintf(out, n, "%s %s (+%d)", hex, first, hits - 1);
}
static void d_row(lv_obj_t* c, const char* k, const char* v, uint32_t col = C_TEXT) {
  lv_obj_t* r = box(c, LV_PCT(100), LV_SIZE_CONTENT, NONE);
  flex(r, LV_FLEX_FLOW_COLUMN, 0, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  label(r, &ms_font_11, C_MUTED, k);
  lv_obj_t* l = label(r, &ms_font_13, col, v);
  lv_obj_set_width(l, LV_PCT(100)); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
}
static void d_when(char* out, size_t n, uint32_t t) {
  time_t tt = t; struct tm lt; localtime_r(&tt, &lt); strftime(out, n, "%a %b %d, %H:%M:%S", &lt);
}
static void d_path(char* out, size_t n, uint8_t path_len, const uint8_t* path, bool incoming) {
  int cnt = path_len & 63, sz = (path_len >> 6) + 1, k = 0; out[0] = 0;
  for (int i = 0; i < cnt && k < (int)n - 40; i++) {
    char nm[40]; hop_name(&path[i * sz], sz, nm, sizeof(nm));
    k += snprintf(out + k, n - k, "%s%s", i ? "\n> " : "", nm);
  }
  if (incoming && cnt) snprintf(out + k, n - k, "\n> this radio");
}
static void show_details(const MSMessage* m) {
  d_close();
  const MSMsgX* x = T->msgX(m->id);
  bool out = m->kind == MK_DM_OUT || m->kind == MK_CH_OUT || m->kind == MK_CLI_OUT;
  d_sheet = box(lv_layer_top(), SW, SH, NONE);
  lv_obj_set_style_bg_color(d_sheet, lv_color_black(), 0); lv_obj_set_style_bg_opa(d_sheet, LV_OPA_60, 0);
  lv_obj_add_flag(d_sheet, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_t* pnl = box(d_sheet, SW - 12, SH - 12, C_SURF_HI, 12);
  lv_obj_center(pnl);
  lv_obj_set_style_pad_all(pnl, 8, 0);
  flex(pnl, LV_FLEX_FLOW_COLUMN, 6, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  lv_obj_t* hd = box(pnl, LV_PCT(100), 30, NONE);
  lv_obj_t* tl = label(hd, &ms_font_13, C_ACCENT, out ? "Sent message" : "Received message");
  lv_obj_align(tl, LV_ALIGN_LEFT_MID, 0, 0);
  lv_obj_t* cb = button(hd, 40, 30, C_SURF_HST, C_TEXT, LV_SYMBOL_CLOSE, [](lv_event_t*) { d_close(); }, nullptr);
  lv_obj_align(cb, LV_ALIGN_RIGHT_MID, 0, 0);
  lv_obj_t* c = box(pnl, LV_PCT(100), LV_SIZE_CONTENT, NONE);
  lv_obj_set_flex_grow(c, 1);
  lv_obj_set_height(c, SH - 12 - 16 - 36);
  lv_obj_add_flag(c, LV_OBJ_FLAG_SCROLLABLE); lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);   // clickable: drags must land on it to scroll
  lv_obj_set_scroll_dir(c, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(c, LV_SCROLLBAR_MODE_AUTO);
  flex(c, LV_FLEX_FLOW_COLUMN, 6, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  char v[400], w[48];
  lv_obj_t* tx = label(c, &ms_font_13, C_TEXT, m->text);
  lv_obj_set_width(tx, LV_PCT(100)); lv_label_set_long_mode(tx, LV_LABEL_LONG_WRAP);
  d_when(w, sizeof(w), m->ts);
  if (!out) {
    if (m->sender[0]) { snprintf(v, sizeof(v), "%s in %s", m->sender, m->peer); d_row(c, "From", v); }
    else d_row(c, "From", m->peer);
    d_row(c, "Received", w);
    const char* rt = x ? (x->route == 2 ? "Direct (a stored route)" : x->route == 1 ? "Flood (passed on by every repeater)" : "Unknown") : "Unknown";
    d_row(c, "Route", rt);
    if (m->hops == 0) d_row(c, "Hops", "0: heard straight from the sender");
    else { snprintf(v, sizeof(v), "%d repeater%s between the sender and you", m->hops, m->hops == 1 ? "" : "s"); d_row(c, "Hops", v); }
    if (x && x->path_len != 0xFF && (x->path_len & 63)) { d_path(v, sizeof(v), x->path_len, x->path, true); d_row(c, "Path (first repeater first)", v); }
    if (x) snprintf(v, sizeof(v), "SNR %+.1f dB · RSSI %d dBm", m->snr4 / 4.0f, x->rssi);
    else snprintf(v, sizeof(v), "SNR %+.1f dB", m->snr4 / 4.0f);
    d_row(c, "Signal of the last hop", v);
    if (x && x->len) { snprintf(v, sizeof(v), "%d bytes", x->len); d_row(c, "Packet size", v); }
  } else {
    d_row(c, m->kind == MK_CH_OUT ? "Channel" : "To", m->peer);
    d_row(c, "Sent", w);
    if (m->kind == MK_CH_OUT) {
      if (m->status == MS_FAILED) d_row(c, "Status", "Not sent", C_DANGER);
      else if (m->status == MS_HEARD) {
        int best = m->snr4;
        if (x && x->nrep) { best = -128; for (int i = 0; i < x->nrep && i < MSX_REPS; i++) if (x->rep[i].snr4 > best) best = x->rep[i].snr4; }
        snprintf(v, sizeof(v), "Heard %d repeat%s · best SNR %+.1f dB", m->hops, m->hops == 1 ? "" : "s", best / 4.0f); d_row(c, "Status", v, C_GOOD);
      }
      else d_row(c, "Status", "Sent by flood · no repeat heard yet");
      d_row(c, "Route", "Flood (every repeater that hears it passes it on)");
      { ChannelDetails cd; char nm[34], sb[64];
        if (the_mesh.getChannel(m->key[0], cd) && cd.name[0]) { MSScopes::Mode sm = MSScopes::channelScope(cd.channel.secret, nm, sizeof(nm));
          d_row(c, "Scope (now)", MSScopes::describe(sm, nm, sb, sizeof(sb))); } }
      if (x && x->nrep) {
        int k = 0, nr = x->nrep < MSX_REPS ? x->nrep : MSX_REPS;
        for (int i = 0; i < nr && k < (int)sizeof(v) - 80; i++) {
          const MSRepeat& r = x->rep[i]; char nm[40];
          if (r.hops) hop_name(r.hop, r.hsz, nm, sizeof(nm)); else snprintf(nm, sizeof(nm), "no path");
          k += snprintf(v + k, sizeof(v) - k, "%s%s\n   %d hop%s · SNR %+.1f · %d dBm · +%.1f s", i ? "\n" : "", nm, r.hops, r.hops == 1 ? "" : "s",
                        r.snr4 / 4.0f, r.rssi, r.dt100 / 10.0f);
        }
        if (x->nrep > MSX_REPS) snprintf(v + k, sizeof(v) - k, "\n+ %d more", x->nrep - MSX_REPS);
        d_row(c, "Repeaters heard passing it on", v);
      } else if (m->status == MS_HEARD) d_row(c, "Repeaters heard passing it on", "Not kept for this message (sent before this update)");
    } else {
      const char* st = m->status == MS_DELIVERED ? "Delivered" : m->status == MS_FAILED ? "Not delivered" :
                       m->status == MS_SENT_DIRECT ? "Sent direct, waiting for the reply" : m->status == MS_SENT_FLOOD ? "Sent by flood, waiting for the reply" : "Sending";
      if (m->status == MS_DELIVERED) { snprintf(v, sizeof(v), "%s · round trip %.1f s", st, m->timeout_ms / 1000.0f); d_row(c, "Status", v, C_GOOD); }
      else d_row(c, "Status", st, m->status == MS_FAILED ? C_DANGER : C_TEXT);
      { MSRetry::Cycle cy = MSRetry::unpack(m->flags);
        if (MSRetry::tries(cy) == 0) snprintf(v, sizeof(v), "%d", m->attempt + 1);   // sent before 0.4
        else if (cy.no_auto) snprintf(v, sizeof(v), "%d direct, %d flood · auto-retry off (1 try)", cy.direct, cy.flood);
        else snprintf(v, sizeof(v), "%d direct, %d flood · auto-retry: up to %d direct, then %d flood", cy.direct, cy.flood, MSRetry::MAX_DIRECT, MSRetry::MAX_FLOOD);
        d_row(c, "Tries", v);
        if (m->status == MS_SENT_DIRECT || m->status == MS_SENT_FLOOD) {
          int32_t left = (int32_t)(m->sent_ms + m->timeout_ms - millis());
          if (left > 0) { snprintf(v, sizeof(v), "%.0f s (then %s)", left / 1000.0f,
                                   MSRetry::next(cy, the_mesh.lookupContactByPubKey(m->key, 6) && the_mesh.lookupContactByPubKey(m->key, 6)->out_path_len != OUT_PATH_UNKNOWN) == MSRetry::P_FAIL ? "Not delivered" : "the next try"); d_row(c, "Waiting for the ACK", v); }
        } }
      if (x && x->route == 2) {
        if (x->path_len != 0xFF && (x->path_len & 63)) { d_path(v, sizeof(v), x->path_len, x->path, false); d_row(c, "Route: direct, by these repeaters", v); }
        else d_row(c, "Route", "Direct (no repeaters: the contact is in range)");
      } else if (x && x->route == 1) d_row(c, "Route", "Flood (no stored route, or the last try)");
      if (m->status == MS_DELIVERED && m->hops) { snprintf(v, sizeof(v), "%d", m->hops); d_row(c, "Hops", v); }
    }
  }
}

// Long-press any message: a small menu (Reply, Copy to message, Resend, Details) instead of one hidden gesture.
static uint32_t menu_id = 0;
static void menu_close() { if (t_menu) { lv_obj_delete(t_menu); t_menu = nullptr; } }
static const MSMessage* msg_by_id(uint32_t id) {
  for (int i = T->messageCount() - 1; i >= 0; i--) { const MSMessage* m = T->message(i); if (m->id == id) return m; }
  return nullptr;
}
static void menu_btn(lv_event_t* e) {
  int act = (int)(intptr_t) lv_event_get_user_data(e);
  const MSMessage* m = msg_by_id(menu_id);
  menu_close();
  if (!m) return;
  if (act == 0) {   // reply: "@[name] " the way the MeshCore apps write mentions
    char pre[40]; snprintf(pre, sizeof(pre), "@[%s] ", m->sender[0] ? m->sender : m->peer);
    compose_open_with(t_name, pre);
  } else if (act == 1) {
    compose_open_with(t_name, m->text);
  } else if (act == 2) {
    T->resend(m->id); refresh_thread();
  } else {
    show_details(m);
  }
}
static void msg_hold_cb(lv_event_t* e) {
  menu_id = (uint32_t)(uintptr_t) lv_event_get_user_data(e);
  const MSMessage* m = msg_by_id(menu_id);
  if (!m) return;
  menu_close();
  bool out = m->kind == MK_DM_OUT || m->kind == MK_CH_OUT || m->kind == MK_CLI_OUT;
  t_menu = box(lv_layer_top(), SW, SH, NONE);
  lv_obj_set_style_bg_color(t_menu, lv_color_black(), 0); lv_obj_set_style_bg_opa(t_menu, LV_OPA_50, 0);
  lv_obj_add_flag(t_menu, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(t_menu, [](lv_event_t* ev) { if (lv_event_get_target_obj(ev) == t_menu) menu_close(); }, LV_EVENT_CLICKED, nullptr);
  lv_obj_t* c = box(t_menu, SW - 40, LV_SIZE_CONTENT, C_SURF_HI, 12);
  lv_obj_center(c);
  lv_obj_set_style_pad_all(c, 8, 0);
  flex(c, LV_FLEX_FLOW_COLUMN, 6, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER);
  lv_obj_t* t = label(c, &ms_font_11, C_MUTED, m->text);
  lv_obj_set_width(t, SW - 56); lv_label_set_long_mode(t, LV_LABEL_LONG_DOT); lv_obj_set_height(t, 28);
  int bw = SW - 56;
  if (!out && (t_kind == 1 || m->kind == MK_ROOM_IN)) button(c, bw, 34, C_ACCENT, C_ON_ACCENT, LV_SYMBOL_EDIT " Reply", menu_btn, (void*)0);
  button(c, bw, 34, C_SURF_HST, C_TEXT, LV_SYMBOL_COPY " Copy to message", menu_btn, (void*)1);
  if (out && m->status == MS_FAILED && m->kind == MK_DM_OUT) button(c, bw, 34, C_SURF_HST, C_TEXT, LV_SYMBOL_REFRESH " Send again", menu_btn, (void*)2);
  button(c, bw, 34, C_SURF_HST, C_TEXT, LV_SYMBOL_LIST " Details", menu_btn, (void*)3);
}

void build_thread() {
  share_picker_close();   // an open picker was sized for the old orientation
  d_close();
  lv_obj_t* p = pages[P_THREAD] = make_page(true);
  lv_obj_t* h = header(p, "", thread_back, nullptr, &t_title, &t_sub);
  lv_obj_t* mb = button(h, 36, 30, C_SURF, C_MUTED, LV_SYMBOL_TRASH, thread_menu_cb, nullptr);
  lv_obj_align(mb, LV_ALIGN_RIGHT_MID, -2, 0);
  lv_obj_t* ib = button(h, 36, 30, C_SURF, C_MUTED, LV_SYMBOL_LIST, thread_info, nullptr);
  lv_obj_align(ib, LV_ALIGN_RIGHT_MID, -40, 0);
  t_bell = button(h, 36, 30, C_SURF, C_MUTED, LV_SYMBOL_BELL, bell_cb, nullptr);
  lv_obj_align(t_bell, LV_ALIGN_RIGHT_MID, -78, 0);
  lv_obj_set_width(lv_obj_get_child(h, 1), SW - 168);

  t_list = scroll_list(p, SW, FH() - 34 - 42);
  lv_obj_set_pos(t_list, 0, 34);
  lv_obj_set_style_pad_all(t_list, 6, 0);
  lv_obj_set_style_pad_row(t_list, 5, 0);

  t_bar = box(p, SW, 42, C_SURF);
  lv_obj_set_pos(t_bar, 0, FH() - 42);
  // left of the field: share a contact card (chats) or ping (a repeater's thread)
  t_extra = button(t_bar, 40, 34, C_SURF_HI, C_TEXT, LV_SYMBOL_PLUS, extra_cb, nullptr);
  lv_obj_set_style_radius(t_extra, 17, 0);
  lv_obj_align(t_extra, LV_ALIGN_LEFT_MID, 6, 0);
  lv_obj_t* field = button(t_bar, SW - 106, 34, C_SURF_HI, C_MUTED, nullptr, compose_cb, nullptr);
  lv_obj_set_style_radius(field, 17, 0);
  lv_obj_align(field, LV_ALIGN_LEFT_MID, 50, 0);
  lv_obj_t* fl = t_field_lbl = label(field, &ms_font_13, C_MUTED, "Message");
  lv_obj_align(fl, LV_ALIGN_LEFT_MID, 12, 0);
  lv_obj_t* send = button(t_bar, 46, 34, C_ACCENT, C_ON_ACCENT, LV_SYMBOL_EDIT, compose_cb, nullptr);
  lv_obj_set_style_radius(send, 17, 0);
  lv_obj_align(send, LV_ALIGN_RIGHT_MID, -6, 0);
  t_login = button(t_bar, SW - 12, 34, C_ACCENT, C_ON_ACCENT, LV_SYMBOL_KEYBOARD "  Log in to this room", login_cb, nullptr);
  lv_obj_align(t_login, LV_ALIGN_CENTER, 0, 0);
  lv_obj_add_flag(t_login, LV_OBJ_FLAG_HIDDEN);
}

// a DM still being tried: "direct 2/3" (tries on the stored route), "flood 1/2" (after the route was forgotten, or no
// route), "sent direct" / "sent by flood" with Auto-retry DMs off (one try)
static void dm_try_text(const MSMessage* m, char* out, size_t n) {
  MSRetry::Cycle cy = MSRetry::unpack(m->flags);
  bool flood = m->status == MS_SENT_FLOOD;
  if (cy.no_auto || MSRetry::tries(cy) == 0) snprintf(out, n, "sent %s", flood ? "by flood" : "direct");
  else if (flood) snprintf(out, n, "flood %d/%d", cy.flood, MSRetry::MAX_FLOOD);
  else snprintf(out, n, "direct %d/%d", cy.direct, MSRetry::MAX_DIRECT);
}

static const char* status_text(const MSMessage* m, char* buf, size_t n) {
  char clk[8]; fmt_clock(clk, sizeof(clk), m->ts);
  switch (m->status) {
    case MS_SENDING: snprintf(buf, n, "%s · sending", clk); break;
    case MS_SENT_FLOOD: case MS_SENT_DIRECT:
      if (m->kind == MK_CH_OUT) { snprintf(buf, n, "%s · sent · no repeat heard yet", clk); break; }
      if (m->kind == MK_DM_OUT) { char tr[24]; dm_try_text(m, tr, sizeof(tr)); snprintf(buf, n, "%s · %s", clk, tr); break; }
      snprintf(buf, n, "%s · sent %s", clk, m->status == MS_SENT_FLOOD ? "by flood" : "direct"); break;
    case MS_HEARD: snprintf(buf, n, "%s · heard %d repeat%s", clk, m->hops, m->hops == 1 ? "" : "s"); break;
    case MS_DELIVERED: snprintf(buf, n, "%s · delivered %.1f s", clk, m->timeout_ms / 1000.0f); break;
    default: snprintf(buf, n, "%s · not delivered · tap to resend", clk); break;
  }
  return buf;
}

void refresh_thread() {
  lv_label_set_text(t_title, t_name);
  bool room = false;
  if (t_kind == 0) {
    ContactInfo* c = the_mesh.lookupContactByPubKey(t_key, 6);
    room = c && c->type == ADV_TYPE_ROOM;
    char sub[64];
    bool admin = false;
    if (!c) snprintf(sub, sizeof(sub), "Not in contacts");
    else if (c->type == ADV_TYPE_REPEATER)
      snprintf(sub, sizeof(sub), "Repeater · %s", MSCmd::loggedIn(t_key, &admin) && admin ? "commands go to its admin console" : "log in as admin for commands");
    else if (c->out_path_len != 0xFF) snprintf(sub, sizeof(sub), "%s · direct path, %d hops", room ? "Room" : "Direct", c->out_path_len & 63);
    else snprintf(sub, sizeof(sub), "%s · no path yet, sends by flood", room ? "Room" : "Direct");
    lv_label_set_text(t_sub, sub);
  } else {
    ChannelDetails d; char nm[34];
    MSScopes::Mode m = the_mesh.getChannel(t_key[0], d) ? MSScopes::channelScope(d.channel.secret, nm, sizeof(nm)) : MSScopes::CH_DEFAULT;
    if (m == MSScopes::CH_NAMED) lv_label_set_text_fmt(t_sub, "Channel · scope %s", nm);
    else if (m == MSScopes::CH_NONE) lv_label_set_text(t_sub, "Channel · no scope");
    else lv_label_set_text(t_sub, "Channel");
  }
  bool muted = chat_muted(t_kind, t_key);
  lv_label_set_text(lv_obj_get_child(t_bell, 0), muted ? LV_SYMBOL_MUTE : LV_SYMBOL_BELL);
  lv_obj_set_style_text_color(lv_obj_get_child(t_bell, 0), C(muted ? C_BEACON : C_MUTED), 0);
  bool rpt = thread_is_repeater();
  bool pinging = rpt && ping_active(t_key);
  lv_label_set_text(lv_obj_get_child(t_extra, 0), rpt ? (pinging ? "..." : LV_SYMBOL_LOOP) : LV_SYMBOL_PLUS);
  lv_obj_set_style_bg_color(t_extra, C(rpt ? C_ACCENT_CT : C_SURF_HI), 0);
  lv_label_set_text(t_field_lbl, rpt ? "Command, e.g. ver" : "Message");
  bool need_login = room && !MSCmd::loggedIn(t_key);
  if (need_login) lv_obj_remove_flag(t_login, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(t_login, LV_OBJ_FLAG_HIDDEN);

  T->markRead(t_kind, t_key);
  lv_obj_clean(t_list);
  int shown = 0, bw = SW * 78 / 100;
  uint32_t last_day = 0;
  // where the "N new" line goes: before the first of the last t_unread_open incoming messages
  int in_total = 0, in_seen = 0;
  lv_obj_t* new_line = nullptr;
  if (t_unread_open > 0)
    for (int i = 0; i < T->messageCount(); i++) {
      const MSMessage* m = T->message(i);
      if (m->flags & 1) continue;
      bool in = t_kind == 0 ? ((m->kind == MK_DM_IN || m->kind == MK_ROOM_IN) && memcmp(m->key, t_key, 6) == 0) : (m->kind == MK_CH_IN && m->key[0] == t_key[0]);
      if (in) in_total++;
    }
  for (int i = 0; i < T->messageCount(); i++) {
    const MSMessage* m = T->message(i);
    if (m->flags & 1) continue;
    bool mine;
    if (t_kind == 0) {
      bool ok = m->kind == MK_DM_IN || m->kind == MK_DM_OUT || m->kind == MK_ROOM_IN || m->kind == MK_CLI_IN || m->kind == MK_CLI_OUT || m->kind == MK_NOTE;
      if (!ok || memcmp(m->key, t_key, 6) != 0) continue;
      mine = m->kind == MK_DM_OUT || m->kind == MK_CLI_OUT;
    }
    else { if ((m->kind != MK_CH_IN && m->kind != MK_CH_OUT) || m->key[0] != t_key[0]) continue; mine = m->kind == MK_CH_OUT; }
    // day separator
    if (m->ts > 1700000000UL) {
      time_t tt = m->ts; struct tm lt; localtime_r(&tt, &lt);
      uint32_t day = (lt.tm_year * 400) + lt.tm_yday;
      if (day != last_day) {
        last_day = day;
        char d[32]; strftime(d, sizeof(d), "%a %b %d", &lt);
        lv_obj_t* sep = label(t_list, &ms_font_11, C_MUTED, d);
        lv_obj_set_width(sep, SW - 12); lv_obj_set_style_text_align(sep, LV_TEXT_ALIGN_CENTER, 0);
      }
    }
    if (m->kind == MK_NOTE) {   // a line from this radio (ping result), centred
      lv_obj_t* nb = box(t_list, SW - 12, LV_SIZE_CONTENT, C_SURF, 8);
      lv_obj_set_style_pad_all(nb, 6, 0);
      lv_obj_set_style_border_color(nb, C(C_ACCENT_CT), 0); lv_obj_set_style_border_width(nb, 1, 0);
      char clk[8]; fmt_clock(clk, sizeof(clk), m->ts);
      char line[200]; snprintf(line, sizeof(line), "%s  %s", clk, m->text);
      lv_obj_t* nl = label(nb, &ms_font_11, C_TEXT, line);
      lv_obj_set_width(nl, SW - 24); lv_label_set_long_mode(nl, LV_LABEL_LONG_WRAP);
      shown++;
      continue;
    }
    if (!mine && (m->kind == MK_DM_IN || m->kind == MK_ROOM_IN || m->kind == MK_CH_IN) && t_unread_open > 0 && ++in_seen == in_total - t_unread_open + 1) {
      new_line = box(t_list, SW - 12, 16, NONE);
      lv_obj_t* ln = box(new_line, SW - 12, 1, C_ACCENT); lv_obj_center(ln);
      lv_obj_t* nl = label(new_line, &ms_font_11, C_ACCENT, "");
      lv_label_set_text_fmt(nl, " %d new ", t_unread_open);
      lv_obj_set_style_bg_color(nl, C(C_BG), 0); lv_obj_set_style_bg_opa(nl, LV_OPA_COVER, 0);
      lv_obj_center(nl);
    }
    lv_obj_t* rowb = box(t_list, SW - 12, LV_SIZE_CONTENT, NONE);
    flex(rowb, LV_FLEX_FLOW_ROW, 0, mine ? LV_FLEX_ALIGN_END : LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_t* b = box(rowb, LV_SIZE_CONTENT, LV_SIZE_CONTENT, mine ? C_ACCENT_CT : C_SURF_HI, 10);
    lv_obj_set_style_max_width(b, bw, 0);
    lv_obj_set_style_pad_hor(b, 8, 0);
    lv_obj_set_style_pad_ver(b, 5, 0);
    flex(b, LV_FLEX_FLOW_COLUMN, 1, LV_FLEX_ALIGN_START, mine ? LV_FLEX_ALIGN_END : LV_FLEX_ALIGN_START);
    if (!mine && (t_kind == 1 || m->kind == MK_ROOM_IN) && m->sender[0]) label(b, &ms_font_11, C_BEACON, m->sender);   // channel or room author
    bool is_card = (m->kind == MK_DM_IN || m->kind == MK_DM_OUT || m->kind == MK_CH_IN || m->kind == MK_CH_OUT || m->kind == MK_ROOM_IN) && card_render(b, m, mine, bw);
    if (!is_card) {
      char cli[172];
      if (m->kind == MK_CLI_OUT) snprintf(cli, sizeof(cli), "> %s", m->text);
      lv_obj_t* tx = label(b, &ms_font_13, C_TEXT, m->kind == MK_CLI_OUT ? cli : m->text);
      lv_obj_set_style_max_width(tx, bw - 16, 0);
      lv_label_set_long_mode(tx, LV_LABEL_LONG_WRAP);
    }
    char meta[64];
    if (m->kind == MK_CLI_OUT) { char clk[8], st[40]; fmt_clock(clk, sizeof(clk), m->ts); cli_state(m, st, sizeof(st)); snprintf(meta, sizeof(meta), "%s · command · %s", clk, st); }
    else if (m->kind == MK_CLI_IN) { char clk[8]; fmt_clock(clk, sizeof(clk), m->ts); snprintf(meta, sizeof(meta), "%s · reply · %.1f dB", clk, m->snr4 / 4.0f); }
    else if (mine) status_text(m, meta, sizeof(meta));
    else { char clk[8]; fmt_clock(clk, sizeof(clk), m->ts); snprintf(meta, sizeof(meta), "%s · %.1f dB · %d hop%s", clk, m->snr4 / 4.0f, m->hops, m->hops == 1 ? "" : "s"); }
    uint32_t mc = m->kind == MK_CLI_OUT ? (m->status == MS_FAILED ? C_DANGER : C_ON_ACCENT_CT) : mine ? (m->status == MS_FAILED ? C_DANGER : (m->status == MS_DELIVERED ? C_ON_ACCENT_CT : C_BEACON)) : C_MUTED;
    label(b, &ms_font_11, mc, meta);
    if (!mine && notify_is_mention(m->text)) {   // you were mentioned: make it stand out
      lv_obj_set_style_border_color(b, C(C_ACCENT), 0); lv_obj_set_style_border_width(b, 2, 0);
    }
    if (m->kind != MK_CLI_IN && m->kind != MK_CLI_OUT) {
      lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
      lv_obj_add_flag(b, LV_OBJ_FLAG_EVENT_BUBBLE);   // a drag on a bubble still scrolls the list
      lv_obj_add_event_cb(b, msg_hold_cb, LV_EVENT_LONG_PRESSED, (void*)(uintptr_t)m->id);
    }
    if (mine && m->status == MS_FAILED && m->kind == MK_DM_OUT) {
      pressable(b);
      lv_obj_add_event_cb(b, resend_cb, LV_EVENT_CLICKED, (void*)(uintptr_t)m->id);
    }
    shown++;
  }
  if (shown == 0) {
    lv_obj_t* l = label(t_list, &ms_font_13, C_MUTED, need_login ? "Log in to read and post in this room." : rpt ? "Tap the round arrows to ping this repeater, or type a command (log in as admin first)." : "No messages yet. Tap Message to write one. Hold a message later for reply, copy and details.");
    lv_obj_set_width(l, SW - 12); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
  }
  lv_obj_update_layout(t_list);
  if (t_scroll_unread && new_line) { lv_obj_scroll_to_view(new_line, LV_ANIM_OFF); t_scroll_unread = false; }
  else lv_obj_scroll_to_y(t_list, LV_COORD_MAX, LV_ANIM_OFF);
}

// ------------------------------------------------------------------ new chat: contacts, join channels
// the New chat list keeps only what it shows (~60 bytes a contact, not a whole ContactInfo copy: ~45 KB less PSRAM)
struct NcItem { uint8_t key[PUB_KEY_SIZE]; char name[32]; uint8_t type; bool fav; bool path; uint32_t lastmod; };
static NcItem* nc_cache = nullptr; static int nc_n = 0;

static void nc_contact_cb(lv_event_t* e) {
  int i = (int)(intptr_t) lv_event_get_user_data(e);
  if (i < 0 || i >= nc_n) return;
  open_thread(0, nc_cache[i].key, nc_cache[i].name);
}

static int free_channel_slot() {
  for (int i = 0; i < MAX_GROUP_CHANNELS; i++) { ChannelDetails d; if (!the_mesh.getChannel(i, d) || d.name[0] == 0) return i; }
  return -1;
}

static void join_hashtag_done(const char* typed) {
  char name[32];
  const char* t = typed; while (*t == ' ') t++;
  if (!*t) return;
  snprintf(name, sizeof(name), "%s%s", *t == '#' ? "" : "#", t);
  for (char* c = name; *c; c++) if (*c == ' ') *c = '-';
  // MeshCore hashtag channel: key = first 16 bytes of SHA-256 of the name with its '#' (same as the MeshSonar server)
  uint8_t digest[32];
  SHA256 sha; sha.update(name, strlen(name)); sha.finalize(digest, 32);
  int slot = free_channel_slot();
  if (slot < 0) { toast("Channels", "No free channel slot (40 used)", -1); return; }
  MSCmd::setChannel(slot, name, digest);
  uint8_t key[6] = { (uint8_t)slot, 0, 0, 0, 0, 0 };
  toast("Channel joined", name, -1);
  open_thread(1, key, name);
}
static void join_cb(lv_event_t* e) { (void)e; promptText("Hashtag channel to join, e.g. columbus", "#", join_hashtag_done); }

static char pc_name[32];
static void private_key_done(const char* hex) {
  uint8_t key[16];
  int n = 0;
  for (const char* p = hex; *p && n < 16; ) {
    while (*p == ' ' || *p == ':' || *p == '-') p++;
    if (!p[0] || !p[1]) break;
    char b[3] = { p[0], p[1], 0 };
    char* end; long v = strtol(b, &end, 16);
    if (end != b + 2) { toast("Channels", "The key must be 32 hex characters", -1); return; }
    key[n++] = (uint8_t)v; p += 2;
  }
  if (n != 16) { toast("Channels", "The key must be 32 hex characters", -1); return; }
  int slot = free_channel_slot();
  if (slot < 0) { toast("Channels", "No free channel slot (40 used)", -1); return; }
  MSCmd::setChannel(slot, pc_name, key);
  uint8_t k[6] = { (uint8_t)slot, 0, 0, 0, 0, 0 };
  open_thread(1, k, pc_name);
}
static void private_name_done(const char* name) {
  if (!*name) return;
  strncpy(pc_name, name, sizeof(pc_name) - 1);
  promptText("Channel key (32 hex characters)", "", private_key_done);
}
static void private_cb(lv_event_t* e) { (void)e; promptText("Private channel name", "", private_name_done); }
static void nc_back(lv_event_t* e) { (void)e; showPage(P_CHATS); }

void build_newchat() {
  lv_obj_t* p = pages[P_NEWCHAT] = make_page(true);
  header(p, "New chat", nc_back, nullptr, nullptr, nullptr);
  nc_list = scroll_list(p, SW, FH() - 34);
  lv_obj_set_pos(nc_list, 0, 34);
  if (!nc_cache) nc_cache = (NcItem*) heap_caps_calloc(MAX_CONTACTS, sizeof(NcItem), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

void refresh_newchat() {
  lv_obj_clean(nc_list);
  lv_obj_t* r1 = list_row(nc_list, "#", C_ACCENT_CT, C_ON_ACCENT_CT, "Join a hashtag channel", "Public #name channels, e.g. #columbus", nullptr);
  lv_obj_add_event_cb(r1, join_cb, LV_EVENT_CLICKED, nullptr);
  lv_obj_t* r2 = list_row(nc_list, LV_SYMBOL_EYE_CLOSE, C_SURF_HI, C_TEXT, "Add a private channel", "Name and the 32-character key", nullptr);
  lv_obj_add_event_cb(r2, private_cb, LV_EVENT_CLICKED, nullptr);
  lv_obj_t* cap = label(nc_list, &ms_font_11, C_MUTED, "Message a contact");
  lv_obj_set_style_pad_all(cap, 8, 0);
  nc_n = 0;
  ContactsIterator it = the_mesh.startContactsIterator();
  ContactInfo c;
  while (nc_cache && nc_n < MAX_CONTACTS && it.hasNext(&the_mesh, c)) if (c.type == ADV_TYPE_CHAT || c.type == ADV_TYPE_ROOM) {
    NcItem& x = nc_cache[nc_n++];
    memcpy(x.key, c.id.pub_key, PUB_KEY_SIZE); strncpy(x.name, c.name, sizeof(x.name) - 1); x.name[sizeof(x.name) - 1] = 0;
    x.type = c.type; x.fav = c.isFav(); x.path = c.out_path_len != 0xFF; x.lastmod = c.lastmod;
  }
  for (int i = 1; i < nc_n; i++)   // favourites first, then by name
    for (int j = i; j > 0; j--) {
      NcItem& a = nc_cache[j - 1]; NcItem& b = nc_cache[j];
      bool swap = (b.fav && !a.fav) || (b.fav == a.fav && strcasecmp(b.name, a.name) < 0);
      if (!swap) break;
      NcItem t = a; a = b; b = t;
    }
  int shown = nc_n < 60 ? nc_n : 60;
  for (int i = 0; i < shown; i++) {
    NcItem& ci = nc_cache[i];
    char tg[4], sub[48], age[12];
    if (ci.type == ADV_TYPE_ROOM) snprintf(tg, sizeof(tg), "RM"); else snprintf(tg, sizeof(tg), "%c%c", ci.name[0] ? ci.name[0] : '?', ci.name[1] && ci.name[1] != ' ' ? ci.name[1] : ' ');
    fmt_age(age, sizeof(age), ci.lastmod);
    snprintf(sub, sizeof(sub), "%s%s · %s", ci.fav ? LV_SYMBOL_OK " " : "", type_name(ci.type), ci.path ? "path known" : "no path");
    lv_obj_t* r = list_row(nc_list, tg, C_SURF_HST, ci.type == ADV_TYPE_ROOM ? C_ACCENT : C_TEXT, ci.name, sub, age);
    lv_obj_add_event_cb(r, nc_contact_cb, LV_EVENT_CLICKED, (void*)(intptr_t)i);
  }
  if (nc_n == 0) { lv_obj_t* l = label(nc_list, &ms_font_13, C_MUTED, "No contacts yet. They appear when their adverts are heard."); lv_obj_set_width(l, SW - 20); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP); lv_obj_set_style_pad_all(l, 10, 0); }
}

}  // namespace MSUI
