// MeshSonar touch UI. Plugs into MeshCore's companion_radio example through AbstractUITask, the same
// interface the stock UI uses. The mesh code itself is untouched.
#pragma once

#include <MeshCore.h>
#include <helpers/ui/DisplayDriver.h>
#include <helpers/SensorManager.h>
#include <helpers/MultiSerialInterface.h>
#include <Arduino.h>

#include "AbstractUITask.h"
#include "NodePrefs.h"

struct MSMessage {
  uint8_t  kind;          // 0 = DM in, 1 = DM out, 2 = channel in, 3 = channel out
  uint8_t  status;        // out only: 0 sending, 1 sent (flood), 2 sent (direct), 3 delivered, 4 failed
  int8_t   snr4;          // in only: SNR x4
  uint8_t  hops;
  uint8_t  key[6];        // DM: contact public key prefix; channel: key[0] = channel index
  char     peer[32];      // contact or channel name
  char     text[164];
  uint32_t ts;            // RTC time
  uint32_t ack;           // out DM: expected ACK
  uint32_t sent_ms;
  uint32_t timeout_ms;
};

class UITask : public AbstractUITask {
public:
  UITask(mesh::MainBoard* board, MultiSerialInterface* serial) : AbstractUITask(board, serial) { }

  void begin(DisplayDriver* display, SensorManager* sensors, NodePrefs* node_prefs);

  // AbstractUITask
  void notify(UIEventType t = UIEventType::none) override;
  void loop() override;

  // MyMesh::Listener
  void onMessageRecv(mesh::Packet* pkt, const ContactInfo& from, uint8_t txt_type, uint32_t sender_timestamp, const char* text) override;
  void onChannelMessageRecv(mesh::Packet* pkt, ChannelDetails& channel_details, const char* text) override;
  void onQueueSizeChanged(int msgcount) override;
  void onDiscoveredContact(ContactInfo& contact, bool is_new, uint8_t path_len, const uint8_t* path) override;
  void onACKRecv(uint32_t ack_crc) override;

  // used by the UI module
  SensorManager* sensors() const { return _sensors; }
  NodePrefs* prefs() const { return _prefs; }
  mesh::MainBoard* board() const { return _board; }
  bool bleOn() const { return isBluetoothEnabled(); }
  bool appConnected() const;   // the phone app over Bluetooth (the uplink tap also counts as an interface)
  void setBle(bool on) { if (on) enableBluetooth(); else disableBluetooth(); }

  int  messageCount() const { return _msg_count; }
  const MSMessage* message(int i) const;    // 0 = oldest
  int  unread() const { return _unread; }
  void markRead() { _unread = 0; }
  uint32_t changeSeq() const { return _seq; }
  uint32_t lastRxMillis() const { return _last_rx_ms; }

  bool sendDM(const uint8_t* key_prefix, const char* text);
  bool sendChannel(int channel_idx, const char* text);

private:
  DisplayDriver* _display = nullptr;
  SensorManager* _sensors = nullptr;
  NodePrefs* _prefs = nullptr;
  MSMessage* _msgs = nullptr;
  int _msg_head = 0, _msg_count = 0;
  int _unread = 0;
  uint32_t _seq = 1;
  uint32_t _last_rx_ms = 0;

  MSMessage* pushMessage();
  void checkTimeouts();
};
