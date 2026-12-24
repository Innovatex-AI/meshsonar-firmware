// MSBleNimble: MeshCore companion Bluetooth link (Nordic UART service) on NimBLE-Arduino instead of Bluedroid, to free
// internal RAM on the Heltec V4 (ESP32-S3, 2 MB PSRAM).
//
// Ported from MeshCore's SerialBLEv2Interface (helpers/blev2/esp32/SerialBLEv2Interface.* and helpers/blev2/SerialBLECommon.h),
// MeshCore pull request #3633 (https://github.com/meshcore-dev/MeshCore/pull/3633), MeshCore contributors, MIT licence
// (core/MeshCore/license.txt). MeshSonar changes: class renamed, the common header folded in, RX is write-with-response only
// (as the Bluedroid interface), slave latency 0, the passkey can be changed at run time (setPin), built only with
// -D MS_BLE_NIMBLE. Used in place of MeshCore's SerialBLEInterface through src/board/ble_shim (scripts/ms_nimble.py).
#pragma once

#include <helpers/BaseSerialInterface.h>
#include <NimBLEDevice.h>
#include "MSBleTiming.h"
#include <stdio.h>
#include <string.h>

// Nordic UART service
#define BLE_UART_SERVICE_UUID  "6E400001-B5A3-F393-E0A9-E50E24DCCA9E"
#define BLE_UART_RX_UUID       "6E400002-B5A3-F393-E0A9-E50E24DCCA9E"
#define BLE_UART_TX_UUID       "6E400003-B5A3-F393-E0A9-E50E24DCCA9E"

// Units: interval=1.25ms, timeout=10ms
// the connection interval comes from MSBleTiming::range()
#define BLE_SLAVE_LATENCY          0
#define BLE_CONN_SUP_TIMEOUT       500

// Units: advertising interval=0.625ms
#define BLE_ADV_INTERVAL_MIN       32
#define BLE_ADV_INTERVAL_MAX       338

#define BLE_MAX_MTU                247
#define BLE_DLE_MAX_TX_OCTETS      251

#define BLE_FRAME_QUEUE_SIZE       2048   // bytes: frames are packed by size (11 full 176-byte frames, more small ones)

// name is IN/OUT: "@@MAC" is replaced by the address in hex, printed addr[0] first (or addr[5] first if reversed)
inline void makeBLEName(char* dev_name, size_t size, const char* prefix, char* name, const uint8_t addr[6], bool reversed) {
  if (strcmp(name, "@@MAC") == 0) {
    for (int i = 0; i < 6; i++) {
      sprintf(&name[i * 2], "%02X", addr[reversed ? 5 - i : i]);
    }
  }
  snprintf(dev_name, size, "%s%s", prefix, name);
}

struct SerialBLEFrame {
  uint8_t len;
  const uint8_t* buf;
};

// single producer / single consumer ring, so the BLE task may push while the main loop pops (and clears).
// Frames are stored as [len][bytes] and never wrap, so peek() hands out one contiguous buffer.
template <uint16_t N>
class SerialBLEFrameQueue {
  static_assert(N > 2 * (MAX_FRAME_SIZE + 1), "queue too small");   // any frame fits once empty
  static const uint8_t WRAP = 0xFF;   // as a length: rest of the buffer unused, continue at 0
  static_assert(MAX_FRAME_SIZE < WRAP, "frame lengths must fit a byte below WRAP");
  uint8_t _buf[N];
  volatile uint16_t _head = 0, _tail = 0;   // read and write offsets, equal when empty

public:
  void clear() { _head = _tail; }
  bool isEmpty() const { return _head == _tail; }
  uint16_t used() const { uint16_t h = _head, t = _tail; return t >= h ? t - h : N - h + t; }

