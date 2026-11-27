// Web console: the radio side. (1) Runs the web task's requests on the UI loop (MSWebCon::runJob), so UITask, MSCmd,
// MSWifi, MSUplink and LVGL are only touched here. (2) Draws the screen for the browser in 24-line strips into one
// small buffer (same method as MSUI::screenshot). (3) Page P_WEBCON: address, on/off, access code, approved browsers
// with revoke, recent requests.
#include "MSUIPriv.h"
#include "MSCmd.h"
#include "MSWifi.h"
#include "MSUplink.h"
#include "MSWebCon.h"
#include <lvgl.h>
#include <src/draw/lv_draw_private.h>
#include <src/core/lv_obj_draw_private.h>
#include <src/core/lv_refr_private.h>
#include <src/display/lv_display_private.h>
#include <esp_heap_caps.h>

using namespace MSWebCon;

namespace {

int batt_pct(int mv) { int p = (mv - 3300) * 100 / (4150 - 3300); return p < 0 ? 0 : (p > 100 ? 100 : p); }

bool msg_in_conv(const MSMessage* m, int kind, const uint8_t* key) {
  if (m->flags & 1) return false;
  if (kind == 1) return (m->kind == MK_CH_IN || m->kind == MK_CH_OUT) && m->key[0] == key[0];
  return (m->kind == MK_DM_IN || m->kind == MK_DM_OUT || m->kind == MK_ROOM_IN) && memcmp(m->key, key, 6) == 0;
}

void* ps_alloc(size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }

// ------------------------------------------------------------------ screen strips
lv_draw_buf_t* shot_buf = nullptr;
lv_area_t shot_full;
uint32_t shot_last = 0;
const int32_t STRIP = 24;

void shot_free() { if (shot_buf) { lv_draw_buf_destroy(shot_buf); shot_buf = nullptr; } }

bool shot_begin(Job& j) {
  shot_free();
  lv_display_t* d = lv_display_get_default();
  if (!d) return false;
  lv_refr_now(d);
  lv_obj_t* target = lv_screen_active();
  lv_obj_get_coords(target, &shot_full);
  int32_t w = lv_area_get_width(&shot_full), h = lv_area_get_height(&shot_full);
  shot_buf = lv_draw_buf_create(w, STRIP, LV_COLOR_FORMAT_RGB565, LV_STRIDE_AUTO);
  if (!shot_buf) return false;
  j.w = w; j.h = h; j.stride = shot_buf->header.stride;
  shot_last = millis();
  return true;
}

bool shot_strip(Job& j) {
  if (!shot_buf) return false;
  lv_obj_t* target = lv_screen_active();
  lv_display_t* d = lv_obj_get_display(target);
  int32_t w = lv_area_get_width(&shot_full);
  int32_t y = shot_full.y1 + j.a;
  if (y > shot_full.y2) { j.rows = 0; return true; }
  int32_t rows = (shot_full.y2 - y + 1) < STRIP ? (shot_full.y2 - y + 1) : STRIP;
  lv_draw_buf_clear(shot_buf, NULL);
  lv_area_t a = { shot_full.x1, y, shot_full.x2, y + rows - 1 };
  lv_layer_t layer; lv_memzero(&layer, sizeof(layer));
  layer.draw_buf = shot_buf;
  layer.buf_area = { shot_full.x1, y, shot_full.x1 + w - 1, y + STRIP - 1 };
  layer.color_format = LV_COLOR_FORMAT_RGB565;
  layer._clip_area = a; layer.phy_clip_area = a;
#if LV_DRAW_TRANSFORM_USE_MATRIX
  lv_matrix_identity(&layer.matrix);
#endif
  lv_display_t* disp_old = lv_refr_get_disp_refreshing();
  lv_layer_t* layer_old = d->layer_head;
  d->layer_head = &layer;
  lv_refr_set_disp_refreshing(d);
  lv_obj_redraw(&layer, target);
  lv_obj_redraw(&layer, lv_layer_top());   // lock pad, banners, dialogs and the keyboard draw on the top layer
  while (layer.draw_task_head) { lv_draw_dispatch_wait_for_request(); lv_draw_dispatch(); }
  d->layer_head = layer_old;
  lv_refr_set_disp_refreshing(disp_old);
  j.data = shot_buf->data; j.data_len = (size_t)shot_buf->header.stride * rows; j.rows = rows;
  j.stride = shot_buf->header.stride;
  shot_last = millis();
  return true;
}

// ------------------------------------------------------------------ approval dialog
void ask_cb(bool yes, void*) { answer(yes); MSUI::refresh_page(MSUI::P_WEBCON, true); }

// ------------------------------------------------------------------ jobs
void job_status(Job& j, JOut& o) {
  NodePrefs* pr = MSUI::T->prefs();
  char key[65]; hexOf(the_mesh.self_id.pub_key, PUB_KEY_SIZE, key);
  int mv = MSUI::T->board()->getBattMilliVolts();
  String ip = MSWifi::ip();
  o.raw("{");
  o.kstr("name", pr->node_name); o.kstr("key", key); o.kstr("fw", MS_FW_VERSION);
  o.knum("batt_mv", mv); o.knum("batt_pct", batt_pct(mv));
  o.kflt("freq", pr->freq, 3); o.kflt("bw", pr->bw, 1); o.knum("sf", pr->sf); o.knum("cr", pr->cr); o.knum("tx", pr->tx_power_dbm);
  o.kuint("up", millis() / 1000);
  o.kstr("wifi", MSWifi::stateText()); o.kstr("ip", ip.c_str()); o.knum("rssi", MSWifi::rssi());
  o.knum("contacts", the_mesh.getNumContacts()); o.knum("unread", MSUI::T->unread()); o.knum("msgs", MSUI::T->messageCount());
  o.kuint("heap", heap_caps_get_free_size(MALLOC_CAP_INTERNAL)); o.kuint("psram", heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
  MSUplink::Stats st; MSUplink::getStats(st);
  o.key("up_stats"); o.raw("{");
  o.kstr("state", MSUplink::stateText()); o.kbool("capture", MSUplink::captureOn()); o.kbool("share", MSUplink::shareOn());
  o.kbool("mqtt", st.mqtt_connected);
  o.kuint("heard", st.heard_total); o.kuint("heard_hour", st.heard_hour); o.kuint("sent", st.sent_total); o.kuint("sent_hour", st.sent_hour);
  o.kuint("pending", st.pending_old); o.kuint("backlog", MSUplink::backlogSent()); o.kuint("dropped", st.dropped);
  o.kuint("logged", st.logged); o.kuint("log_bytes", st.log_bytes); o.kuint("gps", st.gps_points);
  o.raw("}}");
  j.status = o.full ? 500 : 200;
}

void job_convs(Job& j, JOut& o) {
  const int MAX = 40;
  MSConv* c = (MSConv*)ps_alloc(sizeof(MSConv) * MAX);
  if (!c) { o.raw("Out of memory."); j.status = 503; return; }
  int n = MSUI::T->conversations(c, MAX, true);
  o.raw("{"); o.key("convs"); o.raw("[");
  for (int i = 0; i < n && o.n < o.cap - 400; i++) {
    char k[13]; uint8_t kk[6]; memcpy(kk, c[i].key, 6); if (c[i].kind == 1) memset(kk + 1, 0, 5);
    hexOf(kk, 6, k);
    o.comma(); o.raw("{");
    o.knum("kind", c[i].kind == 1 ? 1 : 0); o.kstr("key", k); o.kstr("name", c[i].name); o.kstr("last", c[i].last);
    o.kuint("ts", c[i].ts); o.knum("unread", c[i].unread); o.kbool("mine", c[i].last_mine);
    o.raw("}");
  }
  o.raw("]"); o.knum("unread", MSUI::T->unread()); o.raw("}");
  free(c);
  j.status = o.full ? 500 : 200;
}

void job_thread(Job& j, JOut& o) {
  UITask* T = MSUI::T;
  int n = T->messageCount();
  // newest first until about 60 messages or the buffer budget, then write them oldest first
  int first = n; size_t budget = 0; int count = 0;
  for (int i = n - 1; i >= 0 && count < 60; i--) {
    const MSMessage* m = T->message(i);
    if (!msg_in_conv(m, j.a, j.key)) continue;
    size_t est = strlen(m->text) * 2 + strlen(m->sender) * 2 + 120;
    if (budget + est > o.cap - 512) break;
    budget += est; count++; first = i;
  }
  o.raw("{"); o.key("msgs"); o.raw("[");
  for (int i = first; i < n; i++) {
    const MSMessage* m = T->message(i);
    if (!msg_in_conv(m, j.a, j.key)) continue;
    bool mine = m->kind == MK_DM_OUT || m->kind == MK_CH_OUT;
    o.comma(); o.raw("{");
    o.kuint("id", m->id); o.kbool("mine", mine); o.kstr("text", m->text);
    o.kstr("from", m->sender); o.kuint("ts", m->ts); o.knum("st", m->status);
    o.raw("}");
  }
  o.raw("]}");
  if (j.b && count) T->markRead(j.a == 1 ? 1 : 0, j.key);
  j.status = o.full ? 500 : 200;
}

void job_send(Job& j, JOut& o) {
  bool ok = j.a == 1 ? MSUI::T->sendChannel(j.key[0], j.s) : MSUI::T->sendDM(j.key, j.s);
  if (ok) { o.raw("{\"ok\":true}"); j.status = 200; }
  else { o.raw(j.a == 1 ? "That channel is not set up on the radio." : "That contact is not on the radio, or the send queue is full."); j.status = 400; }
}

void job_contacts(Job& j, JOut& o) {
  int n = the_mesh.getNumContacts();
  bool more = false;
  o.raw("{"); o.key("contacts"); o.raw("[");
  for (int i = 0; i < n; i++) {
    if (o.n > o.cap - 200) { more = true; break; }
    ContactInfo c;
    if (!the_mesh.getContactByIdx(i, c)) continue;
    char k[13]; hexOf(c.id.pub_key, 6, k);
    o.comma(); o.raw("{"); o.kstr("key", k); o.kstr("name", c.name); o.kstr("type", MSUI::type_name(c.type)); o.kbool("fav", c.isFav()); o.raw("}");
  }
  o.raw("]"); o.kbool("more", more); o.raw("}");
  j.status = o.full ? 500 : 200;
}

void job_settings(Job& j, JOut& o) {
  o.raw("{");
  o.kstr("name", MSUI::T->prefs()->node_name);
  o.knum("bright", (MSUI::D->getBrightness() * 100 + 127) / 255);
  o.kuint("timeout", MSUI::screen_timeout_ms);
  o.key("wifi"); o.raw("[");
  for (int i = 0; i < MSWifi::savedCount(); i++) { o.comma(); o.str(MSWifi::savedSsid(i)); }
  o.raw("]");   // left open: the web task adds the approved browsers and closes it
  j.status = o.full ? 500 : 200;
}

void job_set(Job& j, JOut& o) {
  j.status = 400;
  if (j.a == 1) {
    size_t n = strlen(j.s);
    if (n == 0 || n > 31) { o.raw("A name is 1 to 31 characters."); return; }
    MSCmd::setName(j.s);
  } else if (j.a == 2) {
    int pct = atoi(j.s);
    if (pct < 5 || pct > 100) { o.raw("Brightness is 5 to 100 %."); return; }
    MSUI::D->setBrightness((uint8_t)(pct * 255 / 100));
  } else if (j.a == 3) {
    static const uint32_t OK[6] = { 30000, 60000, 120000, 300000, 600000, 0 };
    uint32_t ms = strtoul(j.s, nullptr, 10); bool good = false;
    for (uint32_t v : OK) if (v == ms) good = true;
    if (!good) { o.raw("Pick one of the listed times."); return; }
    MSUI::set_screen_timeout(ms);
  } else { o.raw("Unknown setting."); return; }
  MSUI::list_dirty = true;
  o.raw("{\"ok\":true}"); j.status = 200;
}

}  // namespace

namespace MSWebCon {

void shotHousekeeping(bool web_using) {
  if (shot_buf && !web_using && millis() - shot_last > 10000) shot_free();   // a browser went away mid-picture
}

void runJob(Job& j) {
  JOut o; o.init(j.out, j.cap);
  j.status = 500;
  switch (j.type) {
    case J_STATUS: job_status(j, o); break;
    case J_CONVS: job_convs(j, o); break;
    case J_THREAD: job_thread(j, o); break;
    case J_SEND: job_send(j, o); break;
    case J_CONTACTS: job_contacts(j, o); break;
    case J_TAP:
      if (j.a < 0 || j.b < 0 || j.a >= MSUI::SW || j.b >= MSUI::SH) { o.raw("Outside the screen."); j.status = 400; break; }
      MSUI::injectTap(j.a, j.b, 120);
      o.raw("{\"ok\":true}"); j.status = 200;
      break;
    case J_SETTINGS: job_settings(j, o); break;
    case J_SET: job_set(j, o); break;
    case J_WIFI_FORGET:
      if (!MSWifi::isSaved(j.s)) { o.raw("That network is not saved."); j.status = 404; break; }
      MSWifi::forget(j.s);
      o.raw("{\"ok\":true}"); j.status = 200;
      break;
    case J_ASK:
      if (MSUI::lock_active()) { j.status = 423; break; }   // a locked radio never approves: whoever holds it must unlock first
      MSUI::askYesNo("Web console", j.s, "Allow", "No", ask_cb, nullptr, 60000);
      j.status = 200;
      break;
    case J_SHOT_BEGIN: j.status = shot_begin(j) ? 200 : 503; break;
    case J_SHOT_STRIP: j.status = shot_strip(j) ? 200 : 503; break;
    case J_SHOT_END: shot_free(); j.status = 200; break;
    default: break;
  }
}

}  // namespace MSWebCon

// ================================================================== page P_WEBCON
namespace MSUI {

static lv_obj_t *wc_sub, *wc_url, *wc_state, *wc_onoff, *wc_code_lbl, *wc_list, *wc_recent;
static uint32_t wc_sig = 0xFFFFFFFF;

static void webcon_back(lv_event_t* e) { (void)e; showPage(P_MORE); }

static void onoff_cb(lv_event_t* e) {
  (void)e;
  bool on = !MSWebCon::enabled();
  MSWebCon::setEnabled(on);
  toast("Web console", on ? "Turned on." : "Turned off. The radio no longer answers on the network.", -1);
  refresh_webcon(true);
}

static void code_done(const char* t) {
  size_t n = strlen(t);
  bool digits = n >= 4 && n <= 8;
  for (size_t i = 0; i < n && digits; i++) if (t[i] < '0' || t[i] > '9') digits = false;
  if (!digits) { toast("Access code", "Use 4 to 8 digits.", -1); return; }
  MSWebCon::setCode(t);
  toast("Access code", "Saved. A browser can log in with it.", -1);
  refresh_webcon(true);
}
static void code_cb(lv_event_t* e) {
  (void)e;
  if (MSWebCon::codeSet()) { MSWebCon::setCode(nullptr); toast("Access code", "Cleared. Browsers must be approved here.", -1); refresh_webcon(true); }
  else promptText("Access code (4 to 8 digits)", "", code_done);
}

static void revoke_yes(bool yes, void* ud) {
  if (!yes) return;
  MSWebCon::revoke((int)(intptr_t)ud);
  toast("Web console", "Browser removed. It must ask again.", -1);
  refresh_webcon(true);
}
static void revoke_cb(lv_event_t* e) {
  int i = (int)(intptr_t)lv_event_get_user_data(e);
  MSWebCon::Session s[MSWebCon::MAX_SESSIONS];
  int n = MSWebCon::sessions(s, MSWebCon::MAX_SESSIONS);
  if (i >= n) return;
  char t[96];
  snprintf(t, sizeof(t), "Stop %u.%u.%u.%u (%s) from using the web console?", (unsigned)(s[i].ip & 255), (unsigned)((s[i].ip >> 8) & 255),
           (unsigned)((s[i].ip >> 16) & 255), (unsigned)(s[i].ip >> 24), s[i].ua);
  askYesNo("Revoke browser", t, "Revoke", "Cancel", revoke_yes, (void*)(intptr_t)i);
}

static lv_obj_t* caption(lv_obj_t* body, const char* t) {
  lv_obj_t* l = label(body, &ms_font_11, C_ACCENT, t);
  lv_obj_set_style_pad_top(l, 6, 0);
  return l;
}

void build_webcon() {
  lv_obj_t* p = pages[P_WEBCON] = make_page(true);
  header(p, "Web console", webcon_back, nullptr, nullptr, &wc_sub);
  lv_obj_t* body = scroll_list(p, SW, FH() - 34);
  lv_obj_set_pos(body, 0, 34);
  lv_obj_set_style_pad_all(body, 6, 0);
  lv_obj_set_style_pad_row(body, 4, 0);

  lv_obj_t* c = card(body, SW - 12, LV_SIZE_CONTENT);
  lv_obj_set_style_pad_all(c, 8, 0);
  flex(c, LV_FLEX_FLOW_COLUMN, 2, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  wc_url = label(c, &ms_font_15b, C_ACCENT, "");
  wc_state = label(c, &ms_font_11, C_MUTED, "");
  lv_obj_set_width(wc_state, SW - 30); lv_label_set_long_mode(wc_state, LV_LABEL_LONG_WRAP);

  int bw = (SW - 16) / 2;
  lv_obj_t* r = box(body, SW - 12, 36, NONE);
  wc_onoff = button(r, bw, 34, C_SURF_HI, C_TEXT, "", onoff_cb, nullptr);
  lv_obj_align(wc_onoff, LV_ALIGN_LEFT_MID, 0, 0);
  lv_obj_t* cb = button(r, bw, 34, C_SURF_HI, C_TEXT, "", code_cb, nullptr);
  lv_obj_align(cb, LV_ALIGN_RIGHT_MID, 0, 0);
  wc_code_lbl = lv_obj_get_child(cb, 0);

  caption(body, "APPROVED BROWSERS");
  wc_list = box(body, SW - 12, LV_SIZE_CONTENT, NONE);
  flex(wc_list, LV_FLEX_FLOW_COLUMN, 4, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

  caption(body, "RECENT REQUESTS");
  wc_recent = label(body, &ms_font_11, C_MUTED, "");
  lv_obj_set_width(wc_recent, SW - 12); lv_label_set_long_mode(wc_recent, LV_LABEL_LONG_WRAP);
  wc_sig = 0xFFFFFFFF;
}

static void ip4(uint32_t ip, char* out, size_t n) { snprintf(out, n, "%u.%u.%u.%u", (unsigned)(ip & 255), (unsigned)((ip >> 8) & 255), (unsigned)((ip >> 16) & 255), (unsigned)(ip >> 24)); }

void refresh_webcon(bool lists) {
  if (!pages[P_WEBCON]) return;
  bool on = MSWebCon::enabled();
  String ip = MSWifi::ip();
  if (!on) lv_label_set_text(wc_url, "Web console is off");
  else if (ip.length()) lv_label_set_text_fmt(wc_url, "http://%s", ip.c_str());
  else lv_label_set_text(wc_url, "Waiting for Wi-Fi");
  uint32_t lk = MSWebCon::lockoutLeft();
  char st[200];
  snprintf(st, sizeof(st), "%s%s. %s%s",
           on ? "Open this address on a phone or computer on the same Wi-Fi. A new browser asks here first" : "Turn it on to use the radio from a browser",
           on && !ip.length() ? " (join a network under More, Wi-Fi)" : "",
           MSWebCon::codeSet() ? "Access code set." : "No access code.",
           lk ? " Code entry locked after 5 wrong tries." : "");
  lv_label_set_text(wc_state, st);
  lv_label_set_text(lv_obj_get_child(wc_onoff, 0), on ? "Turn off" : "Turn on");
  lv_label_set_text(wc_code_lbl, MSWebCon::codeSet() ? "Clear code" : "Set code");

  MSWebCon::Session s[MSWebCon::MAX_SESSIONS];
  int n = MSWebCon::sessions(s, MSWebCon::MAX_SESSIONS);
  lv_label_set_text_fmt(wc_sub, "%d approved browser%s · %lu requests", n, n == 1 ? "" : "s", (unsigned long)MSWebCon::requestCount());
  uint32_t sig = (uint32_t)n * 977u + (on ? 5 : 0);
  for (int i = 0; i < n; i++) for (int k = 0; k < 8; k++) sig = sig * 31 + (uint8_t)s[i].tok[k];
  if (sig != wc_sig || lists) {
    wc_sig = sig;
    lv_obj_clean(wc_list);
    if (n == 0) label(wc_list, &ms_font_13, C_MUTED, "None yet.");
    for (int i = 0; i < n; i++) {
      lv_obj_t* r = card(wc_list, SW - 12, 40);
      char ipb[16]; ip4(s[i].ip, ipb, sizeof(ipb));
      char t[64]; snprintf(t, sizeof(t), "%s · %s", ipb, s[i].ua);
      lv_obj_t* tl = label(r, &ms_font_13, C_TEXT, t);
      lv_obj_set_width(tl, SW - 100); lv_label_set_long_mode(tl, LV_LABEL_LONG_DOT);
      lv_obj_align(tl, LV_ALIGN_TOP_LEFT, 8, 3);
      lv_obj_t* sl = label(r, &ms_font_11, C_MUTED, s[i].via ? "Access code" : "Approved here");
      lv_obj_align(sl, LV_ALIGN_BOTTOM_LEFT, 8, -3);
      lv_obj_t* b = button(r, 72, 32, C_SURF_HST, C_DANGER, "Revoke", revoke_cb, (void*)(intptr_t)i);
      lv_obj_align(b, LV_ALIGN_RIGHT_MID, -4, 0);
    }
  }

  MSWebCon::Req q[6];
  int nq = MSWebCon::recent(q, 6);
  char buf[6 * 56 + 8]; size_t o = 0; buf[0] = 0;
  uint32_t now = millis();
  for (int i = 0; i < nq && o < sizeof(buf) - 60; i++) {
    char ipb[16]; ip4(q[i].ip, ipb, sizeof(ipb));
    uint32_t a = (now - q[i].ms) / 1000;
    o += snprintf(buf + o, sizeof(buf) - o, "%s%lu%s ago  %s  %u  %s", i ? "\n" : "", (unsigned long)(a < 60 ? a : a / 60), a < 60 ? "s" : "m",
                  ipb, q[i].status, q[i].path);
  }
  lv_label_set_text(wc_recent, nq ? buf : "None yet.");
}

}  // namespace MSUI
