// Home: a glanceable dashboard (0.4 redesign, approved mockup). v2 (5 Dec 2026): no longer a tab. It is the idle clock
// face: the whole panel (no status strip, no tab bar), shown when the screen times out with "Idle screen" on, and by the
// console "page home". A tap on a dark/dim face only wakes it (back to the page you were on); awake, a card opens its
// screen and a tap on the clock goes back.
//  - top: big clock on the left; the date and "<nearest place> · ch busy N%" right-aligned beside it;
//  - five cards, each opening its screen: Chats (two wide), Contacts, Radio, Drive and MeshSonar. Landscape 3 x 2,
//    portrait 2 x 3. (The MESH packets card was dropped in v2; its counters still feed "ch busy".)
// Every tool stays on the Tools page (the SOS tile lives there now). Built once per rotation / text size / theme; the
// 2 s refresh only changes label text when it differs. The mesh figures come from MeshCore's own counters
// (CMD_GET_STATS packets / radio, polled every 30 s): received packets and RX airtime, so they work with logging off.
#include "MSScopes.h"
#include "MSUIPriv.h"
#include "MSIcons.h"
#include "MSHomeData.h"
#include "../board/MSBoard.h"
#include "MSNetStats.h"
#include "MSMapNet.h"
#include "MSWifi.h"
#include "MSUplink.h"
#include "MSDrive.h"
#include "MSCmd.h"
#include "MSRfTools.h"
#include <Preferences.h>
#include <time.h>
#include <math.h>
#include <esp_heap_caps.h>