  // caller ensures len <= MAX_FRAME_SIZE
  bool push(const uint8_t* src, size_t len) {
    uint16_t h = _head, t = _tail, need = len + 1, at = t;
    if (t < h) {
      if (need >= h - t) return false;   // a full ring must not look empty
    } else if (N - t < need + (h == 0)) {
      if (need >= h) return false;
      at = 0;
    }
    _buf[at] = len;
    memcpy(&_buf[at + 1], src, len);
    if (at != t) _buf[t] = WRAP;
    __sync_synchronize();
    _tail = (at + need) % N;
    return true;
  }
  SerialBLEFrame peek() const {
    uint16_t h = _head;
    if (_buf[h] == WRAP) h = 0;
    return { _buf[h], &_buf[h + 1] };
  }
  void pop() {
    uint16_t h = _head;
    if (h == _tail) return;
    if (_buf[h] == WRAP) h = 0;
    h = (h + 1 + _buf[h]) % N;
    __sync_synchronize();
    _head = h;
  }
};

#if BLE_DEBUG_LOGGING && ARDUINO
  #include <Arduino.h>
  #define BLE_DEBUG_PRINT(F, ...) Serial.printf("BLE: " F, ##__VA_ARGS__)
  #define BLE_DEBUG_PRINTLN(F, ...) Serial.printf("BLE: " F "\n", ##__VA_ARGS__)
#else
  #define BLE_DEBUG_PRINT(...) {}
  #define BLE_DEBUG_PRINTLN(...) {}
#endif

class MSBleNimble : public BaseSerialInterface, NimBLEServerCallbacks, NimBLECharacteristicCallbacks {
  NimBLEServer *pServer;
  NimBLECharacteristic *pTxCharacteristic;
  bool deviceConnected;
  bool oldDeviceConnected;
  bool _isEnabled;
  bool _subscribed;
  bool _mtu_done;
  uint16_t _conn_handle;
  uint32_t _pin_code;
  unsigned long _last_retry;
  unsigned long _last_adv_check;
  MSBleTiming _timing;
  bool _prefer = false;   // esp_coex_preference_set() is on Bluetooth

  void askTiming();
  SerialBLEFrameQueue<BLE_FRAME_QUEUE_SIZE> recv_queue;
  SerialBLEFrameQueue<BLE_FRAME_QUEUE_SIZE> send_queue;

  void clearBuffers();

protected:
  // NimBLEServerCallbacks methods
  void onConnect(NimBLEServer* pServer, NimBLEConnInfo& connInfo) override;
  void onDisconnect(NimBLEServer* pServer, NimBLEConnInfo& connInfo, int reason) override;
  void onMTUChange(uint16_t MTU, NimBLEConnInfo& connInfo) override;
  uint32_t onPassKeyDisplay() override;
  void onAuthenticationComplete(NimBLEConnInfo& connInfo) override;

  // NimBLECharacteristicCallbacks methods
  void onWrite(NimBLECharacteristic* pCharacteristic, NimBLEConnInfo& connInfo) override;
  void onSubscribe(NimBLECharacteristic* pCharacteristic, NimBLEConnInfo& connInfo, uint16_t subValue) override;

public:
  MSBleNimble() {
    pServer = NULL;
    pTxCharacteristic = NULL;
    deviceConnected = false;
    oldDeviceConnected = false;
    _isEnabled = false;
    _subscribed = false;
    _mtu_done = false;
    _pin_code = 0;
    _last_retry = 0;
    _last_adv_check = 0;
    _conn_handle = BLE_HS_CONN_HANDLE_NONE;
  }

  /**
   * init the BLE interface.
   * @param prefix   a prefix for the device name
   * @param name  IN/OUT - a name for the device (combined with prefix). If "@@MAC", is modified and returned
   * @param pin_code   the BLE security pin (static 6-digit passkey, 0 = 000000)
   */
  void begin(const char* prefix, char* name, uint32_t pin_code);

  // static passkey for the next pairing (bonded phones keep their bond)
  void setPin(uint32_t pin_code);
  void printLink() const;   // console "ble": interval, MTU, longest wait

  // BaseSerialInterface methods
  void enable() override;
  void disable() override;
  bool isEnabled() const override { return _isEnabled; }

  bool isConnected() const override;

  bool isWriteBusy() const override;
  size_t writeFrame(const uint8_t src[], size_t len) override;
  size_t checkRecvFrame(uint8_t dest[]) override;
};
