#include "UITask.h"
#include "MSUI.h"
#include "MSConsole.h"
#include "MSUplink.h"
#include <helpers/esp32/SerialBLEInterface.h>
extern SerialBLEInterface bluetooth_interface;
#include <target.h>
#include <esp_heap_caps.h>

extern MyMesh the_mesh;

#define MS_MAX_MESSAGES 64

void UITask::begin(DisplayDriver* display, SensorManager* sensors, NodePrefs* node_prefs) {
  // malloc() of 1 KB and up prefers PSRAM (the default threshold is 4 KB); internal RAM is kept for Wi-Fi, Bluetooth and DMA
  heap_caps_malloc_extmem_enable(1024);
  _display = display;
  _sensors = sensors;
  _prefs = node_prefs;
  _msgs = (MSMessage*) heap_caps_calloc(MS_MAX_MESSAGES, sizeof(MSMessage), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (_msgs == nullptr) _msgs = (MSMessage*) calloc(MS_MAX_MESSAGES, sizeof(MSMessage));

  setenv("TZ", "EST5EDT,M3.2.0,M11.1.0", 1);   // device clock is UTC; screens show Eastern time
  tzset();

  MSUI::begin(this, (MSDisplay*) display);
  MSConsole::begin(this);
  MSUplink::begin(_interfaceManager);
}

const MSMessage* UITask::message(int i) const {
  if (i < 0 || i >= _msg_count) return nullptr;
  int start = (_msg_head - _msg_count + MS_MAX_MESSAGES) % MS_MAX_MESSAGES;
  return &_msgs[(start + i) % MS_MAX_MESSAGES];
}

MSMessage* UITask::pushMessage() {
  MSMessage* m = &_msgs[_msg_head];
  memset(m, 0, sizeof(*m));
  _msg_head = (_msg_head + 1) % MS_MAX_MESSAGES;
  if (_msg_count < MS_MAX_MESSAGES) _msg_count++;
  _seq++;
  return m;
}

void UITask::onMessageRecv(mesh::Packet* pkt, const ContactInfo& from, uint8_t txt_type, uint32_t sender_timestamp, const char* text) {
  MSMessage* m = pushMessage();
  m->kind = 0;
  m->snr4 = pkt ? (int8_t)(pkt->getSNR() * 4) : 0;
  m->hops = pkt ? pkt->getPathHashCount() : 0;
  memcpy(m->key, from.id.pub_key, 6);
  strncpy(m->peer, from.name, sizeof(m->peer) - 1);
  strncpy(m->text, text, sizeof(m->text) - 1);
  m->ts = rtc_clock.getCurrentTime();
  _unread++;
  _last_rx_ms = millis();
  MSUI::onEvent(MSUI::EV_MESSAGE);
}

void UITask::onChannelMessageRecv(mesh::Packet* pkt, ChannelDetails& ch, const char* text) {
  MSMessage* m = pushMessage();
  m->kind = 2;
  m->snr4 = pkt ? (int8_t)(pkt->getSNR() * 4) : 0;
  m->hops = pkt ? pkt->getPathHashCount() : 0;
  // find the channel index so a reply goes to the same channel
  m->key[0] = 0;
  for (int i = 0; i < MAX_GROUP_CHANNELS; i++) {
    ChannelDetails d;
    if (the_mesh.getChannel(i, d) && memcmp(d.channel.hash, ch.channel.hash, sizeof(d.channel.hash)) == 0) { m->key[0] = i; break; }
  }
  strncpy(m->peer, ch.name, sizeof(m->peer) - 1);
  strncpy(m->text, text, sizeof(m->text) - 1);
  m->ts = rtc_clock.getCurrentTime();
  _unread++;
  _last_rx_ms = millis();
  MSUI::onEvent(MSUI::EV_MESSAGE);
}

void UITask::onQueueSizeChanged(int msgcount) { (void)msgcount; _seq++; }

void UITask::onDiscoveredContact(ContactInfo& contact, bool is_new, uint8_t path_len, const uint8_t* path) {
  (void)contact; (void)is_new; (void)path_len; (void)path;
  _seq++;
  MSUI::onEvent(MSUI::EV_NODES);
}

void UITask::onACKRecv(uint32_t ack_crc) {
  for (int i = 0; i < _msg_count; i++) {
    MSMessage* m = (MSMessage*) message(i);
    if (m->kind == 1 && m->ack == ack_crc && m->status < 3) {
      m->status = 3;
      m->timeout_ms = millis() - m->sent_ms;   // keep the round trip for the bubble
      _seq++;
      MSUI::onEvent(MSUI::EV_MESSAGE);
      return;
    }
  }
}

bool UITask::sendDM(const uint8_t* key_prefix, const char* text) {
  ContactInfo* c = the_mesh.lookupContactByPubKey(key_prefix, 6);
  if (c == nullptr || text == nullptr || *text == 0) return false;
  MSMessage* m = pushMessage();
  m->kind = 1;
  memcpy(m->key, key_prefix, 6);
  strncpy(m->peer, c->name, sizeof(m->peer) - 1);
  strncpy(m->text, text, sizeof(m->text) - 1);
  m->ts = rtc_clock.getCurrentTimeUnique();
  uint32_t expected_ack = 0, est_timeout = 0;
  int rc = the_mesh.sendMessage(*c, m->ts, 0, m->text, expected_ack, est_timeout);
  m->ack = expected_ack;
  m->sent_ms = millis();
  m->timeout_ms = est_timeout + est_timeout / 5;   // firmware estimate plus 20 %
  if (rc == MSG_SEND_FAILED) m->status = 4;
  else m->status = (rc == MSG_SEND_SENT_FLOOD) ? 1 : 2;
  MSUI::onEvent(MSUI::EV_MESSAGE);
  return rc != MSG_SEND_FAILED;
}

bool UITask::sendChannel(int channel_idx, const char* text) {
  ChannelDetails d;
  if (!the_mesh.getChannel(channel_idx, d) || text == nullptr || *text == 0) return false;
  MSMessage* m = pushMessage();
  m->kind = 3;
  m->key[0] = channel_idx;
  strncpy(m->peer, d.name, sizeof(m->peer) - 1);
  strncpy(m->text, text, sizeof(m->text) - 1);
  m->ts = rtc_clock.getCurrentTimeUnique();
  bool ok = the_mesh.sendGroupMessage(m->ts, d.channel, _prefs->node_name, m->text, strlen(m->text));
  m->status = ok ? 1 : 4;
  m->sent_ms = millis();
  MSUI::onEvent(MSUI::EV_MESSAGE);
  return ok;
}

void UITask::checkTimeouts() {
  uint32_t now = millis();
  for (int i = 0; i < _msg_count; i++) {
    MSMessage* m = (MSMessage*) message(i);
    if (m->kind == 1 && (m->status == 1 || m->status == 2) && m->timeout_ms > 0 && now - m->sent_ms > m->timeout_ms) {
      m->status = 4;
      _seq++;
      MSUI::onEvent(MSUI::EV_MESSAGE);
    }
  }
}

void UITask::notify(UIEventType t) {
  (void)t;
  _seq++;
}

void UITask::loop() {
  static uint32_t next_check = 0;
  if (millis() > next_check) { checkTimeouts(); next_check = millis() + 500; }
  MSConsole::loop();
  MSUplink::loop();
  MSUI::loop();
}

bool UITask::appConnected() const { return bluetooth_interface.isConnected(); }