namespace MSUI {

static int lh(const lv_font_t* f) { return lv_font_get_line_height(f); }

// a one-line label of fixed size (never wraps, dots when too long)
static lv_obj_t* line(lv_obj_t* parent, const lv_font_t* f, uint32_t color, int x, int y, int w) {
  lv_obj_t* l = label(parent, f, color, "");
  lv_obj_set_size(l, w, lh(f)); lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
  lv_obj_set_pos(l, x, y);
  return l;
}

static lv_obj_t* h_body = nullptr;
static lv_obj_t *h_time, *h_ampm, *h_date, *h_place;
static int h_clock_ok = -1;
// the first of these texts that fits the label; the last one when none does (dots)
static void set_first_fit(lv_obj_t* l, const lv_font_t* f, const char* a, const char* b, const char* c = nullptr) {
  lbl_set(l, lbl_fits(l, f, a) ? a : !c || lbl_fits(l, f, b) ? b : c);
}

// nearest place, refreshed when the position moves
static char near_text[64] = "";    // console / long form: "In Evanston, IL"
static char near_short[40] = "";   // header: "Evanston" or "near Evanston"
static double near_lat = 1000, near_lon = 1000;

// ------------------------------------------------------------------ mesh activity (MeshCore counters)
// 12 slots of 5 min: packets received and RX airtime per slot, from the deltas of MeshCore's own counters
static const uint32_t SLOT_MS = 300000UL;
static const int SLOTS = 12;
static uint16_t mx_pk[SLOTS];
static uint16_t mx_air[SLOTS];       // seconds of RX airtime
static uint32_t mx_slot = 0;         // millis() / SLOT_MS of the newest slot
static uint32_t mx_first_ms = 0;     // first counter read (0 = none yet)
static bool mx_have_pk = false, mx_have_air = false;
static uint32_t mx_last_pk = 0, mx_last_air = 0;
static uint32_t mx_seq = 0;          // bumps when a slot changes (chart redraw)

static void mx_advance(uint32_t now) {
  uint32_t s = now / SLOT_MS;
  if (!mx_first_ms) { mx_slot = s; return; }
  uint32_t k = s - mx_slot;
  if (!k) return;
  if (k > (uint32_t)SLOTS) k = SLOTS;
  for (uint32_t i = 1; i <= k; i++) { int j = (s - k + i) % SLOTS; mx_pk[j] = 0; mx_air[j] = 0; }
  mx_slot = s; mx_seq++;
}
static void mx_poll(uint32_t now) {
  static uint32_t asked = 0;
  if (!asked || now - asked > 30000) { asked = now ? now : 1; MSCmd::stats(1); MSCmd::stats(2); }
  mx_advance(now);
  int j = mx_slot % SLOTS;
  if (const MSCmd::Reply* pp = MSCmd::lastPackets()) {
    uint32_t v = pp->pk_recv;
    if (!mx_have_pk || v < mx_last_pk) { mx_have_pk = true; mx_last_pk = v; if (!mx_first_ms) { mx_first_ms = now ? now : 1; mx_slot = now / SLOT_MS; } }
    else if (v > mx_last_pk) { uint32_t d = v - mx_last_pk; mx_pk[j] = (uint16_t)(mx_pk[j] + d > 65535 ? 65535 : mx_pk[j] + d); mx_last_pk = v; mx_seq++; }
  }
  if (const MSCmd::Reply* rr = MSCmd::lastRadio()) {
    uint32_t v = rr->air_rx_s;
    if (!mx_have_air || v < mx_last_air) { mx_have_air = true; mx_last_air = v; }
    else if (v > mx_last_air) { mx_air[j] = (uint16_t)(mx_air[j] + (v - mx_last_air)); mx_last_air = v; }
  }
}
static uint32_t mx_covered_s() {   // seconds of history behind the slots (capped at the hour)
  if (!mx_first_ms) return 0;
  uint32_t s = (millis() - mx_first_ms) / 1000;
  return s > SLOTS * SLOT_MS / 1000 ? SLOTS * SLOT_MS / 1000 : s;
}
static uint32_t mx_packets_hour() { uint32_t t = 0; for (int i = 0; i < SLOTS; i++) t += mx_pk[i]; return t; }
static int mx_busy_pct() {          // -1 = not enough history yet
  uint32_t cov = mx_covered_s();
  if (!mx_have_air || cov < 120) return -1;
  uint32_t a = 0; for (int i = 0; i < SLOTS; i++) a += mx_air[i];
  int p = (int)((a * 100 + cov / 2) / cov);
  return p > 100 ? 100 : p;
}

// ------------------------------------------------------------------ cards
enum { D_CHATS, D_NODES, D_MESH, D_RADIO, D_DRIVE, D_SONAR, D_COUNT };
struct Dash { lv_obj_t *k, *big, *sub, *right, *pill, *pill_l; int w, h; bool big_fits22; };
static Dash dc[D_COUNT];
static lv_obj_t* h_chart = nullptr; static lv_chart_series_t* h_ser = nullptr; static uint32_t chart_seen = 0xFFFFFFFF;
static int a_kind = -1; static uint8_t a_key[6]; static char a_name[32];

static void chats_cb(lv_event_t* e) { (void)e; if (a_kind >= 0) open_thread(a_kind, a_key, a_name); else showPage(P_CHATS); }

static Dash& make_dash(int id, lv_obj_t* parent, int x, int y, int w, int h, const char* icon, const char* title, uint32_t color,
                       lv_event_cb_t cb, void* ud, bool has_big = true) {
  Dash& d = dc[id];
  d = Dash{};
  d.w = w; d.h = h;
  lv_obj_t* tl = nullptr;
  d.k = dash_card(parent, w, h, icon, title, color, &tl);
  lv_obj_set_pos(d.k, x, y);
  pressable(d.k);
  lv_obj_add_event_cb(d.k, cb, LV_EVENT_CLICKED, ud);
  int bw = 2 * BORDER_W, l11 = lh(&ms_font_11), top = dash_top();
  int tw = tl ? lv_text_get_width(title, strlen(title), &ms_font_11, 1) : 0;
  int rx = 7 + 17 + tw + 6, rw = w - bw - rx - 6;
  if (rw > 8) {
    d.right = line(d.k, &ms_font_11, C_MUTED, rx, 4 + (14 - l11) / 2, rw);
    lv_obj_set_style_text_align(d.right, LV_TEXT_ALIGN_RIGHT, 0);
  }
  int sub_y = h - bw - l11 - 5;
  d.sub = line(d.k, &ms_font_11, C_MUTED, 7, sub_y, w - bw - 14);
  if (has_big) {
    int room = sub_y - top;
    d.big_fits22 = room >= lh(&ms_font_22c);
    const lv_font_t* f = d.big_fits22 ? &ms_font_22c : &ms_font_15b;
    int by = top + (room - lh(f)) / 2; if (by < top) by = top;
    d.big = line(d.k, f, C_TEXT, 7, by, w - bw - 14);
  }
  return d;
}
// the big value: 22 px when it fits the card (height and width), else 15 px bold; dots as a last resort
static void big_set(Dash& d, const char* t, uint32_t color) {
  if (!d.big) return;
  if (lbl_set(d.big, t)) {
    int avail = d.w - 2 * BORDER_W - 14;
    bool use22 = d.big_fits22 && (int)lv_text_get_width(t, strlen(t), &ms_font_22c, 0) <= avail;
    const lv_font_t* f = use22 ? &ms_font_22c : &ms_font_15b;
    if (lv_obj_get_style_text_font(d.big, 0) != f) {
      int top = dash_top(), sub_y = lv_obj_get_y(d.sub), room = sub_y - top;
      lv_obj_set_style_text_font(d.big, f, 0);
      lv_obj_set_height(d.big, lh(f));
      int by = top + (room - lh(f)) / 2; lv_obj_set_y(d.big, by < top ? top : by);
    }
  }
  lbl_color(d.big, color);
}

// ------------------------------------------------------------------ build
void build_home() {
  // the whole panel, above the status strip and the tab bar (built after them)
  lv_obj_t* p = pages[P_HOME] = box(scr, DW, SH, C_BG);
  lv_obj_set_pos(p, 0, 0);
  lv_obj_add_flag(p, LV_OBJ_FLAG_HIDDEN);
  const int W = DW, H = SH;
  h_body = box(p, W, H, NONE);
  const int pad = 6, gap = 6, iw = W - 2 * pad;
  bool pt = H > W;
  // header: big clock left; date and place / channel busy right-aligned beside it
  int l52 = lh(&ms_font_52c), l15 = lh(&ms_font_15b), l11 = lh(&ms_font_11);
  int hh = l52 > l15 + l11 ? l52 : l15 + l11;
  lv_obj_t* hdr = box(h_body, iw, hh, NONE);
  lv_obj_set_pos(hdr, pad, pad - 2);
  lv_obj_add_flag(hdr, LV_OBJ_FLAG_CLICKABLE);   // tap the clock: back to the page you were on
  lv_obj_add_event_cb(hdr, [](lv_event_t*) { nav_back(); }, LV_EVENT_CLICKED, nullptr);
  lv_obj_set_ext_click_area(hdr, 4);
  h_time = label(hdr, &ms_font_52c, C_TEXT, "00:00");
  lv_obj_set_pos(h_time, 0, (hh - l52) / 2);
  int tw = lv_text_get_width("00:00", 5, &ms_font_52c, 0);
  // AM / PM stands beside the time (12-hour clock), on the date's line height
  int aw = clock_24 ? 0 : lv_text_get_width("AM", 2, &ms_font_13, 0) + 4;
  h_ampm = label(hdr, &ms_font_13, C_TEXT, "");
  lv_obj_set_pos(h_ampm, tw + 4, (hh - l15 - l11) / 2 + (l15 - lh(&ms_font_13)) / 2);
  int rx = tw + aw + 10, rw = iw - rx;
  int ry = (hh - l15 - l11) / 2;
  h_date = line(hdr, &ms_font_15b, C_TEXT, rx, ry, rw);
  lv_obj_set_style_text_align(h_date, LV_TEXT_ALIGN_RIGHT, 0);
  h_place = line(hdr, &ms_font_11, C_MUTED, tw + 6, ry + l15, iw - tw - 6);   // the whole width beside the clock: AM / PM is above it
  lv_obj_set_style_text_align(h_place, LV_TEXT_ALIGN_RIGHT, 0);
  h_clock_ok = -1;
  // five cards: Chats takes two cells
  int cols = pt ? 2 : 3, rows = pt ? 3 : 2;
  int gy = pad - 2 + hh + gap;
  int cw = (iw - (cols - 1) * gap) / cols;
  int chh = (H - gy - pad - (rows - 1) * gap) / rows;
  struct Def { int id; const char* icon; const char* title; uint32_t color; lv_event_cb_t cb; void* ud; };
  const Def defs[] = {
    { D_CHATS, MSI_CHATS, "CHATS", C_AREA_CHATS, chats_cb, nullptr },
    { D_NODES, MSI_NODES, "NODES", C_AREA_NODES, nav_cb, (void*)(intptr_t)P_NODES },
    { D_RADIO, MSI_ANTENNA, "RADIO", C_AREA_RADIO, launch_cb, (void*)(intptr_t)L_STATS },
    { D_DRIVE, MSI_CAR, "DRIVE", C_AREA_DRIVE, nav_cb, (void*)(intptr_t)P_MAP },
    { D_SONAR, MSI_WORLD_UP, cw < 120 ? "REGION" : "MESHSONAR", C_AREA_SONAR, nav_cb, (void*)(intptr_t)P_SONAR },
  };
  dc[D_MESH] = Dash{};
  int cell = 0;
  for (const Def& df : defs) {
    int span = df.id == D_CHATS ? 2 : 1;
    int c = cell % cols, r = cell / cols;
    cell += span;
    // a card that ends the row absorbs the rounding remainder so the grid ends flush with the right edge
    int w = (c + span == cols) ? iw - c * (cw + gap) : span * cw + (span - 1) * gap;
    make_dash(df.id, h_body, pad + c * (cw + gap), gy + r * (chh + gap), w, chh, df.icon, df.title, df.color, df.cb, df.ud, true);
  }
  // Chats: unread count pill in the header
  {
    Dash& d = dc[D_CHATS];
    int ph = lh(&ms_font_11) + 2;
    d.pill = box(d.k, 26, ph, C_AREA_CHATS, ph / 2);
    if (d.w >= 110) lv_obj_align(d.pill, LV_ALIGN_TOP_RIGHT, -6, 4 + (14 - ph) / 2);
    else lv_obj_align(d.pill, LV_ALIGN_TOP_RIGHT, -6, dash_top() + 3);   // narrow card: beside the big line, off the title
    d.pill_l = label(d.pill, &ms_font_11, C_BG, "");
    lv_obj_center(d.pill_l);
    lv_obj_add_flag(d.pill, LV_OBJ_FLAG_HIDDEN);
  }
}

// ------------------------------------------------------------------ refresh
static AdvertPath* heard_buf = nullptr;   // PSRAM (16 x 110 bytes would be a lot of loop-task stack)
static const int HEARD_MAX = 16;
static int recently_heard() {
  if (!heard_buf) heard_buf = (AdvertPath*) heap_caps_calloc(HEARD_MAX, sizeof(AdvertPath), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  return heard_buf ? T->getRecentlyHeard(heard_buf, HEARD_MAX) : 0;
}
static int heard_last_hour(const AdvertPath* ap, int n) {
  uint32_t now = rtc_clock.getCurrentTime();
  int c = 0;
  for (int i = 0; i < n; i++) if (ap[i].recv_timestamp && now - ap[i].recv_timestamp < 3600) c++;
  return c;
}

static MSConv* conv_buf = nullptr;   // PSRAM
static const int CONV_MAX = 40;

static void refresh_header() {
  char buf[96];
  uint32_t now = rtc_clock.getCurrentTime();
  bool ok = now > 1700000000UL;
  if (h_clock_ok != (int)ok) {   // the big font only has digits: hide it while the clock is not set
    h_clock_ok = ok;
    if (ok) lv_obj_remove_flag(h_time, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(h_time, LV_OBJ_FLAG_HIDDEN);
  }
  if (ok) {
    time_t tt = now; struct tm lt; localtime_r(&tt, &lt);
    if (clock_24) snprintf(buf, sizeof(buf), "%02d:%02d", lt.tm_hour, lt.tm_min);   // the idle clock follows Settings > Clock (2.1.0)
    else snprintf(buf, sizeof(buf), "%d:%02d", lt.tm_hour % 12 ? lt.tm_hour % 12 : 12, lt.tm_min);
    if (lbl_set(h_time, buf)) lv_obj_set_x(h_ampm, lv_text_get_width(buf, strlen(buf), &ms_font_52c, 0) + 4);
    lbl_set(h_ampm, clock_24 ? "" : lt.tm_hour < 12 ? "AM" : "PM");
    char mon[8]; strftime(mon, sizeof(mon), "%b", &lt);
    char wd[8]; strftime(wd, sizeof(wd), "%a", &lt);
    char full[32]; snprintf(full, sizeof(full), "%s, %s %d", wd, mon, lt.tm_mday); snprintf(buf, sizeof(buf), "%s %d", mon, lt.tm_mday);
    const char* t[] = { full, buf };
    const lv_font_t* f[] = { &ms_font_15b, &ms_font_13, &ms_font_11 };
    lbl_set_first_fit(h_date, t, 2, f, 3);
  } else { lbl_set(h_ampm, ""); lbl_set(h_date, "Clock not set"); }
  int busy = mx_busy_pct();
  if (near_short[0] && busy >= 0) snprintf(buf, sizeof(buf), "%s · ch busy %d%%", near_short, busy);
  else if (near_short[0]) snprintf(buf, sizeof(buf), "%s", near_short);
  else if (busy >= 0) snprintf(buf, sizeof(buf), "ch busy %d%%", busy);
  else snprintf(buf, sizeof(buf), "No position yet");
  if (near_short[0]) set_first_fit(h_place, &ms_font_11, buf, near_short, strncmp(near_short, "near ", 5) == 0 ? near_short + 5 : near_short);
  else lbl_set(h_place, buf);
}

static void card_chats() {
  Dash& d = dc[D_CHATS];
  char buf[160], age[12];
  if (!conv_buf) conv_buf = (MSConv*) heap_caps_calloc(CONV_MAX, sizeof(MSConv), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  int n = conv_buf ? T->conversations(conv_buf, CONV_MAX, false) : 0, total = 0, fi = -1;
  for (int i = 0; i < n; i++) { if (conv_buf[i].unread && fi < 0) fi = i; total += conv_buf[i].unread; }   // newest first
  if (total) {
    snprintf(buf, sizeof(buf), "%d", total > 99 ? 99 : total);
    if (lbl_set(d.pill_l, buf)) {
      int pw = lv_text_get_width(buf, strlen(buf), &ms_font_11, 0) + 12; if (pw < 18) pw = 18;
      lv_obj_set_width(d.pill, pw);
      if (d.w >= 110) lv_obj_align(d.pill, LV_ALIGN_TOP_RIGHT, -6, 4 + (14 - lv_obj_get_height(d.pill)) / 2);
      else lv_obj_align(d.pill, LV_ALIGN_TOP_RIGHT, -6, dash_top() + 3);
    }
    lv_obj_remove_flag(d.pill, LV_OBJ_FLAG_HIDDEN);
  } else { lv_obj_add_flag(d.pill, LV_OBJ_FLAG_HIDDEN); if (d.big) lv_obj_set_width(d.big, d.w - 2 * BORDER_W - 14); lbl_set(d.pill_l, ""); }
  if (fi >= 0) {
    const MSConv& c = conv_buf[fi];
    fmt_age(age, sizeof(age), c.ts);
    if (d.w < 110) {   // narrow card (landscape beside the rail): the unread count is the big number, the chat under it
      char nb[8]; snprintf(nb, sizeof(nb), "%d", total > 99 ? 99 : total);
      big_set(d, nb, C_AREA_CHATS);
      lv_obj_add_flag(d.pill, LV_OBJ_FLAG_HIDDEN);
      if (c.ts) snprintf(buf, sizeof(buf), "%s · %s", c.name, age); else snprintf(buf, sizeof(buf), "%s", c.name);
    } else {
      big_set(d, c.name, C_TEXT);
      if (c.ts) snprintf(buf, sizeof(buf), "%s · %s", age, c.last[0] ? c.last : "..."); else snprintf(buf, sizeof(buf), "%s", c.last[0] ? c.last : "...");
    }
    lbl_set(d.sub, buf);
    a_kind = c.kind; memcpy(a_key, c.key, 6); strlcpy(a_name, c.name, sizeof(a_name));
  } else {
    a_kind = -1;
    big_set(d, n ? "All read" : "No chats", C_MUTED);
    if (n) { fmt_age(age, sizeof(age), conv_buf[0].ts); snprintf(buf, sizeof(buf), "Last: %s%s%s", conv_buf[0].name, conv_buf[0].ts ? " · " : "", conv_buf[0].ts ? age : ""); }
    else snprintf(buf, sizeof(buf), "Messages show here");
    lbl_set(d.sub, buf);
  }
}

static void card_nodes(int nheard) {
  Dash& d = dc[D_NODES];
  char buf[96], age[12];
  snprintf(buf, sizeof(buf), "%d", the_mesh.getNumContacts());
  big_set(d, buf, C_TEXT);
  int hh = heard_last_hour(heard_buf, nheard), bi = -1;
  for (int i = 0; i < nheard; i++) if (heard_buf[i].name[0] && (bi < 0 || heard_buf[i].recv_timestamp > heard_buf[bi].recv_timestamp)) bi = i;
  if (bi >= 0) { fmt_age(age, sizeof(age), heard_buf[bi].recv_timestamp); snprintf(buf, sizeof(buf), "%d%s heard · %s %s", hh, hh >= HEARD_MAX ? "+" : "", heard_buf[bi].name, age);
    if (!lbl_fits(d.sub, &ms_font_11, buf)) snprintf(buf, sizeof(buf), "%d%s heard · %s", hh, hh >= HEARD_MAX ? "+" : "", age); }   // the name does not fit: the newest one's age alone
  else { snprintf(buf, sizeof(buf), "None heard in the last hour"); if (!lbl_fits(d.sub, &ms_font_11, buf)) strcpy(buf, lbl_fits(d.sub, &ms_font_11, "None heard yet") ? "None heard yet" : "None yet"); }
  lbl_set(d.sub, buf);
  lbl_color(d.sub, hh ? C_TEXT : C_MUTED);
}

static __attribute__((unused)) void card_mesh() {   // v2: the MESH card is gone (console "home" still prints the counters)
  Dash& d = dc[D_MESH];
  if (!d.k) return;
  char buf[64], snr[24] = "";
  mx_advance(millis());
  if (h_chart && chart_seen != mx_seq) {
    chart_seen = mx_seq;
    int32_t* ys = lv_chart_get_y_array(h_chart, h_ser);
    uint32_t cov_slots = mx_first_ms ? (millis() - mx_first_ms) / SLOT_MS + 1 : 0;
    int mxv = 4;
    for (int i = 0; i < SLOTS; i++) {   // oldest on the left, the current 5 min on the right
      int age = SLOTS - 1 - i, j = (int)((mx_slot + SLOTS - age) % SLOTS);
      if ((uint32_t)age >= cov_slots) { ys[i] = LV_CHART_POINT_NONE; continue; }
      ys[i] = mx_pk[j];
      if (mx_pk[j] > mxv) mxv = mx_pk[j];
    }
    lv_chart_set_range(h_chart, LV_CHART_AXIS_PRIMARY_Y, 0, mxv);
    lv_chart_refresh(h_chart);
  }
  int8_t lr, ls; uint32_t la;
  if (MSUplink::lastHeard(lr, ls, la)) snprintf(snr, sizeof(snr), " · SNR %.1f", ls / 4.0f);
  else if (const MSCmd::Reply* rr = MSCmd::lastRadio()) { if (mx_have_pk && mx_last_pk) snprintf(snr, sizeof(snr), " · SNR %.1f", rr->last_snr4 / 4.0f); }
  uint32_t cov = mx_covered_s();
  if (!mx_have_pk) snprintf(buf, sizeof(buf), "Counting packets...");
  else if (cov >= SLOTS * SLOT_MS / 1000) snprintf(buf, sizeof(buf), "%lu/h%s", (unsigned long)mx_packets_hour(), snr);
  else snprintf(buf, sizeof(buf), "%lu in %lum%s", (unsigned long)mx_packets_hour(), (unsigned long)(cov / 60 ? cov / 60 : 1), snr);
  lbl_set(d.sub, buf);
}

static void card_radio() {
  Dash& d = dc[D_RADIO];
  NodePrefs* pr = T->prefs();
  char buf[48];
  snprintf(buf, sizeof(buf), "%.3f", pr->freq);
  big_set(d, buf, C_TEXT);
  snprintf(buf, sizeof(buf), "%g kHz", pr->bw);
  if (d.right) set_first_fit(d.right, &ms_font_11, buf, "");
  int nf = MSRfTools::noiseNow();
  if (nf) snprintf(buf, sizeof(buf), "SF%d · NF %d", pr->sf, nf); else snprintf(buf, sizeof(buf), "SF%d · CR%d", pr->sf, pr->cr);
  if (nf && !lbl_fits(d.sub, &ms_font_11, buf)) snprintf(buf, sizeof(buf), "NF %d", nf);
  lbl_set(d.sub, buf);
}

static void card_drive() {
  Dash& d = dc[D_DRIVE];
  char buf[64];
  MSDrive::State ds = MSDrive::state();
  MSDrive::Stats st; MSDrive::stats(st);
  if (ds == MSDrive::IDLE) {
    big_set(d, "Off", C_MUTED);
    if (st.pings) snprintf(buf, sizeof(buf), "%lu of %lu heard", (unsigned long)st.heard, (unsigned long)st.pings);
    else snprintf(buf, sizeof(buf), "Tap to start");
  } else {
    snprintf(buf, sizeof(buf), "%s %u%%", ds == MSDrive::PAUSED ? "Paused" : "Driving", (unsigned)st.heard_pct);
    if (lv_text_get_width(buf, strlen(buf), &ms_font_15b, 0) > d.w - 2 * BORDER_W - 14)   // Large text, held upright
      snprintf(buf, sizeof(buf), "%s", ds == MSDrive::PAUSED ? "Paused" : "Driving");
    big_set(d, buf, ds == MSDrive::PAUSED ? C_AREA_RADIO : C_AREA_DRIVE);
    snprintf(buf, sizeof(buf), "%lu of %lu heard", (unsigned long)st.heard, (unsigned long)st.pings);
  }
  if (st.pings && !lbl_fits(d.sub, &ms_font_11, buf)) snprintf(buf, sizeof(buf), "%lu/%lu heard", (unsigned long)st.heard, (unsigned long)st.pings);
  lbl_set(d.sub, buf);
}

static void card_sonar() {
  Dash& d = dc[D_SONAR];
  char buf[64];
  const MSNetStats::Data& nd = MSNetStats::data();
  const char* code = nd.code[0] ? nd.code : MSUplink::iata();
  bool share = MSUplink::shareOn(), live = MSUplink::shareMode() == MSUplink::SHARE_LIVE;
  bool region = MSUplink::regionKnown();
  // green: sharing and able to (live session up, or On with a region); amber: sharing but waiting; grey: off
  uint32_t col; const char* state;
  if (!share) { col = C_MUTED; state = "Off"; }
  else if (live) { if (MSUplink::mqttConnected()) { col = C_AREA_DRIVE; state = "Live"; } else { col = C_AREA_RADIO; state = "Waiting"; } }
  else if (region) { col = C_AREA_DRIVE; state = "On"; }
  else { col = C_AREA_RADIO; state = "No region"; }
  big_set(d, code && code[0] ? code : "No region", code && code[0] ? col : C_MUTED);
  bool narrow = !d.right || !lbl_fits(d.right, &ms_font_11, "Waiting");   // portrait: the state goes in the bottom line
  if (d.right) { lbl_set(d.right, narrow ? "" : state); lbl_color(d.right, col); }
  const char* app = T->appConnected() ? "App linked" : "No app";
  if (narrow && code && code[0]) snprintf(buf, sizeof(buf), "%s%s", state, T->appConnected() ? " · app" : MSWifi::connected() ? " · Wi-Fi" : "");
  else if (MSWifi::connected()) snprintf(buf, sizeof(buf), "Wi-Fi on · %s", app);
  else snprintf(buf, sizeof(buf), "Wi-Fi %s · %s", MSWifi::enabled() ? "no link" : "off", app);
  lbl_set(d.sub, buf);
}

void refresh_home() {
  if (!h_body) return;
  int nheard = recently_heard();
  refresh_header();
  card_chats();
  card_nodes(nheard);
  card_radio();
  card_drive();
  card_sonar();
}

// ------------------------------------------------------------------ background work
static void update_near(double lat, double lon) {
  const char *nm, *st; float km;
  if (!MSPlaces::nearest(lat, lon, &nm, &st, &km)) { near_text[0] = near_short[0] = 0; return; }
  if (km < 3) { snprintf(near_text, sizeof(near_text), "In %s, %s", nm, st); snprintf(near_short, sizeof(near_short), "%s", nm); }
  else if (km < 200) { snprintf(near_text, sizeof(near_text), "Near %s, %s · %.0f km", nm, st, km); snprintf(near_short, sizeof(near_short), "near %s", nm); }
  else { snprintf(near_text, sizeof(near_text), "No listed US place within 200 km"); near_short[0] = 0; }
}

// "Choose what Home shows" was retired with the fixed six-card Home: its saved choice (NVS "mshome") is wiped once
static void forget_old_prefs() {
  Preferences p;
  bool had = false;
  if (p.begin("mshome", true)) { had = p.isKey("mask") || p.isKey("chart"); p.end(); }
  if (had && p.begin("mshome", false)) { p.clear(); p.end(); }
}

// ------------------------------------------------------------------ region data: refresh on request and every 6 hours
// Repeater names and positions (hop names in Message Details, Packets, Discover, map markers) and coverage come from
// MSMapNet's overlays; before this they were fetched only while the Map page was open (Andy, 2026-11-29).
static bool rg_want = false;          // a refresh asked for: overlays after the Home figures
static char rg_seen[16] = "";         // overlay region last seen: a new region fetches at once
static uint32_t rg_next = 0;
static const uint32_t RG_EVERY_S = 6UL * 3600, RG_RETRY_MS = 30UL * 60 * 1000;

void region_refresh_all() { MSNetStats::refreshNow(); rg_want = true; }
bool region_refreshing() { return rg_want || MSNetStats::busy() || MSMapNet::overlayBusy(); }

static void region_loop(uint32_t now) {
  if (!MSWifi::connected() || MSNetStats::busy() || MSMapNet::overlayBusy()) return;
  const char* r = MSMapNet::region();
  if (!r[0]) return;
  bool changed = strcmp(r, rg_seen) != 0;
  uint32_t fetched = MSMapNet::overlayFetchedAt(), rtc = rtc_clock.getCurrentTime();
  bool old = !fetched || rtc < fetched || rtc - fetched > RG_EVERY_S;
  bool due = (int32_t)(now - rg_next) >= 0;
  if (!(rg_want || changed || (old && due))) return;
  double la, lo;
  if (!my_position(la, lo)) {
    const MSNetStats::Data& d = MSNetStats::data();
    if (d.slug[0] && strcmp(d.slug, r) == 0) { la = (d.bbox[1] + d.bbox[3]) / 2; lo = (d.bbox[0] + d.bbox[2]) / 2; }
    else { la = 0; lo = 0; }
  }
  strncpy(rg_seen, r, sizeof(rg_seen) - 1);
  rg_want = false;
  rg_next = now + RG_RETRY_MS;
  MSMapNet::fetchOverlays(la, lo);
}

void home_loop() {
  static bool started = false; static uint32_t next_pos = 0;
  if (!started) { started = true; forget_old_prefs(); MSSensorLog::begin(T->sensors(), T->board()); }
  MS_PROF("h.sensorlog", MSSensorLog::loop());
  uint32_t now = millis();
  MS_PROF("h.mx", mx_poll(now));
  if ((int32_t)(now - next_pos) >= 0) {
    next_pos = now + 10000;
    double la, lo;
    bool ok = my_position(la, lo);
    MSNetStats::setPositionGps(ok && my_position_source() == POS_GPS);
    MSNetStats::setPosition(ok, la, lo);
    if (ok && (fabs(la - near_lat) > 0.005 || fabs(lo - near_lon) > 0.005)) { near_lat = la; near_lon = lo; MS_PROF("h.near", update_near(la, lo)); }
    if (!ok) near_text[0] = near_short[0] = 0, near_lat = near_lon = 1000;
  }
  MS_PROF("h.netstats", MSNetStats::loop());
  static Page shown = P_HOME; static bool was = false;
  bool busy = region_refreshing();
  MS_PROF("h.region", region_loop(now));
  if (cur_page == P_SETTINGS && (busy != was || shown != cur_page)) refresh_page(P_SETTINGS, false);
  was = busy; shown = cur_page;
}

// ------------------------------------------------------------------ console
static void dump_card(const char* name, const Dash& d) {
  Serial.printf("HOME %s big=\"%s\" sub=\"%s\" right=\"%s\"\n", name, d.big ? lv_label_get_text(d.big) : "",
                d.sub ? lv_label_get_text(d.sub) : "", d.right ? lv_label_get_text(d.right) : "");
}
bool home_console(const char* cmd, const char* arg) {
  if (strcmp(cmd, "home") == 0) {
    Serial.printf("HOME near=\"%s\" date=\"%s\" place=\"%s\"\n", near_text, h_date ? lv_label_get_text(h_date) : "", h_place ? lv_label_get_text(h_place) : "");
    static const char* NAMES[D_COUNT] = { "chats", "nodes", "mesh", "radio", "drive", "sonar" };
    if (h_body) for (int i = 0; i < D_COUNT; i++) dump_card(NAMES[i], dc[i]);
    Serial.printf("HOME mesh slots(oldest..now)=");
    for (int i = SLOTS - 1; i >= 0; i--) Serial.printf("%u%s", mx_pk[(mx_slot + SLOTS - i) % SLOTS], i ? "," : "");
    Serial.printf(" pk_recv=%lu air_rx=%lu covered=%lus busy=%d%%\n", (unsigned long)mx_last_pk, (unsigned long)mx_last_air, (unsigned long)mx_covered_s(), mx_busy_pct());
    int n = MSSensorLog::count();
    const MSSensorLog::Sample* s = MSSensorLog::at(n - 1);
    if (s) Serial.printf("HOME sensors %d samples, last ts=%lu temp=%.1f%s press=%.1f batt=%umV flags=%u\n", n, (unsigned long)s->ts, s->temp10 / 10.0f,
                         (s->flags & MSSensorLog::F_TEMP_CHIP) ? "(chip)" : "", s->press10 / 10.0f, s->batt_mv, s->flags);
    else Serial.println("HOME sensors 0 samples");
    const MSNetStats::Data& d = MSNetStats::data();
    Serial.printf("HOME net state=\"%s\" region=%s code=%s name=\"%s\" fetched=%lu rpt24=%ld comp24=%ld room24=%ld rpt_total=%ld obs=%ld pk24=%ld pk1h=%ld msg24=%ld\n",
                  MSNetStats::stateText(), d.slug, d.code, d.name, (unsigned long)d.fetched_at, (long)d.repeaters24h, (long)d.companions24h, (long)d.rooms24h,
                  (long)d.repeaters_total, (long)d.observers_online, (long)d.packets24h, (long)d.packets_hour, (long)d.messages24h);
    return true;
  }
  if (strcmp(cmd, "homeshow") == 0) {   // retired with the chooser: Home is six fixed cards
    Serial.println("OK homeshow retired: Home shows six fixed cards (chats, nodes, mesh, radio, drive, MeshSonar)");
    return true;
  }
  if (strcmp(cmd, "sense") == 0) {
    MSSensorLog::sampleNow();
    const MSSensorLog::Sample* s = MSSensorLog::at(MSSensorLog::count() - 1);
    if (s) Serial.printf("OK sample %d: temp=%.1f press=%.1f batt=%umV flags=%u\n", MSSensorLog::count(), s->temp10 / 10.0f, s->press10 / 10.0f, s->batt_mv, s->flags);
    return true;
  }
  if (strcmp(cmd, "sensehist") == 0) {
    int n = MSSensorLog::count();
    for (int i = n > 24 ? n - 24 : 0; i < n; i++) { const MSSensorLog::Sample* s = MSSensorLog::at(i); Serial.printf("SENS %d ts=%lu t=%.1f p=%.1f b=%u f=%u\n", i, (unsigned long)s->ts, s->temp10 / 10.0f, s->press10 / 10.0f, s->batt_mv, s->flags); }
    Serial.printf("SENS %d total\n", n);
    return true;
  }
  if (strcmp(cmd, "near") == 0 && arg) {   // near <lat> <lon>
    double la = 0, lo = 0;
    if (sscanf(arg, "%lf %lf", &la, &lo) != 2) { Serial.println("ERR near <lat> <lon>"); return true; }
    const char *nm, *st; float km;
    if (MSPlaces::nearest(la, lo, &nm, &st, &km)) Serial.printf("NEAR %s, %s %.1f km (%d places)\n", nm, st, km, MSPlaces::count());
    else Serial.println("NEAR none");
    return true;
  }
  if (strcmp(cmd, "net") == 0) {   // net | net refresh | net region
    if (arg && strcmp(arg, "region") == 0) { MSNetStats::forgetRegion(); Serial.println("OK region will be picked again"); }
    else if (arg && strncmp(arg, "region ", 7) == 0) {   // net region auto | net region <slug>: the region set by hand
      MSNetStats::setManualRegion(strcmp(arg + 7, "auto") == 0 ? "" : arg + 7);
      Serial.printf("OK region %s\n", MSNetStats::manualRegion()[0] ? MSNetStats::manualRegion() : "automatic (from the position)");
    }
    else if (arg && strcmp(arg, "refresh") == 0) { MSNetStats::refreshNow(); Serial.println("OK refresh queued"); }
    else Serial.printf("NET %s busy=%d\n", MSNetStats::stateText(), MSNetStats::busy());
    return true;
  }
  return false;
}

bool audit_console(const char* cmd, const char* arg);   // MSUIAudit.cpp
bool consoleExtra(const char* cmd, const char* arg) {
  return audit_console(cmd, arg) || home_console(cmd, arg) || tile_console(cmd, arg) || chat_console(cmd, arg) || rftools_console(cmd, arg) || radio_console(cmd, arg) ||
         MSScopes::console(cmd, arg) || sos_console(cmd, arg) || quick_console(cmd, arg);
}

}  // namespace MSUI
