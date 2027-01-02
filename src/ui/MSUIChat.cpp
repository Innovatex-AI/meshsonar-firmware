// Chats: conversation list (filters, unread counts), the thread (bubbles, delivery, resend, rooms) and starting new chats
// (message a contact, join a #hashtag channel, add a private channel).
#include "MSBig.h"
#include "MSUIPriv.h"
#include "MSReact.h"
#include "MSCmd.h"
#include "MSRetry.h"
#include "MSIcons.h"
#include "MSScopes.h"
#include "MSMapNet.h"
#ifdef MS_TDECK_UI
#include "MSKit.h"
#include "MSUIPeople.h"
#include "MSUIFocus.h"
#endif
#include <esp_heap_caps.h>
#include <SHA256.h>
#include <Preferences.h>
#include <algorithm>
#include <helpers/AdvertDataHelpers.h>

namespace MSUI {
#ifdef MS_TDECK_UI
#define SHOWN(c) person_name((c).id.pub_key, (c).name)   // the nickname first
#else
#define SHOWN(c) (c).name
#endif

// ------------------------------------------------------------------ state
static int t_kind = 0;            // 0 = contact (DM or room), 1 = channel
static uint8_t t_key[6];
static char t_name[32];

static lv_obj_t *t_title, *t_sub, *t_list, *t_bar, *t_login, *t_bell, *t_person, *t_extra;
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
// The view goes to the newest message when the chat opens and after you send; otherwise a refresh (an ACK, a repeat
// heard, a retry, a message in another chat) keeps the place you scrolled back to (before 2.3 every refresh jumped down).
static bool t_to_bottom = true, t_to_top = false;
// A bubble costs 2 to 3 KB of memory, and a busy channel can hold all 300 messages: drawing them all used up the memory
// and restarted the radio (V4, 2026-12-24). So the list shows T_WINDOW messages; "Older messages" and "Newer messages"
// move the window.
static const int T_WINDOW = 50, T_STEP = 46;   // a step keeps a few messages in view on both sides
static int t_newer = 0;                          // messages after the window
static int t_win = T_WINDOW; static bool t_left_bottom = true; static int32_t t_left_y = 0;
static int w_total = 0, w_n = 0; static uint32_t w_first = 0, w_last = 0; static bool w_ordered = true;   // what is drawn, for the console

// One draft per chat (before 2.3 one shared field: text left in one chat turned up in the next). Kept in RAM until sent;
// the 12 most recently used chats keep theirs.
struct ThreadDraft { uint8_t kind; uint8_t key[6]; char text[164]; uint32_t used; };
static const int T_DRAFTS = 12;
static ThreadDraft* t_drafts = nullptr;   // in PSRAM: 2 KB of internal memory is what a network job waits for
static uint32_t t_draft_clock = 0;
static ThreadDraft* draft_slot(bool create) {
  if (!t_drafts) {
    if (!create) return nullptr;
    t_drafts = (ThreadDraft*) heap_caps_calloc(T_DRAFTS, sizeof(ThreadDraft), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!t_drafts) return nullptr;
  }
  ThreadDraft* oldest = &t_drafts[0];
  for (int i = 0; i < T_DRAFTS; i++) {
    ThreadDraft& d = t_drafts[i];
    if (d.used && d.kind == t_kind && (t_kind == 1 ? d.key[0] == t_key[0] : memcmp(d.key, t_key, 6) == 0)) return &d;
    if (d.used < oldest->used) oldest = &d;
  }
  if (!create) return nullptr;
  memset(oldest, 0, sizeof(*oldest));
  oldest->kind = (uint8_t)t_kind; memcpy(oldest->key, t_key, 6);
  return oldest;
}
const char* thread_draft() { ThreadDraft* d = draft_slot(false); return d ? d->text : ""; }
void thread_draft_save(const char* text) {
  bool empty = !text || !*text;
  ThreadDraft* d = draft_slot(!empty);
  if (!d) return;
  if (empty) { d->used = 0; d->text[0] = 0; return; }
  utf8_copy(d->text, text, sizeof(d->text));
  d->used = ++t_draft_clock;
}

// Longest text this chat takes, in bytes (MeshCore MAX_TEXT_LEN 160). A channel post goes out as "<your name>: <text>",
// so the name and ": " come off, as on the phone (ChatService.maxTextBytes).
int thread_max_bytes() {
  if (t_kind == 1) {
    int n = (int)strlen(T->prefs()->node_name);
    return 160 - (n == 0 ? 32 : n) - 2;
  }
  return 160;
}
static lv_obj_t* t_menu = nullptr;

bool thread_is_open(int kind, const uint8_t* key) {
  if (cur_page != P_THREAD || kind != t_kind) return false;
  return kind == 1 ? key[0] == t_key[0] : memcmp(key, t_key, 6) == 0;
}

void open_thread(int kind, const uint8_t* key, const char* name) {
  if (kind == 0) {   // a repeater or sensor has no chat: its page
    ContactInfo* c = the_mesh.lookupContactByPubKey(key, 6);
    if (c && (c->type == ADV_TYPE_REPEATER || c->type == ADV_TYPE_SENSOR)) { open_contact(key); return; }
  }
  t_kind = kind; memcpy(t_key, key, 6);
  strncpy(t_name, name ? name : "", sizeof(t_name) - 1); t_name[sizeof(t_name) - 1] = 0;
  t_unread_open = T->unreadFor(kind, key);
  t_scroll_unread = t_unread_open > 0;
  t_to_bottom = true; t_to_top = false;
  t_newer = t_unread_open > T_STEP ? t_unread_open - T_STEP : 0;   // start at the first unread one
  T->markRead(kind, key);
  showPage(P_THREAD);
}

bool thread_last_rx(int8_t& snr4, uint8_t& hops) {
  for (int i = T->messageCount() - 1; i >= 0; i--) {
    const MSMessage* m = T->message(i);
    if (m->flags & 1) continue;
    bool in = t_kind == 0 ? ((m->kind == MK_DM_IN || m->kind == MK_ROOM_IN) && memcmp(m->key, t_key, 6) == 0)
                          : (m->kind == MK_CH_IN && m->key[0] == t_key[0] && UITask::chanCurrent(m));
    if (!in) continue;
    snr4 = m->snr4; hops = m->hops;
    return true;
  }
  return false;
}

// False when the radio refused it at once (no such contact or channel any more, no room in the radio's queue): the
// compose field then keeps the text.
bool thread_send_text(const char* text) {
  t_to_bottom = true; t_newer = 0;
#ifdef MS_TDECK_UI
  if (t_kind == 0 && first_message(t_key, text)) return true;   // somebody just added: our advert goes first
#endif
  return t_kind == 0 ? T->sendDM(t_key, text) : T->sendChannel(t_key[0], text);
}

// ------------------------------------------------------------------ conversation list
#ifndef MS_TDECK_UI
static void conv_cb(lv_event_t* e) {
  MSConv* c = (MSConv*) lv_event_get_user_data(e);
  if (lv_event_get_code(e) == LV_EVENT_LONG_PRESSED) {   // long-press: mark read
    T->markRead(c->kind, c->key);
    list_dirty = true;
    return;
  }
  open_thread(c->kind, c->key, c->name);
}

#endif
#ifndef MS_TDECK_UI
static void filter_cb(lv_event_t* e) { c_filter = (int)(intptr_t) lv_event_get_user_data(e); refresh_chats(); }
#ifdef MS_TOUCH_SHARES_LCD_RESET
static lv_obj_t *c_readall = nullptr, *c_readall_reach = nullptr;
#endif
static void readall_cb(lv_event_t* e) { (void)e; T->markAllRead(); refresh_chats(); }
static void new_cb(lv_event_t* e) { (void)e; showPage(P_NEWCHAT); }
#endif

static const MSMessage* msg_by_id(uint32_t id);
static const char* msg_shown(const MSMessage* m);
static void rc_each(uint32_t id, void (*f)(void* u, const char* emoji, const char* people, int count), void* u);

// width of one line of text in a font (used to give one-line labels a fixed width, so LONG_DOT cuts them)
static int text_w(const lv_font_t* f, const char* t) {
  lv_point_t p; lv_text_get_size(&p, t, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
  return p.x;
}
// a one-line label cut with dots at max_w (never wraps, never overflows)
static lv_obj_t* line_label(lv_obj_t* parent, const lv_font_t* f, uint32_t col, const char* t, int max_w) {
  lv_obj_t* l = label(parent, f, col, t);
  int w = text_w(f, t) + 2;
  lv_obj_set_size(l, w < max_w ? w : (max_w > 8 ? max_w : 8), lv_font_get_line_height(f));
  lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
  return l;
}

// The small line of a message goes on in a second line, from the last "at" on, where it is wider than w: nothing is cut off
static void break_at(char* t, const char* at, int w) {
  if (text_w(&ms_font_11, t) <= w) return;
  char* d = nullptr;
  for (char* k = t; (k = strstr(k, at)); k++) d = k;
  if (d) { *d = '\n'; memmove(d + 1, d + 4, strlen(d + 4) + 1); }
}

// The delivery state of one of your own messages, from the real state UITask keeps: MSMessage::status (sent, delivered
// by ACK, heard repeated, failed), the MSRetry cycle packed in MSMessage::flags (tries on the stored route and floods)
// and, for channel posts, MSMessage::hops (repeats heard). icon/col: the list preview and the thread's state line.
static void out_state(const MSMessage* m, const char*& icon, uint32_t& col, char* txt, size_t n) {
  char clk[12]; fmt_clock_ampm(clk, sizeof(clk), msWhen(m));
  icon = MSI_CHECK; col = C_MUTED;
  if (m->kind == MK_CH_OUT) {
    if (m->status == MS_FAILED) { icon = MSI_ALERT; col = C_DANGER; snprintf(txt, n, "Not sent · %s", clk); }
    else if (m->status == MS_HEARD) { icon = MSI_CHECKS; col = C_GOOD; snprintf(txt, n, "Heard by %d · %s", m->hops, clk); }
    else if (m->status == MS_SENDING) { icon = MSI_REFRESH; snprintf(txt, n, "Sending · %s", clk); }
    else snprintf(txt, n, "Sent · no repeat heard yet · %s", clk);
    return;
  }
  switch (m->status) {
    case MS_DELIVERED:
      icon = MSI_CHECKS; col = C_GOOD;
      if (m->timeout_ms) snprintf(txt, n, "Delivered · %s · %.1f s", clk, m->timeout_ms / 1000.0f);
      else snprintf(txt, n, "Delivered · %s", clk);
      break;
    case MS_FAILED: icon = MSI_ALERT; col = C_DANGER; snprintf(txt, n, "Not delivered · " MS_TAP_L " to resend"); break;
    case MS_SENDING: icon = MSI_REFRESH; snprintf(txt, n, "Sending · %s", clk); break;
    default: {   // out, waiting for the ACK: the first try, or MSRetry working through its tries
      MSRetry::Cycle cy = MSRetry::unpack(m->flags);
      bool flood = m->status == MS_SENT_FLOOD;
      // "try 3 of 8", as the phone app's "Waiting for confirmation (try 3 of 8)"
      if (cy.no_auto || MSRetry::tries(cy) <= 1) snprintf(txt, n, "Sent %s · waiting · %s", flood ? "by flood" : "direct", clk);
      else {
        icon = MSI_REFRESH; col = C_AREA_RADIO;
        snprintf(txt, n, "Try %d of %d · %s", MSRetry::tries(cy), MSRetry::maxTries(cy, strlen(m->text)), flood ? "by flood" : "direct");
      }
    }
  }
}

#ifndef MS_TDECK_UI
// round badge: channel "#" blue, person purple, room purple (people), repeater amber
static lv_obj_t* conv_badge(lv_obj_t* parent, int kind, const ContactInfo* ci, int size) {
  if (kind == 1) {
    lv_obj_t* b = icon_badge(parent, "", C_AREA_CHATS, size);
    lv_obj_t* l = lv_obj_get_child(b, 0);
    lv_obj_set_style_text_font(l, &ms_font_15b, 0);
    lv_label_set_text(l, "#");
    lv_obj_center(l);
    return b;
  }
  if (ci && ci->type == ADV_TYPE_REPEATER) return icon_badge(parent, MSI_TOWER, C_AREA_RADIO, size);
  if (ci && ci->type == ADV_TYPE_ROOM) return icon_badge(parent, MSI_NODES, C_AREA_NODES, size);
  return icon_badge(parent, MSI_USER, C_AREA_NODES, size);
}

void build_chats() {
  lv_obj_t* p = pages[P_CHATS] = make_page(false);
  const int top = KEYSZ(34, 30);
  lv_obj_t* h = box(p, SW, top, C_BG);
  lv_obj_t* row = box(h, SW - 46, top, NONE);
  lv_obj_set_pos(row, 4, 0);
  flex(row, LV_FLEX_FLOW_ROW, 4, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER);
  lv_obj_add_flag(row, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(row, LV_DIR_HOR);
  lv_obj_set_scrollbar_mode(row, LV_SCROLLBAR_MODE_OFF);
  static const char* names[5] = { "All", "Unread", "Not replied", "Direct", "Channels" };
  for (int i = 0; i < 5; i++) {
    c_chip[i] = button(row, LV_SIZE_CONTENT, 24, C_SURF_HI, C_MUTED, names[i], filter_cb, (void*)(intptr_t)i);
    lv_obj_set_style_pad_hor(c_chip[i], 9, 0);
    lv_obj_set_style_radius(c_chip[i], 12, 0);
  }
  lv_obj_add_flag(c_chip[2], LV_OBJ_FLAG_HIDDEN);   // "Not replied": no companion app has it, and it hid the Direct / Channels chips (2.1.0)
  // mark everything read
  lv_obj_t* ra = button(h, KEYSZ(36, 32), KEYSZ(28, 24), C_SURF_HI, C_MUTED, MSI_CHECKS, readall_cb, nullptr);
  lv_obj_set_style_text_font(lv_obj_get_child(ra, 0), &ms_icons_14, 0);
  lv_obj_set_style_radius(ra, 14, 0);
  lv_obj_align(ra, LV_ALIGN_RIGHT_MID, -4, 0);
  const int bar = KEYSZ(40, 30);
  c_list = scroll_list(p, SW, CH() - top - bar);
  lv_obj_set_pos(c_list, 0, top);
#ifdef MS_TOUCH_SHARES_LCD_RESET
  // V4-R8: near the upper right corner the panel reads a finger too low, on the first chat. The whole corner belongs to
  // the button, and both are there only while something is unread (tester, 2026-12-27)
  c_readall = ra;
  c_readall_reach = corner_reach(p, ra, top + 14);
  lv_obj_set_x(c_readall_reach, SW - 58);
#endif
  // "New message": solid in the Chats blue (v2 look), always reachable under the list
  const int half = (SW - 22) / 2;   // "Add channel" has its own button: nobody found it behind "New message"
  lv_obj_t* nb = box(p, half, KEYSZ(32, 24), C_AREA_CHATS, 16);
  lv_obj_set_style_bg_opa(nb, LV_OPA_COVER, 0);
  lv_obj_set_style_border_color(nb, C(C_AREA_CHATS), 0);
  lv_obj_set_style_border_opa(nb, LV_OPA_60, 0);
  lv_obj_set_style_border_width(nb, 1, 0);
  lv_obj_set_pos(nb, 8, CH() - bar + KEYSZ(4, 3));
  pressable(nb);
  lv_obj_set_style_bg_opa(nb, LV_OPA_70, LV_STATE_PRESSED);
  lv_obj_add_event_cb(nb, new_cb, LV_EVENT_CLICKED, nullptr);
  lv_obj_t* in = box(nb, LV_SIZE_CONTENT, LV_SIZE_CONTENT, NONE);
  flex(in, LV_FLEX_FLOW_ROW, 6, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_center(in);
  label(in, &ms_icons_14, C_ON_ACCENT, MSI_CHATS);
  label(in, &ms_font_13, C_ON_ACCENT, lv_text_get_width("New message", 11, &ms_font_13, 0) + 30 > half ? "Message" : "New message");   // upright screen: half is 109 px
  lv_obj_t* ab = box(p, half, KEYSZ(32, 24), C_SURF_HI, 16);
  lv_obj_set_style_bg_opa(ab, LV_OPA_COVER, 0);
  lv_obj_set_pos(ab, 14 + half, CH() - bar + KEYSZ(4, 3));
  pressable(ab);
  lv_obj_add_event_cb(ab, new_cb, LV_EVENT_CLICKED, nullptr);   // the sheet starts with "Join a #channel" and "Add a private channel"
  lv_obj_t* al = label(ab, &ms_font_13, C_TEXT, lv_text_get_width("# Add channel", 13, &ms_font_13, 0) + 12 > half ? "# Channel" : "# Add channel");
  lv_obj_center(al);
}

void refresh_chats() {
  for (int i = 0; i < 5; i++) {
    lv_obj_set_style_bg_color(c_chip[i], C(i == c_filter ? C_AREA_CHATS : C_SURF_HI), 0);   // the tab's colour (v2 look)
    lv_obj_set_style_text_color(lv_obj_get_child(c_chip[i], 0), C(i == c_filter ? C_ON_ACCENT : C_MUTED), 0);
  }
  conv_n = T->conversations(convs, 40, true);
#ifdef MS_TOUCH_SHARES_LCD_RESET
  bool any = false;
  for (int i = 0; i < conv_n; i++) any |= convs[i].unread > 0;
  for (lv_obj_t* o : { c_readall, c_readall_reach }) if (any) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
#endif
  lv_obj_clean(c_list);
  const int lh13 = lv_font_get_line_height(&ms_font_13), lh11 = lv_font_get_line_height(&ms_font_11);
  const int RH = KEYSZ(46, lh13 + lh11 + 7), X0 = KEYSZ(46, 42), PAD = KEYSZ(5, 3);
  int shown = 0;
  for (int i = 0; i < conv_n; i++) {
    MSConv& c = convs[i];
    if (c_filter == 1 && c.unread == 0) continue;
    if (c_filter == 2 && !c.awaiting_reply) continue;
    if (c_filter == 3 && c.kind != 0) continue;
    if (c_filter == 4 && c.kind != 1) continue;
    ContactInfo* ci = c.kind == 0 ? the_mesh.lookupContactByPubKey(c.key, 6) : nullptr;
    lv_obj_t* r = box(c_list, SW, RH, NONE);
    pressable(r);
    lv_obj_set_style_border_side(r, LV_BORDER_SIDE_BOTTOM, 0);   // hairline between rows
    lv_obj_set_style_border_color(r, C(C_OUTLINE_V), 0);
    lv_obj_set_style_border_opa(r, LV_OPA_50, 0);
    lv_obj_set_style_border_width(r, 1, 0);
    lv_obj_add_event_cb(r, conv_cb, LV_EVENT_CLICKED, &convs[i]);
    lv_obj_add_event_cb(r, conv_cb, LV_EVENT_LONG_PRESSED, &convs[i]);
    lv_obj_t* bd = conv_badge(r, c.kind, ci, KEYSZ(30, 26));
    lv_obj_align(bd, LV_ALIGN_LEFT_MID, 8, 0);
    // top line: name, age on the right (teal when there is something unread)
    char age[12] = "";
    if (c.ts) fmt_age(age, sizeof(age), c.ts);
    int aw = 0;
    if (age[0]) {
      lv_obj_t* al = label(r, &ms_font_11, c.unread ? C_ACCENT : C_MUTED, age);
      lv_obj_align(al, LV_ALIGN_TOP_RIGHT, -8, PAD + 1 + (lh13 - lh11) / 2);
      aw = text_w(&ms_font_11, age) + 6;
    }
    lv_obj_t* nm = line_label(r, &ms_font_13, C_TEXT, c.name, SW - X0 - 8 - aw);
    lv_obj_set_pos(nm, X0, PAD);
    // bottom line: delivery icon (your own last message), preview, unread pill
    int pill_w = 0;
    if (c.unread > 0) {
      char nb[6]; snprintf(nb, sizeof(nb), "%d", c.unread > 99 ? 99 : c.unread);
      pill_w = text_w(&ms_font_11, nb) + 12; if (pill_w < 18) pill_w = 18;
      lv_obj_t* b = box(r, pill_w, 17, C_ACCENT, 9);
      lv_obj_t* bl = label(b, &ms_font_11, C_ON_ACCENT, nb);
      lv_obj_center(bl);
      lv_obj_align(b, LV_ALIGN_BOTTOM_RIGHT, -8, -PAD);
      pill_w += 6;
    }
    int x = X0;
    const char* prev = c.last;
    const MSMessage* lm = c.last_mine && c.last_id ? msg_by_id(c.last_id) : nullptr;
    if (lm) {
      const char* ic; uint32_t col; char st[64];
      out_state(lm, ic, col, st, sizeof(st));
      lv_obj_t* il = label(r, &ms_icons_14, col, ic);
      lv_obj_set_pos(il, x, RH - PAD - 15);
      x += 17;
      if (!strncmp(prev, "You: ", 5)) prev += 5;   // the icon says it is yours
    }
    lv_obj_t* pv = label(r, &ms_font_11, C_MUTED, prev);
    lv_obj_set_size(pv, SW - x - 8 - pill_w, lh11);
    lv_label_set_long_mode(pv, LV_LABEL_LONG_DOT);
    lv_obj_set_pos(pv, x, RH - PAD - lh11 - (15 - lh11) / 2);
    shown++;
  }
  if (shown == 0) {
    lv_obj_t* l = label(c_list, &ms_font_13, C_MUTED, c_filter == 1 ? "No unread messages." : c_filter == 2 ? "Nothing waiting for your reply." : "No chats yet. " MS_TAP " New message to write to a contact or join a channel.");
    lv_obj_set_width(l, SW - 20); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP); lv_obj_set_style_pad_all(l, 10, 0);
  }
}

#else
// ------------------------------------------------------------------ the list on the T-Deck: six chats in view, everything else in a hold
static lv_obj_t *cv_chips = nullptr;
static const char* const CV_N[6] = { "All", "Unread", "Favorites", "People", "Channels", "Rooms" };
struct CvKey { uint8_t kind, key[6]; };
static CvKey pins[16]; static int pin_n = -1;
static CvKey cv_sel; static char cv_name[32];
static struct { bool on; CvKey k; uint32_t last; } cv_gone;   // deleted on the screen, Undo still possible
static bool cv_same(const CvKey& a, int kind, const uint8_t* k) { return (a.kind == 1) == (kind == 1) && (kind == 1 ? a.key[0] == k[0] : !memcmp(a.key, k, 6)); }
static void pins_load() {
  if (pin_n >= 0) return;
  pin_n = 0; Preferences p; if (!p.begin("msui", true)) return;
  size_t n = p.getBytesLength("pins"); if (n && n <= sizeof(pins) && n % sizeof(CvKey) == 0) { p.getBytes("pins", pins, n); pin_n = n / sizeof(CvKey); }
  p.end();
}
static int pin_at(int kind, const uint8_t* k) { pins_load(); for (int i = 0; i < pin_n; i++) if (cv_same(pins[i], kind, k)) return i; return -1; }
static void pin_flip(int kind, const uint8_t* k) {
  int i = pin_at(kind, k);
  if (i >= 0) { memmove(&pins[i], &pins[i + 1], (pin_n - i - 1) * sizeof(CvKey)); pin_n--; }
  else if (pin_n >= 16) { toast("Pin", "16 chats are pinned already", -1); return; }
  else { pins[pin_n].kind = kind; memcpy(pins[pin_n++].key, k, 6); }
  Preferences p; if (p.begin("msui", false)) { if (pin_n) p.putBytes("pins", pins, pin_n * sizeof(CvKey)); else p.remove("pins"); p.end(); }
}
static uint32_t cv_last(const CvKey& k) { MSConv* c = convs; int n = T->conversations(c, 40, true); for (int i = 0; i < n; i++) if (cv_same(k, c[i].kind, c[i].key)) return c[i].last_id; return 0; }
static void cv_delete() {
  kit_undo_flush();
  cv_gone.on = true; cv_gone.k = cv_sel; cv_gone.last = cv_last(cv_sel);
  char t[56]; snprintf(t, sizeof(t), "%s deleted", cv_name);
  kit_undo(t, 10, [](void*) {
    cv_gone.on = false; list_dirty = true;
    if (cv_last(cv_gone.k) != cv_gone.last) { toast("Chat kept", "A new message came in meanwhile", -1); return; }
    T->deleteConversation(cv_gone.k.kind, cv_gone.k.key);
  }, [](void*) { cv_gone.on = false; list_dirty = true; }, nullptr);
  list_dirty = true;
}
static void leave_done(void*);
static void cv_pick(int i) {
  const uint8_t* k = cv_sel.key; int kind = cv_sel.kind;
  switch (i) {
    case 0: pin_flip(kind, k); break;
    case 1: { bool m = toggle_chat_mute(kind, k); toast(cv_name, m ? "Muted: no banners, still counted as unread" : "Unmuted", -1); break; }
    case 2: T->markRead(kind, k); break;
    case 3: open_contact(k); return;
    case 4: scope_pick_channel(k[0]); return;
    case 5: cv_delete(); break;
    case 6:
      t_kind = 1; memcpy(t_key, k, 6); strlcpy(t_name, cv_name, sizeof(t_name));
      askHold("Leave this channel?", "Its messages are deleted from this radio and the channel slot is freed. To come back you need its name and key again.", "leave", leave_done, nullptr); return;
  }
  list_dirty = true; if (cur_page == P_CHATS) refresh_chats();
}
static void conv_cb(lv_event_t* e) {
  int i = (int)(intptr_t) lv_event_get_user_data(e); if (i < 0 || i >= conv_n) return;
  MSConv& c = convs[i];
  if (lv_event_get_code(e) != LV_EVENT_LONG_PRESSED) { open_thread(c.kind, c.key, c.name); return; }
  if (lv_indev_t* d = lv_indev_active()) lv_indev_wait_release(d);   // the end of a hold is not a tap
  cv_sel.kind = c.kind; memcpy(cv_sel.key, c.key, 6); strlcpy(cv_name, c.name, sizeof(cv_name));
  KAct A[7]; int n = 0;
  A[n++] = { 0, MSI_STAR, pin_at(c.kind, c.key) >= 0 ? "Unpin" : "Pin to top", K_NORMAL };
  A[n++] = { 1, MSI_BELL, chat_muted(c.kind, c.key) ? "Unmute" : "Mute", K_NORMAL };
  if (c.unread) A[n++] = { 2, MSI_CHECKS, "Mark read", K_NORMAL };
  if (c.kind != 1) A[n++] = { 3, MSI_USER, "Contact", K_NORMAL }; else A[n++] = { 4, MSI_FLOOD, "Flood scope", K_NORMAL };
  A[n++] = { 5, LV_SYMBOL_TRASH, "Delete messages", K_DANGER };
  if (c.kind == 1) A[n++] = { 6, LV_SYMBOL_CLOSE, "Leave channel", K_DANGER };
  kit_sheet(c.name, nullptr, A, n, cv_pick);
}
static void join_cb(lv_event_t* e); static void private_cb(lv_event_t* e);
static void cv_plus(lv_event_t*) {
  bool any = false; for (int i = 0; i < conv_n; i++) any |= convs[i].unread > 0;
  KAct A[5] = { { 0, MSI_CHATS, "New message", K_MAIN }, { 1, LV_SYMBOL_PLUS, "Join a #channel", K_NORMAL }, { 2, MSI_LOCK, "Private channel", K_NORMAL }, { 3, MSI_USER, "Add contact", K_NORMAL }, { 4, MSI_CHECKS, "Mark all read", K_NORMAL } };
  kit_sheet("New", nullptr, A, any ? 5 : 4, [](int i) {
    if (i == 0) showPage(P_NEWCHAT); else if (i == 1) join_cb(nullptr); else if (i == 2) private_cb(nullptr); else if (i == 3) add_contact_sheet(); else { T->markAllRead(); refresh_chats(); }
  });
}
void build_chats() {
  lv_obj_t* p = pages[P_CHATS] = make_page(false);
  lv_obj_t* b = kit_bar(p, SW, "", false);
  kit_bar_btn(b, LV_SYMBOL_PLUS, K_MAIN, cv_plus);
  cv_chips = kit_chips(b, SW - 38, CV_N, 6, c_filter, [](int i) { c_filter = i; refresh_chats(); lv_obj_scroll_to_y(c_list, 0, LV_ANIM_OFF); }); lv_obj_set_pos(cv_chips, 0, -1);
  c_list = scroll_list(p, SW, CH() - 30); lv_obj_set_pos(c_list, 0, 30);
}
static void cv_row(int i) {
  MSConv& c = convs[i]; char age[12] = ""; if (c.ts) fmt_age(age, sizeof(age), c.ts);
  ContactInfo* ci = c.kind != 1 ? the_mesh.lookupContactByPubKey(c.key, 6) : nullptr;
  bool room = ci && ci->type == ADV_TYPE_ROOM, mute = chat_muted(c.kind, c.key);
  const MSMessage* lm = c.last_mine && c.last_id ? msg_by_id(c.last_id) : nullptr;
  const char* prev = c.last; if (lm && !strncmp(prev, "You: ", 5)) prev += 5;
  lv_obj_t* r = kit_row(c_list, c.kind == 1 ? "#" : room ? MSI_NODES : MSI_USER, c.kind == 1 ? C_AREA_CHATS : C_AREA_NODES, c.name, prev[0] ? prev : " ", age, conv_cb, (void*)(intptr_t)i);
  lv_obj_add_event_cb(r, conv_cb, LV_EVENT_LONG_PRESSED, (void*)(intptr_t)i);
  if (pin_at(c.kind, c.key) >= 0) { lv_obj_set_style_bg_color(r, C(C_SURF), 0); lv_obj_set_style_bg_opa(r, LV_OPA_COVER, 0); }
  lv_obj_t *t = kit_row_title(r), *s = kit_row_sub(r), *v = kit_row_right(r);
  lbl_color(v, c.unread ? C_ACCENT : C_MUTED);
  if (mute) { lv_obj_t* m = label(r, &ms_font_13, C_MUTED, LV_SYMBOL_MUTE); lv_obj_align(m, LV_ALIGN_TOP_RIGHT, -(text_w(&ms_font_11, age) + 14), lv_obj_get_style_y(t, 0)); lv_obj_set_width(t, lv_obj_get_style_width(t, 0) - 18); }
  if (lv_obj_has_flag(s, LV_OBJ_FLAG_HIDDEN)) return;
  int sw = lv_obj_get_style_width(s, 0);
  if (c.unread > 0) {
    char nb[8]; snprintf(nb, sizeof(nb), c.unread > 99 ? "99+" : "%d", c.unread); int w = LV_MAX(18, text_w(&ms_font_11, nb) + 10);
    lv_obj_t* b = box(r, w, 15, mute ? C_SURF_HST : C_ACCENT, 7); lv_obj_center(label(b, &ms_font_11, mute ? C_TEXT : C_ON_ACCENT, nb));
    lv_obj_align(b, LV_ALIGN_BOTTOM_RIGHT, -8, -1); sw -= w + 5; lbl_color(s, C_TEXT);
  }
  if (lm) {   // yours: how far it got
    const char* ic; uint32_t col; char st[72]; out_state(lm, ic, col, st, sizeof(st));
    int x = lv_obj_get_style_x(s, 0), y = lv_obj_get_style_y(s, 0);
    lv_obj_set_pos(label(r, &ms_icons_14, col, ic), x, y); lv_obj_set_pos(s, x + 17, y); sw -= 17;
  }
  lv_obj_set_width(s, sw);
}
void refresh_chats() {
  kit_chips_set(cv_chips, c_filter);
  conv_n = T->conversations(convs, 40, true);
  int un = 0; for (int i = 0; i < conv_n; i++) un += convs[i].unread;
  char t[24]; snprintf(t, sizeof(t), un ? "Unread %d" : "Unread", un); kit_chips_text(cv_chips, 1, t);
  int y = lv_obj_get_scroll_y(c_list); lv_obj_clean(c_list);
  kit_row_fit(look_.row == 2 ? 0 : LV_MAX((CH() - 30) / 6, lv_font_get_line_height(&ms_font_13) + lv_font_get_line_height(&ms_font_11)));   // six in view, five with large text
  int shown = 0;
  for (int pass = 0; pass < 2; pass++) for (int i = 0; i < conv_n; i++) {
    MSConv& c = convs[i]; bool pin = pin_at(c.kind, c.key) >= 0; if (pin != (pass == 0)) continue;
    if (cv_gone.on && cv_same(cv_gone.k, c.kind, c.key)) continue;
    ContactInfo* ci = c.kind != 1 ? the_mesh.lookupContactByPubKey(c.key, 6) : nullptr; bool room = ci && ci->type == ADV_TYPE_ROOM;
    if ((c_filter == 1 && !c.unread) || (c_filter == 2 && !pin && !(ci && ci->isFav())) || (c_filter == 3 && (c.kind == 1 || room)) || (c_filter == 4 && c.kind != 1) || (c_filter == 5 && !room)) continue;
    cv_row(i); shown++;
  }
  kit_row_fit(0);
  if (!shown) {
    if (c_filter == 1) kit_empty(c_list, "All read", "New messages show here.");
    else if (c_filter == 2) kit_empty(c_list, "No favorites yet", "Hold a chat and choose Pin to top, or mark a contact as a favorite.");
    else if (c_filter == 5) kit_empty(c_list, "No rooms yet", "Open a room server in Contacts and log in.");
    else kit_empty(c_list, "No chats yet", "Write to a contact, or join a channel like #hiking.", "New message", [](lv_event_t*) { showPage(P_NEWCHAT); });
  }
  lv_obj_update_layout(c_list); lv_obj_scroll_to_y(c_list, y, LV_ANIM_OFF);
}
void chats_next_unread() {   // the newest chat with something unread, other than the open one
  conv_n = T->conversations(convs, 40, false);
  for (int i = 0; i < conv_n; i++) if (convs[i].unread && !thread_is_open(convs[i].kind, convs[i].key)) { MSConv c = convs[i]; open_thread(c.kind, c.key, c.name); return; }
  toast("Chats", "No unread messages", -1);
}
#endif
// ------------------------------------------------------------------ thread
static void thread_back(lv_event_t* e) { (void)e; nav_back(); }   // v2: the back stack
static void thread_info(lv_event_t* e) { (void)e; if (t_kind == 0) open_contact(t_key); }
static void compose_cb(lv_event_t* e) { (void)e; compose_open_for_thread(t_name); }
// declared in MSUIPriv.h; the hardware keyboard opens the thread's compose when typing starts (weak: one definition wins)
__attribute__((weak)) void thread_compose_open() { compose_open_for_thread(t_name); }
static void extra_cb(lv_event_t* e) {
  (void)e;
  share_card_picker(t_kind, t_key);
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
  thread_refresh_soon();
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
// One hop of a path (its hash, 1-3 bytes of a public key) by name, on every page that shows a path: repeaters and rooms in
// the contacts, then MeshSonar's repeater list, then any other contact. "(+n)" when n more have the same hash. No name
// known: the ID and `note`. The name stands alone, as in MeshCore's app (1.41.0: the hash only for unknown repeaters).
void hop_name(const uint8_t* h, int sz, char* out, size_t n, const char* note) {
  char hex[8]; int k = 0; for (int i = 0; i < sz && i < 3; i++) k += snprintf(hex + k, sizeof(hex) - k, "%02X", h[i]);
  auto say = [&](const char* name, int hits) { snprintf(out, n, hits > 1 ? "%s (+%d)" : "%s", name, hits - 1); };
  // the iterator, not getContactByIdx(0..getNumContacts()): MeshCore keeps reserved slots in front of the real contacts, so
  // counting from 0 stopped short and the last contacts were never named (up to 2.4.7)
  char rpt[33] = "", other[33] = ""; int nr = 0, no = 0;
  ContactsIterator it = the_mesh.startContactsIterator(); ContactInfo c;
  while (it.hasNext(&the_mesh, c)) {
    if (memcmp(c.id.pub_key, h, sz) != 0 || !c.name[0]) continue;
    if (c.type == ADV_TYPE_REPEATER || c.type == ADV_TYPE_ROOM) { if (!nr++) snprintf(rpt, sizeof(rpt), "%s", SHOWN(c)); }
    else if (!no++) snprintf(other, sizeof(other), "%s", SHOWN(c));
  }
  if (nr) { say(rpt, nr); return; }
  const MSMapNet::Rpt* rp = MSMapNet::rpts(); const char* first = nullptr; int nl = 0;
  for (int i = 0; rp && i < MSMapNet::rptCount() && sz <= 4; i++) if (memcmp(rp[i].key, h, sz) == 0 && rp[i].name[0] && !nl++) first = rp[i].name;
  if (nl) { say(first, nl); return; }
  if (no) { say(other, no); return; }
  snprintf(out, n, "%s%s%s", hex, note[0] ? " " : "", note);
}
static void d_row(lv_obj_t* c, const char* k, const char* v, uint32_t col = C_TEXT) {
  lv_obj_t* r = box(c, LV_PCT(100), LV_SIZE_CONTENT, NONE);
  flex(r, LV_FLEX_FLOW_COLUMN, 0, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  label(r, &ms_font_11, C_MUTED, k);
  lv_obj_t* l = label(r, &ms_font_13, col, v);
  lv_obj_set_width(l, LV_PCT(100)); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
}
static void d_when(char* out, size_t n, uint32_t t) {
  time_t tt = t; struct tm lt; localtime_r(&tt, &lt); strftime(out, n, (clock_24 ? "%a %b %d, %H:%M:%S" : lt.tm_hour % 12 && lt.tm_hour % 12 < 10 ? "%a %b %d,%l:%M:%S %p" : "%a %b %d, %I:%M:%S %p"), &lt);
}
static void d_path(char* out, size_t n, uint8_t path_len, const uint8_t* path, bool incoming) {
  int cnt = path_len & 63, sz = (path_len >> 6) + 1, k = 0; out[0] = 0;
  for (int i = 0; i < cnt && k < (int)n - 80; i++) {
    char nm[56]; hop_name(&path[i * sz], sz, nm, sizeof(nm));
    k += snprintf(out + k, n - k, "%s%s", i ? "\n> " : "", nm);
  }
  if (incoming && cnt) snprintf(out + k, n - k, "\n> this radio");
}
#ifdef MS_TDECK_UI
static uint32_t menu_id; static void menu_pick(int act);
#endif
static void show_details(const MSMessage* m) {
  d_close();
  const MSMsgX* x = T->msgX(m->id);
  bool out = m->kind == MK_DM_OUT || m->kind == MK_CH_OUT;
  d_sheet = box(lv_layer_top(), DW, SH, NONE);
  lv_obj_set_style_bg_color(d_sheet, lv_color_black(), 0); lv_obj_set_style_bg_opa(d_sheet, LV_OPA_60, 0);
  lv_obj_add_flag(d_sheet, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_t* pnl = box(d_sheet, DW - 12, SH - 12, C_SURF_HI, 12);
  lv_obj_center(pnl);
  lv_obj_set_style_pad_all(pnl, 8, 0);
  flex(pnl, LV_FLEX_FLOW_COLUMN, 6, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  lv_obj_t* hd = box(pnl, LV_PCT(100), 30, NONE);
  lv_obj_t* tl = label(hd, &ms_font_13, C_ACCENT, out ? "Sent message" : "Received message");
  lv_obj_align(tl, LV_ALIGN_LEFT_MID, 0, 0);
  lv_obj_t* cb = button(hd, KEYSZ(40, 32), KEYSZ(30, 24), C_SURF_HST, C_TEXT, LV_SYMBOL_CLOSE, [](lv_event_t*) { d_close(); }, nullptr);
  lv_obj_align(cb, LV_ALIGN_RIGHT_MID, 0, 0);
  lv_obj_t* c = box(pnl, LV_PCT(100), LV_SIZE_CONTENT, NONE);
  lv_obj_set_flex_grow(c, 1);
  lv_obj_set_height(c, SH - 12 - 16 - 36);
  lv_obj_add_flag(c, LV_OBJ_FLAG_SCROLLABLE); lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);   // clickable: drags must land on it to scroll
  lv_obj_set_scroll_dir(c, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(c, LV_SCROLLBAR_MODE_AUTO);
  flex(c, LV_FLEX_FLOW_COLUMN, 6, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  MS_BIG(char, v, [1400]); char w[48];   // a long path: 24 repeaters with full names
  lv_obj_t* tx = label(c, &ms_font_13, C_TEXT, msg_shown(m));
  lv_obj_set_width(tx, LV_PCT(100)); lv_label_set_long_mode(tx, LV_LABEL_LONG_WRAP);
  rc_each(m->id, [](void* u, const char* emoji, const char* people, int) { d_row((lv_obj_t*) u, emoji, people); }, c);
  d_when(w, sizeof(w), msWhen(m));
  // every path it came by; a message from before 2.4.12 has the first one only
  const MSPathCore::Rec* ways = T->paths(m->id);
  if (!ways && !out && x && x->route == 1 && x->path_len != 0xFF && MSPathCore::valid(x->path_len) && (x->path_len & 63) * ((x->path_len >> 6) + 1) <= (int)sizeof(x->path)) {
    static MSPathCore::Rec* one = nullptr;
    if (!one) one = (MSPathCore::Rec*) heap_caps_malloc(sizeof(MSPathCore::Rec), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (one) { memset(one, 0, sizeof(*one)); MSPathCore::add(*one, x->path_len, x->path, m->snr4, x->rssi, 0); ways = one; }
  }
  if (!out) {
    if (m->sender[0]) { snprintf(v, sizeof(v), "%s in %s", m->sender, m->peer); d_row(c, "From", v); }
    else d_row(c, "From", m->peer);
    d_row(c, "Received", w);
    if (ways) paths_list(c, *ways, false, d_close);
    const char* rt = x ? (x->route == 2 ? "Direct (a stored path)" : x->route == 1 ? "Flood (passed on by every repeater)" : "Unknown") : "Unknown";
    d_row(c, "Route", rt);
    if (ways) {}   // the paths say it
    else if (m->hops == 0) d_row(c, "Repeaters", "None: heard straight from the sender");
    else { snprintf(v, sizeof(v), "%d between the sender and you", m->hops); d_row(c, "Repeaters", v); }
    if (!ways && x && x->path_len != 0xFF && (x->path_len & 63)) { d_path(v, sizeof(v), x->path_len, x->path, true); d_row(c, "Path (first repeater first)", v); }
    if (x) snprintf(v, sizeof(v), "SNR %+.1f dB · RSSI %d dBm", m->snr4 / 4.0f, x->rssi);
    else snprintf(v, sizeof(v), "SNR %+.1f dB", m->snr4 / 4.0f);
    d_row(c, "Signal of the last link", v);
    if (x && x->len) { snprintf(v, sizeof(v), "%d bytes", x->len); d_row(c, "Packet size", v); }
  } else {
    d_row(c, m->kind == MK_CH_OUT ? "Channel" : "To", m->peer);
    d_row(c, "Sent", w);
    if (ways) paths_list(c, *ways, true, d_close);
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
      if (!ways && x && x->nrep) {
        int k = 0, nr = x->nrep < MSX_REPS ? x->nrep : MSX_REPS;
        for (int i = 0; i < nr && k < (int)sizeof(v) - 120; i++) {
          const MSRepeat& r = x->rep[i]; char nm[56];
          if (r.hops) hop_name(r.hop, r.hsz, nm, sizeof(nm)); else snprintf(nm, sizeof(nm), "no path");
          k += snprintf(v + k, sizeof(v) - k, "%s%s\n   %d repeater%s · SNR %+.1f · %d dBm · +%.1f s", i ? "\n" : "", nm, r.hops, r.hops == 1 ? "" : "s",
                        r.snr4 / 4.0f, r.rssi, r.dt100 / 10.0f);
        }
        if (x->nrep > MSX_REPS) snprintf(v + k, sizeof(v) - k, "\n+ %d more", x->nrep - MSX_REPS);
        d_row(c, "Repeaters heard passing it on", v);
      } else if (!ways && m->status == MS_HEARD) d_row(c, "Repeaters heard passing it on", "Not kept for this message");
    } else {
      const char* st = m->status == MS_DELIVERED ? "Delivered" : m->status == MS_FAILED ? "Not delivered" :
                       m->status == MS_SENT_DIRECT ? "Sent direct, waiting for the reply" : m->status == MS_SENT_FLOOD ? "Sent by flood, waiting for the reply" : "Sending";
      if (m->status == MS_DELIVERED) { snprintf(v, sizeof(v), "%s · round trip %.1f s", st, m->timeout_ms / 1000.0f); d_row(c, "Status", v, C_GOOD); }
      else d_row(c, "Status", st, m->status == MS_FAILED ? C_DANGER : C_TEXT);
      { MSRetry::Cycle cy = MSRetry::unpack(m->flags);
        if (MSRetry::tries(cy) == 0) snprintf(v, sizeof(v), "%d", m->attempt + 1);   // sent before 0.4
        else if (cy.no_auto) snprintf(v, sizeof(v), "%d · auto-retry off (1 try)", cy.tries);
        else snprintf(v, sizeof(v), "%d of %d", cy.tries, MSRetry::maxTries(cy, strlen(m->text)));
        d_row(c, "Tries", v);
        if (m->status == MS_SENT_DIRECT || m->status == MS_SENT_FLOOD) {
          int32_t left = (int32_t)(m->sent_ms + m->timeout_ms - millis());
          if (left > 0) { snprintf(v, sizeof(v), "%.0f s (then %s)", left / 1000.0f,
                                   MSRetry::next(cy, the_mesh.lookupContactByPubKey(m->key, 6) && the_mesh.lookupContactByPubKey(m->key, 6)->out_path_len != OUT_PATH_UNKNOWN, strlen(m->text)) == MSRetry::P_FAIL ? "Not delivered" : "the next try"); d_row(c, "Waiting for the ACK", v); }
        } }
      if (x && x->route == 2) {
        if (x->path_len != 0xFF && (x->path_len & 63)) { d_path(v, sizeof(v), x->path_len, x->path, false); d_row(c, "Direct, by these repeaters", v); }
        else d_row(c, "Route", "Direct (no repeaters: the contact is in range)");
      } else if (x && x->route == 1) d_row(c, "Route", "Flood (no stored path, or the last try)");
      if (m->status == MS_DELIVERED && m->hops) { snprintf(v, sizeof(v), "%d", m->hops); d_row(c, "Repeaters", v); }
    }
  }
#ifdef MS_TDECK_UI
  if (!out && m->sender[0]) {
    static uint32_t id; id = m->id;
    kit_btn(c, 0, LV_SYMBOL_TRASH, "Delete message", K_DANGER, [](lv_event_t*) { d_close(); menu_id = id; menu_pick(9); });
  }
#endif
}

// Long-press any message: a small menu (Reply, Copy to message, Resend, Details, Delete) instead of one hidden gesture.
#ifndef MS_TDECK_UI
static uint32_t menu_id = 0;
#endif
static void menu_close() { if (t_menu) { lv_obj_delete(t_menu); t_menu = nullptr; } }
static const MSMessage* msg_by_id(uint32_t id) {
  id = T->idNow(id);   // a bubble or menu drawn before the phone's messages were added
  for (int i = T->messageCount() - 1; i >= 0; i--) { const MSMessage* m = T->message(i); if (m->id == id) return m; }
  return nullptr;
}
static uint32_t del_id = 0;
static void del_done(void*) {
  if (T->deleteMessage(del_id)) toast("Message", "Deleted", -1);
  del_id = 0;
  refresh_thread();
}
#ifndef MS_TDECK_UI
static void menu_btn(lv_event_t* e) {
  int act = (int)(intptr_t) lv_event_get_user_data(e);
  const MSMessage* m = msg_by_id(menu_id);
  menu_close();
  if (!m) return;
  if (act == 0) {   // reply: "@[name] " the way the MeshCore apps write mentions
    char pre[40]; snprintf(pre, sizeof(pre), "@[%s] ", m->sender[0] ? m->sender : m->peer);
    compose_open_with(t_name, pre);
  } else if (act == 1) {
    compose_open_with(t_name, msg_shown(m));
  } else if (act == 2) {
    T->resend(m->id); thread_refresh_soon();
  } else if (act == 4) {
    del_id = m->id;
    bool flying = (m->kind == MK_DM_OUT) && (m->status == MS_SENT_FLOOD || m->status == MS_SENT_DIRECT);
    askHold("Delete this message?", flying ? "It is still being sent: the radio stops trying and deletes it here. Whoever already got it keeps their copy."
                                           : "It is deleted from this radio. Whoever else has it keeps their copy.", "delete", del_done, nullptr);
  } else {
    show_details(m);
  }
}
static void msg_hold_cb(lv_event_t* e) {
  menu_id = (uint32_t)(uintptr_t) lv_event_get_user_data(e);
  const MSMessage* m = msg_by_id(menu_id);
  if (!m) return;
  menu_close();
  bool out = m->kind == MK_DM_OUT || m->kind == MK_CH_OUT;
  t_menu = box(lv_layer_top(), DW, SH, NONE);
  lv_obj_set_style_bg_color(t_menu, lv_color_black(), 0); lv_obj_set_style_bg_opa(t_menu, LV_OPA_50, 0);
  lv_obj_add_flag(t_menu, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(t_menu, [](lv_event_t* ev) { if (lv_event_get_target_obj(ev) == t_menu) menu_close(); }, LV_EVENT_CLICKED, nullptr);
  lv_obj_t* c = box(t_menu, DW - 40, LV_SIZE_CONTENT, C_SURF_HI, 12);
  lv_obj_center(c);
  lv_obj_set_style_pad_all(c, 8, 0);
  flex(c, LV_FLEX_FLOW_COLUMN, 6, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER);
  lv_obj_t* t = label(c, &ms_font_11, C_MUTED, msg_shown(m));
  lv_obj_set_width(t, DW - 56); lv_label_set_long_mode(t, LV_LABEL_LONG_DOT); lv_obj_set_height(t, 28);
  int bw = DW - 56;
  if (!out && (t_kind == 1 || m->kind == MK_ROOM_IN)) button(c, bw, KEYSZ(34, 26), C_ACCENT, C_ON_ACCENT, LV_SYMBOL_EDIT " Reply", menu_btn, (void*)0);
  button(c, bw, KEYSZ(34, 26), C_SURF_HST, C_TEXT, LV_SYMBOL_COPY " Copy to message", menu_btn, (void*)1);
  if (out && m->status == MS_FAILED && m->kind == MK_DM_OUT) button(c, bw, KEYSZ(34, 26), C_SURF_HST, C_TEXT, LV_SYMBOL_REFRESH " Send again", menu_btn, (void*)2);
  button(c, bw, KEYSZ(34, 26), C_SURF_HST, C_TEXT, LV_SYMBOL_LIST " Details", menu_btn, (void*)3);
  button(c, bw, KEYSZ(34, 26), C_SURF_HST, C_DANGER, LV_SYMBOL_TRASH " Delete", menu_btn, (void*)4);
}

#else
// a tap or a hold on a message, or a tap on its sender's name
static const MSMessage* menu_msg() { return msg_by_id(menu_id); }
void thread_write(const char* text) { if (cur_page != P_THREAD) return; compose_open_with(t_name, text); }   // in the message field: only you send it
static void draft_join(const char* a, const char* b) { static char t[330]; size_t n = strlen(a); snprintf(t, sizeof(t), "%s%s%s", a, n && *b && a[n - 1] != ' ' ? " " : "", b); compose_open_with(t_name, t); }
static void who_go(int act, const MSMessage* m) {   // what needs the person's key: a channel message has only the name
  static int a; a = act;
  auto go = [](const Who& w) {
    if (a == 0) who_add(w, true); else if (a == 1) { if (is_contact(w.key)) open_contact(w.key); else who_add(w, false); }
    else if (a == 5) { if (w.lat || w.lon) map_show_point(w.lat / 1e6, w.lon / 1e6, person_name(w.key, w.name)); else toast(person_name(w.key, w.name), "No position in their adverts", -1); }
    else ask_block(w.key, w.name);
  };
  Who w; if (!m->sender[0]) { if (who_contact(t_key, w)) go(w); return; }
  who_ask(m->sender, go);
}
static void menu_pick(int act) {
  const MSMessage* m = menu_msg(); if (!m) return;
  char pre[44]; snprintf(pre, sizeof(pre), "@[%s] ", m->sender[0] ? m->sender : m->peer);
  switch (act) {
    case 0: case 1: case 5: case 7: who_go(act, m); break;
    case 2: draft_join(thread_draft(), pre); break;   // at the end of what is being written
    case 3: { static char d[170]; strlcpy(d, thread_draft(), sizeof(d)); draft_join(pre, d); break; }
    case 4: draft_join(thread_draft(), msg_shown(m)); break;
    case 6: show_details(m); break;
    case 8: T->resend(m->id); thread_refresh_soon(); break;
    case 9: {
      del_id = m->id; bool flying = m->kind == MK_DM_OUT && (m->status == MS_SENT_FLOOD || m->status == MS_SENT_DIRECT);
      askHold("Delete this message?", flying ? "It is still being sent: the radio stops trying and deletes it here. Whoever already got it keeps their copy."
                                             : "It is deleted from this radio. Whoever else has it keeps their copy.", "delete", del_done, nullptr); break;
    }
  }
}
static void msg_hold_cb(lv_event_t* e) {
  if (lv_event_get_code(e) == LV_EVENT_LONG_PRESSED) if (lv_indev_t* d = lv_indev_active()) lv_indev_wait_release(d);
  menu_id = (uint32_t)(uintptr_t) lv_event_get_user_data(e);
  const MSMessage* m = menu_msg(); if (!m) return;
  bool out = m->kind == MK_DM_OUT || m->kind == MK_CH_OUT, other = !out && m->sender[0];   // other: somebody in a channel or room
  KAct A[10]; int n = 0; char title[48]; static Who w[2];
  if (out) {
    if (m->kind == MK_CH_OUT || m->status == MS_FAILED || m->status == MS_DELIVERED) A[n++] = { 8, MSI_REFRESH, m->status == MS_FAILED ? "Resend" : "Send again", m->status == MS_FAILED ? K_MAIN : K_NORMAL };
    strcpy(title, "Your message");
  } else if (other) {
    int k = who_local(m->sender, w, 2); bool known = k == 1 && is_contact(w[0].key);
    A[n++] = { 0, MSI_CHATS, "Message", K_MAIN };
    A[n++] = { 1, known ? MSI_USER : LV_SYMBOL_PLUS, known ? "Contact" : "Add contact", known ? K_NORMAL : K_MAIN };
    A[n++] = { 2, MSI_NODES, "Mention", K_NORMAL };
    A[n++] = { 3, LV_SYMBOL_EDIT, "Reply", K_NORMAL };
    if (k != 1 || w[0].lat || w[0].lon) A[n++] = { 5, MSI_MAP, "Show on map", K_NORMAL };
    const char* s = sender_shown(m->sender); if (s != m->sender) snprintf(title, sizeof(title), "%s · %s", s, m->sender); else strlcpy(title, s, sizeof(title));
  } else {
    strlcpy(title, person_name(t_key, m->peer), sizeof(title)); bool pos = who_contact(t_key, w[0]) && (w[0].lat || w[0].lon);
    A[n++] = { 1, MSI_USER, "Contact", K_NORMAL };
    if (pos) A[n++] = { 5, MSI_MAP, "Show on map", K_NORMAL };
  }
  A[n++] = { 4, LV_SYMBOL_COPY, "Copy to message", K_NORMAL };
  A[n++] = { 6, MSI_INFO, "Details", K_NORMAL };
  if (!out) A[n++] = { 7, LV_SYMBOL_CLOSE, "Block", K_DANGER };
  if (!other) A[n++] = { 9, LV_SYMBOL_TRASH, "Delete", K_DANGER };   // for the others it is under Details: eight fit without scrolling
  kit_sheet(title, msg_shown(m), A, n, menu_pick);
}

#endif
// header icon button (14 px Tabler icon)
static lv_obj_t* hdr_btn(lv_obj_t* h, const char* icon, lv_event_cb_t cb, int right) {
  lv_obj_t* b = button(h, KEYSZ(32, 28), KEYSZ(30, 26), C_SURF, C_MUTED, icon, cb, nullptr);
  lv_obj_set_style_text_font(lv_obj_get_child(b, 0), &ms_icons_14, 0);
  lv_obj_set_style_radius(b, 15, 0);
  lv_obj_align(b, LV_ALIGN_RIGHT_MID, -right, 0);
  return b;
}

void build_thread() {
  share_picker_close();   // an open picker was sized for the old orientation
  d_close();
  lv_obj_t* p = pages[P_THREAD] = make_page(true);
  lv_obj_t* h = header(p, "", thread_back, nullptr, &t_title, &t_sub);
  hdr_btn(h, MSI_DOTS, thread_menu_cb, 2);
  t_person = hdr_btn(h, MSI_USER, thread_info, KEYSZ(36, 32));
  t_bell = hdr_btn(h, MSI_BELL, bell_cb, KEYSZ(70, 62));
  lv_obj_set_width(lv_obj_get_child(h, 1), SW - KEYSZ(46 + 106, 38 + 94));

  t_list = scroll_list(p, SW, FH() - 34 - KEYSZ(44, 32));
  lv_obj_set_pos(t_list, 0, 34);
  lv_obj_set_style_pad_all(t_list, 6, 0);
  lv_obj_set_style_pad_row(t_list, 6, 0);

  const int bh = KEYSZ(34, 24), by = KEYSZ(44, 32);   // the controls under the messages, and their bar
  t_bar = box(p, SW, by, C_SURF);
  lv_obj_set_style_border_side(t_bar, LV_BORDER_SIDE_TOP, 0);
  lv_obj_set_style_border_color(t_bar, C(C_OUTLINE_V), 0);
  lv_obj_set_style_border_width(t_bar, 1, 0);
  lv_obj_set_pos(t_bar, 0, FH() - by);
  // left of the field: share a contact card
  t_extra = button(t_bar, 34, bh, C_SURF_HI, C_TEXT, LV_SYMBOL_PLUS, extra_cb, nullptr);
  lv_obj_set_style_radius(t_extra, 17, 0);
  lv_obj_align(t_extra, LV_ALIGN_LEFT_MID, 6, 0);
  // the message box opens the compose keyboard (compose_open_for_thread)
  lv_obj_t* field = button(t_bar, SW - 6 - 34 - 6 - 6 - 40 - 6, bh, C_SURF_HI, C_MUTED, nullptr, compose_cb, nullptr);
  lv_obj_set_style_radius(field, 17, 0);
  lv_obj_set_style_border_color(field, C(C_OUTLINE_V), 0);
  lv_obj_set_style_border_width(field, 1, 0);
  lv_obj_align(field, LV_ALIGN_LEFT_MID, 46, 0);
  lv_obj_t* fl = label(field, &ms_font_13, C_MUTED, "Message");
  lv_obj_set_width(fl, SW - 98 - 24); lv_label_set_long_mode(fl, LV_LABEL_LONG_DOT);
  lv_obj_align(fl, LV_ALIGN_LEFT_MID, 12, 0);
  lv_obj_t* send = button(t_bar, 40, bh, C_ACCENT, C_ON_ACCENT, MSI_SEND, compose_cb, nullptr);
  lv_obj_set_style_text_font(lv_obj_get_child(send, 0), &ms_icons_22, 0);
  lv_obj_set_style_radius(send, 17, 0);
  lv_obj_align(send, LV_ALIGN_RIGHT_MID, -6, 0);
  t_login = button(t_bar, SW - 12, bh, C_ACCENT, C_ON_ACCENT, LV_SYMBOL_KEYBOARD "  Log in to this room", login_cb, nullptr);
  lv_obj_set_style_radius(t_login, 17, 0);
  lv_obj_align(t_login, LV_ALIGN_CENTER, 0, 0);
  lv_obj_add_flag(t_login, LV_OBJ_FLAG_HIDDEN);
}

// is this message shown in the open thread?
static bool in_thread(const MSMessage* m, bool& mine) {
  if (m->flags & 1) return false;
#ifdef MS_TDECK_UI
  if (msg_blocked(m)) return false;
#endif
  if (t_kind == 0) {
    bool ok = m->kind == MK_DM_IN || m->kind == MK_DM_OUT || m->kind == MK_ROOM_IN;
    mine = m->kind == MK_DM_OUT;
    return ok && memcmp(m->key, t_key, 6) == 0;
  }
  mine = m->kind == MK_CH_OUT;
  return (m->kind == MK_CH_IN || m->kind == MK_CH_OUT) && m->key[0] == t_key[0] && UITask::chanCurrent(m);
}

// ------------------------------------------------------------------ reactions (MSReact.h): found among the messages of the open
// chat each time it is drawn. One that finds its message shows under it and gets no bubble; the others read "Reacted 👍".
struct RcHit { uint32_t target, by; char emoji[32]; };
static const int RC_MAX = 48;   // the newest ones; older ones read "Reacted 👍"
static RcHit* rc = nullptr; static int rc_n = 0;
static const char* msg_shown(const MSMessage* m) { static char b[48]; return MSReact::shown(m->text, b, sizeof(b)); }
static const char* rc_who(const MSMessage* m, bool mine) { return mine ? "You" : m->sender[0] ? m->sender : m->peer; }
static bool rc_names(const MSReact::Reaction& r, const MSMessage* by, bool by_mine, const MSMessage* t) {
  bool mine = false;
  if (t == by || !in_thread(t, mine)) return false;
  bool room = by->kind == MK_ROOM_IN || t->kind == MK_ROOM_IN;
  if (t_kind == 0 && !room && mine == by_mine) return false;   // in a direct message people react to the other side
  const char* who = t_kind == 0 && !room ? nullptr : mine ? the_mesh.getNodePrefs()->node_name : t->sender;
  return MSReact::names(r, t->text, msWireTs(t), who, room, mesh::Utils::sha256);
}
static void rc_build() {
  rc_n = 0;
  if (!rc) rc = (RcHit*) heap_caps_calloc(RC_MAX, sizeof(RcHit), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!rc) return;
  MSReact::Reaction r; bool mine = false;
  for (int i = T->messageCount() - 1; i >= 0 && rc_n < RC_MAX; i--) {
    const MSMessage* m = T->message(i);
    if (!in_thread(m, mine) || !MSReact::parse(m->text, r)) continue;
    const MSMessage* t = nullptr;
    for (int k = i - 1; k >= 0 && !t; k--) if (rc_names(r, m, mine, T->message(k))) t = T->message(k);
    for (int k = i + 1; k < T->messageCount() && !t; k++) if (rc_names(r, m, mine, T->message(k))) t = T->message(k);   // it came first
    if (!t) continue;
    rc[rc_n].target = t->id; rc[rc_n].by = m->id; strlcpy(rc[rc_n].emoji, r.emoji, sizeof(rc[0].emoji)); rc_n++;
  }
}
static bool rc_folded(const MSMessage* m) { for (int i = 0; i < rc_n; i++) if (rc[i].by == m->id) return true; return false; }
// one emoji of a message once, with how many people sent it: calls f(emoji, people, count) for each, oldest first
static void rc_each(uint32_t id, void (*f)(void* u, const char* emoji, const char* people, int count), void* u) {
  bool mine = false;
  for (int i = rc_n - 1; i >= 0; i--) {
    if (rc[i].target != id) continue;
    bool done = false;
    for (int k = rc_n - 1; k > i && !done; k--) done = rc[k].target == id && strcmp(rc[k].emoji, rc[i].emoji) == 0;
    if (done) continue;
    char people[160] = ""; size_t o = 0; int n = 0;
    for (int k = i; k >= 0; k--) {
      if (rc[k].target != id || strcmp(rc[k].emoji, rc[i].emoji) != 0) continue;
      const MSMessage* m = msg_by_id(rc[k].by); if (!m || !in_thread(m, mine)) continue;
      const char* who = rc_who(m, mine);
      bool twice = false;   // the same person sent it again
      for (int q = i; q > k && !twice; q--) {
        const MSMessage* o2 = rc[q].target == id && strcmp(rc[q].emoji, rc[i].emoji) == 0 ? msg_by_id(rc[q].by) : nullptr; bool mn = false;
        twice = o2 && in_thread(o2, mn) && strcmp(rc_who(o2, mn), who) == 0;
      }
      if (twice) continue;
      if (o < sizeof(people) - 40) o += snprintf(people + o, sizeof(people) - o, "%s%s", n ? ", " : "", who);
      n++;
    }
    if (n) f(u, rc[i].emoji, people, n);
  }
}
static void rc_pill(void* u, const char* emoji, const char* people, int count) {
  (void) people;
  char t[48]; if (count > 1) snprintf(t, sizeof(t), "%s %d", emoji, count); else strlcpy(t, emoji, sizeof(t));
  lv_obj_t* p = box((lv_obj_t*) u, LV_SIZE_CONTENT, LV_SIZE_CONTENT, C_SURF_HST, 10);
  lv_obj_set_style_pad_hor(p, 7, 0); lv_obj_set_style_pad_ver(p, 2, 0);
  label(p, &ms_font_13, C_TEXT, t);
}
void chats_release() {
  if (cur_page != P_CHATS && c_list) lv_obj_clean(c_list);
  if (cur_page != P_NEWCHAT && nc_list) lv_obj_clean(nc_list);
  if (cur_page != P_THREAD && t_list && lv_obj_get_child_count(t_list)) {
    t_left_bottom = lv_obj_get_scroll_bottom(t_list) <= 8; t_left_y = lv_obj_get_scroll_y(t_list);
    lv_obj_clean(t_list);
  }
}
// a message that came while nobody was at the radio is read at the next touch on its chat
void thread_read_loop() {
  static uint32_t at = 0;
  if (cur_page != P_THREAD || millis() - at < 500) return;
  at = millis();
  if (person_here() && T->unreadFor(t_kind, t_key) > 0) T->markRead(t_kind, t_key);
}
static void window_move(bool older) {   // drawn after the event, which belongs to a button in the list
  int step = t_win - (T_WINDOW - T_STEP);
  t_newer += older ? step : -step;
  if (t_newer < 0) t_newer = 0;
  t_to_bottom = older; t_to_top = !older; t_scroll_unread = false;
  lv_async_call([](void*) { if (cur_page == P_THREAD) refresh_thread(); }, nullptr);
}
static void window_cb(lv_event_t* e) { window_move(lv_event_get_user_data(e) != nullptr); }
void chat_console(const char* arg) {   // "chat", "chat older", "chat newer": for test scripts, no text is printed
  if (cur_page != P_THREAD) { Serial.println("ERR no chat open"); return; }
  if (arg) window_move(strcmp(arg, "older") == 0);
  else Serial.printf("CHAT %d of %d messages, ids %lu to %lu, %d newer, in order: %s\n", w_n, w_total, (unsigned long)w_first, (unsigned long)w_last, t_newer, w_ordered ? "yes" : "NO");
}

// "direct · SNR 5.0": the stored route and the newest message heard here; unknown parts are left out. Upright the title
// bar has room for one of the two next to its buttons: the route gives way to the number
static void thread_subline(char* sub, size_t n, bool& room) {
  room = false;
  int8_t snr4; uint8_t hops;
  bool rx = thread_last_rx(snr4, hops);
  char in[16] = "", rt[56] = "", snr[16] = "";
  int hops_to = 0;
  if (t_kind == 0) {
    ContactInfo* c = the_mesh.lookupContactByPubKey(t_key, 6);
    if (!c) snprintf(rt, sizeof(rt), "not in contacts");
    else {
      room = c->type == ADV_TYPE_ROOM;
      if (room) snprintf(in, sizeof(in), "%s", MSCmd::loggedIn(t_key) ? "logged in" : "not logged in");
      int hp = c->out_path_len & 63;
      if (c->out_path_len != OUT_PATH_UNKNOWN) hops_to = hp;
      if (c->out_path_len == OUT_PATH_UNKNOWN) snprintf(rt, sizeof(rt), "no path yet");
      else if (hp == 0) snprintf(rt, sizeof(rt), "direct");
      else snprintf(rt, sizeof(rt), "via %d repeater%s", hp, hp == 1 ? "" : "s");
    }
  } else {
    ChannelDetails d; char nm[34];
    MSScopes::Mode m = the_mesh.getChannel(t_key[0], d) ? MSScopes::channelScope(d.channel.secret, nm, sizeof(nm)) : MSScopes::CH_DEFAULT;
    if (m == MSScopes::CH_NAMED) snprintf(rt, sizeof(rt), "channel · scope %s", nm);
    else if (m == MSScopes::CH_NONE) snprintf(rt, sizeof(rt), "channel · no scope");
    else if (!rx) snprintf(rt, sizeof(rt), "channel");
  }
  const int wide = SW - KEYSZ(46 + 106, 38 + 94);   // the title bar without its buttons
  auto fits = [&](const char* t) { lv_point_t p; lv_text_get_size(&p, t, &ms_font_11, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE); return p.x <= wide; };
  if (!strcmp(in, "not logged in") && !fits(in)) snprintf(in, sizeof(in), "no login");
  if (hops_to > 0 && !fits(rt)) snprintf(rt, sizeof(rt), "%d hop%s", hops_to, hops_to == 1 ? "" : "s");
  if (rx) snprintf(snr, sizeof(snr), "SNR %.1f", snr4 / 4.0f);
  // everything; without the route; the login alone (a room), else the SNR alone
  for (int step = 0; step < 3; step++) {
    const char* part[3] = { in, step == 0 || (!rx && !in[0]) ? rt : "", step == 2 && in[0] ? "" : snr };
    sub[0] = 0;
    for (int i = 0; i < 3; i++) if (part[i][0]) { size_t k = strlen(sub); snprintf(sub + k, n - k, "%s%s", k ? " · " : "", part[i]); }
    if (fits(sub)) return;
  }
}

void refresh_thread() {
#ifdef MS_TDECK_UI
  const char* shown_name = t_kind ? t_name : person_name(t_key, t_name);
#else
  const char* shown_name = t_name;
#endif
  lv_label_set_text(t_title, shown_name);
  bool room = false;
  char sub[96]; thread_subline(sub, sizeof(sub), room);
#ifdef MS_TDECK_UI
  if (t_kind == 0) if (ContactInfo* c = the_mesh.lookupContactByPubKey(t_key, 6)) if (strcmp(c->name, shown_name)) {   // a nickname: the real name under it
    char b[140]; snprintf(b, sizeof(b), "%s · %s", c->name, sub); strlcpy(sub, text_w(&ms_font_11, b) <= SW - 132 ? b : c->name, sizeof(sub));
  }
#endif
  lv_label_set_text(t_sub, sub);
  bool muted = chat_muted(t_kind, t_key);
  lv_obj_t* bl = lv_obj_get_child(t_bell, 0);
  lv_obj_set_style_text_font(bl, muted ? &ms_font_13 : &ms_icons_14, 0);
  lv_label_set_text(bl, muted ? LV_SYMBOL_MUTE : MSI_BELL);
  lv_obj_set_style_text_color(bl, C(muted ? C_AREA_RADIO : C_MUTED), 0);
  // a channel has no single contact to open: no person button, and the bell takes its place
  if (t_kind == 0) lv_obj_remove_flag(t_person, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(t_person, LV_OBJ_FLAG_HIDDEN);
  lv_obj_align(t_bell, LV_ALIGN_RIGHT_MID, t_kind == 0 ? -70 : -36, 0);
  lv_obj_center(bl);
  bool need_login = room && !MSCmd::loggedIn(t_key);
  if (need_login) lv_obj_remove_flag(t_login, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(t_login, LV_OBJ_FLAG_HIDDEN);

  if (person_here()) T->markRead(t_kind, t_key);   // nobody there: it stays unread here and on the phone (thread_read_loop)
  // where the reader is: at the newest message (follow new ones) or scrolled back (stay there)
  bool freed = lv_obj_get_child_count(t_list) == 0;   // the page was left: the place was kept in t_left_*
  bool at_bottom = !t_to_top && (t_to_bottom || (freed ? t_left_bottom : lv_obj_get_scroll_bottom(t_list) <= 8));
  int32_t keep_y = freed ? t_left_y : lv_obj_get_scroll_y(t_list);
  t_to_bottom = false;
  lv_obj_clean(t_list);
  t_win = heap_caps_get_free_size(MALLOC_CAP_SPIRAM) < 220 * 1024 ? T_WINDOW / 2 : T_WINDOW;
  const int RW = SW - 12;               // row width inside the list padding
  int shown = 0, bw = SW * 78 / 100;    // bubble max width
  uint32_t last_day = 0;
  // where the "N new" line goes: before the first of the last t_unread_open incoming messages
  int in_total = 0, in_seen = 0, total = 0, at = 0;
  lv_obj_t* new_line = nullptr;
  bool mine = false;
  rc_build();
  for (int i = 0; i < T->messageCount(); i++) if (in_thread(T->message(i), mine) && !rc_folded(T->message(i))) total++;
  if (t_newer > total - t_win) t_newer = total > t_win ? total - t_win : 0;
  w_total = total; w_n = 0; w_first = w_last = 0; w_ordered = true;
  int to = total - t_newer, from = to > t_win ? to - t_win : 0;
  if (from > 0) button(t_list, RW, KEYSZ(32, 24), C_SURF_HI, C_ACCENT, "Older messages", window_cb, (void*)1);
  if (t_unread_open > 0)
    for (int i = 0; i < T->messageCount(); i++) {
      const MSMessage* m = T->message(i);
      if (m->flags & 1) continue;
      bool in = t_kind == 0 ? ((m->kind == MK_DM_IN || m->kind == MK_ROOM_IN) && memcmp(m->key, t_key, 6) == 0) : (m->kind == MK_CH_IN && m->key[0] == t_key[0] && UITask::chanCurrent(m));
#ifdef MS_TDECK_UI
      if (in && msg_blocked(m)) in = false;
#endif
      if (in) in_total++;
    }
  bool new_due = false; int new_n = 0;
  for (int i = 0; i < T->messageCount(); i++) {
    const MSMessage* m = T->message(i);
    if (!in_thread(m, mine)) continue;
    bool first_new = !mine && (m->kind == MK_DM_IN || m->kind == MK_ROOM_IN || m->kind == MK_CH_IN) && t_unread_open > 0 && ++in_seen == in_total - t_unread_open + 1;
    if (first_new) {   // reactions are not counted: they show under older messages
      new_due = true;
      for (int k = i; k < T->messageCount(); k++) { bool mn = false; const MSMessage* q = T->message(k); if (in_thread(q, mn) && !mn && !rc_folded(q)) new_n++; }
    }
    if (rc_folded(m)) continue;
    int pos = at++;
    if (pos < from) continue;
    if (pos >= to) break;
    if (!w_n++) w_first = m->id; else if (m->id <= w_last) w_ordered = false;
    w_last = m->id;
    // day separator
    if (msWhen(m) > 1700000000UL) {
      time_t tt = msWhen(m); struct tm lt; localtime_r(&tt, &lt);
      uint32_t day = (lt.tm_year * 400) + lt.tm_yday;
      if (day != last_day) {
        last_day = day;
        char d[32]; strftime(d, sizeof(d), "%a %b %d", &lt);
        lv_obj_t* sep = label(t_list, &ms_font_11, C_MUTED, d);
        lv_obj_set_width(sep, RW); lv_obj_set_style_text_align(sep, LV_TEXT_ALIGN_CENTER, 0);
      }
    }
    if (new_due && !mine) {
      new_due = false;
      new_line = box(t_list, RW, 18, NONE);
      lv_obj_t* ln = box(new_line, RW, 1, C_ACCENT); lv_obj_center(ln);
      char nt[16]; snprintf(nt, sizeof(nt), "%d new", new_n);
      lv_obj_t* pill = box(new_line, text_w(&ms_font_11, nt) + 14, 16, C_ACCENT, 8);
      lv_obj_center(pill);
      lv_obj_t* nl = label(pill, &ms_font_11, C_ON_ACCENT, nt);
      lv_obj_center(nl);
    }
    lv_obj_t* rowb = box(t_list, RW, LV_SIZE_CONTENT, NONE);
    flex(rowb, LV_FLEX_FLOW_COLUMN, 2, LV_FLEX_ALIGN_START, mine ? LV_FLEX_ALIGN_END : LV_FLEX_ALIGN_START);
    lv_obj_t* b = box(rowb, LV_SIZE_CONTENT, LV_SIZE_CONTENT, mine ? C_ACCENT_CT : C_SURF_HI, 12);
    lv_obj_set_style_max_width(b, bw, 0);
    lv_obj_set_style_pad_hor(b, 9, 0);
    lv_obj_set_style_pad_ver(b, 6, 0);
    if (BORDER_W > 1) { lv_obj_set_style_border_color(b, C(C_OUTLINE_V), 0); lv_obj_set_style_border_width(b, 1, 0); }
#ifdef MS_TDECK_UI
    kit_bubble(b, mine); if (look_.dense) { lv_obj_set_style_pad_ver(b, 3, 0); lv_obj_set_style_pad_row(t_list, 3, 0); } else lv_obj_set_style_pad_row(t_list, 6, 0);
#endif
    flex(b, LV_FLEX_FLOW_COLUMN, 2, LV_FLEX_ALIGN_START, mine ? LV_FLEX_ALIGN_END : LV_FLEX_ALIGN_START);
    char clk[12]; fmt_clock_ampm(clk, sizeof(clk), msWhen(m));
    // theirs: the sender in the area colour and the time on top (channels and rooms name every sender)
    bool named = !mine && (t_kind == 1 || m->kind == MK_ROOM_IN) && m->sender[0];
    if (named) {
      lv_obj_t* hr = box(b, LV_SIZE_CONTENT, LV_SIZE_CONTENT, NONE);
      flex(hr, LV_FLEX_FLOW_ROW, 6, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END);
      int tw = text_w(&ms_font_11, clk);
#ifdef MS_TDECK_UI
      lv_obj_add_flag(hr, LV_OBJ_FLAG_CLICKABLE); lv_obj_set_ext_click_area(hr, 5);
      lv_obj_add_event_cb(hr, msg_hold_cb, LV_EVENT_CLICKED, (void*)(uintptr_t)m->id);
      line_label(hr, &ms_font_11, t_kind == 1 ? C_AREA_CHATS : C_AREA_NODES, sender_shown(m->sender), bw - 18 - tw - 6);
#else
      line_label(hr, &ms_font_11, t_kind == 1 ? C_AREA_CHATS : C_AREA_NODES, m->sender, bw - 18 - tw - 6);
#endif
      label(hr, &ms_font_11, C_MUTED, clk);
    }
    bool is_card = (m->kind == MK_DM_IN || m->kind == MK_DM_OUT || m->kind == MK_CH_IN || m->kind == MK_CH_OUT || m->kind == MK_ROOM_IN) && card_render(b, m, mine, bw);
    if (!is_card) {
#ifdef MS_TDECK_UI
      lv_obj_t* tx = label(b, &ms_font_13, kit_bubble_text(mine), msg_shown(m));
#else
      lv_obj_t* tx = label(b, &ms_font_13, C_TEXT, msg_shown(m));
#endif
      lv_obj_set_style_max_width(tx, bw - 18, 0);
      lv_label_set_long_mode(tx, LV_LABEL_LONG_WRAP);
    }
    if (!mine) {   // what is known about how it arrived, small and grey
      char meta[64];
      char via[24];   // same words as the app: "Direct" or "via 2 repeaters" (MeshCore app v1.51 shows the hop count here)
      if (m->hops == 0) snprintf(via, sizeof(via), "Direct"); else snprintf(via, sizeof(via), "via %d repeater%s", m->hops, m->hops == 1 ? "" : "s");
      if (named) snprintf(meta, sizeof(meta), "%s · SNR %.1f", via, m->snr4 / 4.0f);
      else snprintf(meta, sizeof(meta), "%s · %s · SNR %.1f", clk, via, m->snr4 / 4.0f);
      break_at(meta, " · SNR", bw - 18);
      lv_obj_t* ml = label(b, &ms_font_11, C_MUTED, meta);
      lv_obj_set_style_max_width(ml, bw - 18, 0);
      lv_label_set_long_mode(ml, LV_LABEL_LONG_WRAP);
    }
    for (int k = 0; k < rc_n; k++) if (rc[k].target == m->id) {
      lv_obj_t* rr = box(rowb, LV_SIZE_CONTENT, LV_SIZE_CONTENT, NONE);
      lv_obj_set_style_max_width(rr, bw, 0);
      flex(rr, LV_FLEX_FLOW_ROW_WRAP, 4, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER);
      lv_obj_set_style_pad_hor(rr, 4, 0);
      rc_each(m->id, rc_pill, rr);
      break;
    }
    if (mine) {     // yours: the delivery state under the bubble (icon + words, coloured by state)
      const char* ic; uint32_t col; char st[72];
      out_state(m, ic, col, st, sizeof(st));
      lv_obj_t* sr = box(rowb, LV_SIZE_CONTENT, LV_SIZE_CONTENT, NONE);
      flex(sr, LV_FLEX_FLOW_ROW, 3, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);   // START: with END the box was measured without the icon, which then was cut off
      lv_obj_set_style_pad_right(sr, 4, 0);
      label(sr, &ms_icons_14, col, ic);
      break_at(st, " · ", RW - 24);
      lv_obj_set_style_max_width(label(sr, &ms_font_11, col, st), RW - 24, 0);
      if (m->status == MS_FAILED && m->kind == MK_DM_OUT) {   // "tap to resend": the words take the tap, not only the bubble
        lv_obj_add_flag(sr, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_ext_click_area(sr, 6);
        lv_obj_add_event_cb(sr, resend_cb, LV_EVENT_CLICKED, (void*)(uintptr_t)m->id);
      }
      if (m->status == MS_FAILED) { lv_obj_set_style_border_color(b, C(C_DANGER), 0); lv_obj_set_style_border_width(b, 1, 0); }
    }
    if (!mine && notify_is_mention(m->text)) {   // you were mentioned: make it stand out
      lv_obj_set_style_border_color(b, C(C_ACCENT), 0); lv_obj_set_style_border_width(b, 2, 0);
    }
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(b, LV_OBJ_FLAG_EVENT_BUBBLE);   // a drag on a bubble still scrolls the list
    lv_obj_add_event_cb(b, msg_hold_cb, LV_EVENT_LONG_PRESSED, (void*)(uintptr_t)m->id);
    if (mine && m->status == MS_FAILED && m->kind == MK_DM_OUT) {
#ifndef MS_TDECK_UI
      pressable(b);
      lv_obj_set_style_bg_color(b, C(C_ACCENT_CT), 0);   // pressable() set the pressed colour only
#endif
      lv_obj_add_event_cb(b, resend_cb, LV_EVENT_CLICKED, (void*)(uintptr_t)m->id);
    }
#ifdef MS_TDECK_UI
    else lv_obj_add_event_cb(b, msg_hold_cb, LV_EVENT_CLICKED, (void*)(uintptr_t)m->id);
#endif
    shown++;
  }
  if (t_newer > 0) button(t_list, RW, KEYSZ(32, 24), C_SURF_HI, C_ACCENT, "Newer messages", window_cb, nullptr);
  if (shown == 0) {
    lv_obj_t* l = label(t_list, &ms_font_13, C_MUTED, need_login ? "Log in to read and post in this room." :
#ifdef MS_NO_TOUCH
      "No messages yet. Type to write one. The menu key on a message has reply, copy and details."
#elif defined(MS_KEY_NAV)
      "No messages yet. Type to write one. Hold a message later for reply, copy and details."
#else
      "No messages yet. Tap Message to write one. Hold a message later for reply, copy and details."
#endif
      );
    lv_obj_set_width(l, RW); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
  }
  lv_obj_update_layout(t_list);
  if (t_scroll_unread && new_line) {   // "2 new" at the top, the new messages under it; with few of them the end of the chat
    lv_obj_scroll_to_y(t_list, lv_obj_get_y(new_line) - 6, LV_ANIM_OFF); t_scroll_unread = false;
  } else if (at_bottom) lv_obj_scroll_to_y(t_list, LV_COORD_MAX, LV_ANIM_OFF);
  else lv_obj_scroll_to_y(t_list, t_to_top ? 0 : keep_y, LV_ANIM_OFF);
  t_to_top = false;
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
static void join_cb(lv_event_t* e) { (void)e; promptText("Hashtag channel to join, like your town", "#", join_hashtag_done); }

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
#ifndef MS_TDECK_UI
static void nc_back(lv_event_t* e) { (void)e; nav_back(); }

void build_newchat() {
  lv_obj_t* p = pages[P_NEWCHAT] = make_page(true);
  header(p, "New chat", nc_back, nullptr, nullptr, nullptr);
  nc_list = scroll_list(p, SW, FH() - 34);
  lv_obj_set_pos(nc_list, 0, 34);
  if (!nc_cache) nc_cache = (NcItem*) heap_caps_calloc(MAX_CONTACTS, sizeof(NcItem), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

void refresh_newchat() {
  lv_obj_clean(nc_list);
  lv_obj_t* r1 = list_row(nc_list, "#", C_ACCENT_CT, C_ON_ACCENT_CT, "Join a #channel", "Public, like #hiking", nullptr);
  lv_obj_add_event_cb(r1, join_cb, LV_EVENT_CLICKED, nullptr);
  lv_obj_t* r2 = list_row(nc_list, LV_SYMBOL_EYE_CLOSE, C_SURF_HI, C_TEXT, "Add a private channel", "Name and secret key", nullptr);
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
  for (int i = 0; i < shown && !ui_mem_low(); i++) {
    NcItem& ci = nc_cache[i];
    char tg[4], sub[48], age[12];
    if (ci.type == ADV_TYPE_ROOM) snprintf(tg, sizeof(tg), "RM"); else name_tag(tg, ci.name);
    fmt_age(age, sizeof(age), ci.lastmod);
    snprintf(sub, sizeof(sub), "%s%s · %s", ci.fav ? LV_SYMBOL_OK " " : "", type_name(ci.type), ci.path ? "has path" : "no path");
    lv_obj_t* r = list_row(nc_list, tg, C_SURF_HST, ci.type == ADV_TYPE_ROOM ? C_ACCENT : C_TEXT, ci.name, sub, age);
    lv_obj_add_event_cb(r, nc_contact_cb, LV_EVENT_CLICKED, (void*)(intptr_t)i);
  }
  if (nc_n == 0) { lv_obj_t* l = label(nc_list, &ms_font_13, C_MUTED, "No contacts yet. They appear when their advert is heard."); lv_obj_set_width(l, SW - 20); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP); lv_obj_set_style_pad_all(l, 10, 0); }
}

#else
static char nc_q[24] = ""; static lv_obj_t *nc_head = nullptr;
void build_newchat() {
  lv_obj_t* p = pages[P_NEWCHAT] = make_page(false);
  kit_bar(p, SW, "New message", true, &nc_head); nc_q[0] = 0;
  nc_list = scroll_list(p, SW, CH() - 30); lv_obj_set_pos(nc_list, 0, 30);
  if (!nc_cache) nc_cache = (NcItem*) heap_caps_calloc(MAX_CONTACTS, sizeof(NcItem), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}
bool newchat_key(uint8_t c) {   // typing looks for a name
  size_t n = strlen(nc_q);
  if (c == K_DEL || c == K_BACK) { if (!n) return false; if (c == K_DEL) nc_q[n - 1] = 0; else nc_q[0] = 0; }
  else if (c < 0x20 || c >= 0x7F || (c == ' ' && !n)) return false;
  else if (n < sizeof(nc_q) - 1) { nc_q[n] = c; nc_q[n + 1] = 0; }
  refresh_newchat(); return true;
}
void refresh_newchat() {
  char t[48]; if (nc_q[0]) snprintf(t, sizeof(t), "To: %s_", nc_q); else strcpy(t, "To: type a name"); lbl_set(nc_head, t);
  int y = lv_obj_get_scroll_y(nc_list); lv_obj_clean(nc_list); if (!nc_cache) return;
  nc_n = 0; ContactsIterator it = the_mesh.startContactsIterator(); ContactInfo c;
  while (nc_n < MAX_CONTACTS && it.hasNext(&the_mesh, c)) {
    if ((c.type != ADV_TYPE_CHAT && c.type != ADV_TYPE_ROOM) || contact_going(c.id.pub_key)) continue;
    if (nc_q[0] && !strcasestr(c.name, nc_q) && !strcasestr(person_name(c.id.pub_key, ""), nc_q)) continue;
    NcItem& x = nc_cache[nc_n++]; memcpy(x.key, c.id.pub_key, PUB_KEY_SIZE); strlcpy(x.name, c.name, sizeof(x.name)); x.type = c.type; x.fav = c.isFav(); x.path = c.out_path_len != 0xFF; x.lastmod = c.lastmod;
  }
  std::sort(nc_cache, nc_cache + nc_n, [](const NcItem& a, const NcItem& b) { return a.fav != b.fav ? a.fav : a.lastmod > b.lastmod; });   // favorites, then the last heard
  int shown = LV_MIN(nc_n, nc_q[0] ? 20 : 50);
  for (int i = 0; i < shown && !ui_mem_low(); i++) {
    NcItem& x = nc_cache[i]; char age[12] = "", nm[72]; if (x.lastmod) fmt_age(age, sizeof(age), x.lastmod);
    const char* s = person_name(x.key, x.name); if (s != x.name) snprintf(nm, sizeof(nm), "%s · %s", s, x.name); else strlcpy(nm, x.name, sizeof(nm));
    kit_row(nc_list, x.type == ADV_TYPE_ROOM ? MSI_NODES : x.fav ? MSI_STAR : MSI_USER, x.fav ? C_BEACON : C_AREA_NODES, nm, nullptr, age, nc_contact_cb, (void*)(intptr_t)i);
  }
  if (!nc_n) kit_empty(nc_list, nc_q[0] ? "No contact by that name" : "No contacts yet", "Contacts come from adverts. Anyone heard can be added.", "Open Heard", [](lv_event_t*) { nodes_view(1); });
  else if (nc_n > shown) { snprintf(t, sizeof(t), "%d more: type a name", nc_n - shown); kit_caption(nc_list, t); }
  lv_obj_update_layout(nc_list); lv_obj_scroll_to_y(nc_list, y, LV_ANIM_OFF);
}

#endif
}  // namespace MSUI
