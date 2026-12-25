// MSBleNimble: see MSBleNimble.h. Ported from MeshCore's SerialBLEv2Interface (MeshCore pull request #3633,
// https://github.com/meshcore-dev/MeshCore/pull/3633), MeshCore contributors, MIT licence.
#ifdef MS_BLE_NIMBLE
#include "MSBleNimble.h"
#include "esp_mac.h"
#include "esp_coexist.h"
#include <nvs.h>

extern "C" void ble_gatts_set_clt_cfg_perm_flags(uint8_t flags);   // NimBLE host, missing from its public headers

static_assert(MYNEWT_VAL(BLE_STORE_MAX_CSFCS) >= MYNEWT_VAL(BLE_STORE_MAX_BONDS) && MYNEWT_VAL(BLE_STORE_MAX_CCCDS) >= 2 * MYNEWT_VAL(BLE_STORE_MAX_BONDS),
              "fewer records than pairings: pairing a second phone would delete the first (platformio.ini [ms_nimble])");

#define ADVERT_CHECK_INTERVAL    1000   // millis
#define BLE_RETRY_THROTTLE_MS    10     // back off when the stack is out of TX buffers

// bonds made by the old Bluedroid stack are useless to NimBLE, free their NVS space
static void eraseBluedroidBonds() {
  nvs_handle_t h;
  size_t used = 0;
  if (nvs_open("bt_config.conf", NVS_READONLY, &h) != ESP_OK) return;
  nvs_get_used_entry_count(h, &used);
  nvs_close(h);
  if (used > 0 && nvs_open("bt_config.conf", NVS_READWRITE, &h) == ESP_OK) {
    nvs_erase_all(h);
    nvs_commit(h);
    nvs_close(h);
  }
}

void MSBleNimble::begin(const char* prefix, char* name, uint32_t pin_code) {
  _pin_code = pin_code;

  uint8_t addr[8];
  memset(addr, 0, sizeof(addr));
  esp_efuse_mac_get_default(addr);
  char dev_name[32+16];
  makeBLEName(dev_name, sizeof(dev_name), prefix, name, addr, true);

  eraseBluedroidBonds();

  NimBLEDevice::init(dev_name);
  NimBLEDevice::setMTU(BLE_MAX_MTU);
  NimBLEDevice::setSecurityAuth(true, true, true);   // bonding, MITM, secure connections
  NimBLEDevice::setSecurityIOCap(BLE_HS_IO_DISPLAY_ONLY);
  NimBLEDevice::setSecurityPasskey(pin_code);
  // phones use private addresses, so the identity key is needed to recognise them on reconnect
  NimBLEDevice::setSecurityInitKey(BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID);
  NimBLEDevice::setSecurityRespKey(BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID);

  // like Bluefruit on nRF52: subscribing needs an authenticated link, so the phone's first request is
  // rejected with Insufficient Authentication and the phone starts pairing (Apple guidelines 11.10)
  ble_gatts_set_clt_cfg_perm_flags(BLE_ATT_F_READ | BLE_ATT_F_WRITE | BLE_ATT_F_WRITE_ENC | BLE_ATT_F_WRITE_AUTHEN);

  pServer = NimBLEDevice::createServer();
  pServer->setCallbacks(this, false);

  NimBLEService* pService = pServer->createService(BLE_UART_SERVICE_UUID);
  pTxCharacteristic = pService->createCharacteristic(BLE_UART_TX_UUID,
      NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::READ_ENC | NIMBLE_PROPERTY::READ_AUTHEN | NIMBLE_PROPERTY::NOTIFY);
  // write with response, as MeshCore's Bluedroid interface (PROPERTY_WRITE, ESP_GATT_PERM_WRITE_ENC_MITM), plus write
  // without response (2026-12-05): with responses only, a map pack moved at 1.6 KB/s from a Mac (47 min for 4.4 MB);
  // file transfers may now stream without waiting per frame and rely on the FX offset rewind. Apps that write with
  // response are unchanged; the encryption requirement covers both.
  NimBLECharacteristic* pRxCharacteristic = pService->createCharacteristic(BLE_UART_RX_UUID,
      NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR | NIMBLE_PROPERTY::WRITE_ENC | NIMBLE_PROPERTY::WRITE_AUTHEN);
  pRxCharacteristic->setCallbacks(this);
  pTxCharacteristic->setCallbacks(this);   // for onSubscribe()

  NimBLEAdvertising* pAdvertising = NimBLEDevice::getAdvertising();
  pAdvertising->addServiceUUID(BLE_UART_SERVICE_UUID);
  pAdvertising->addTxPower();
  pAdvertising->setMinInterval(BLE_ADV_INTERVAL_MIN);
  pAdvertising->setMaxInterval(BLE_ADV_INTERVAL_MAX);
  pAdvertising->setPreferredParams(MSBleTiming::range(0).min, MSBleTiming::range(0).max);
  pAdvertising->enableScanResponse(true);
  pAdvertising->setName(dev_name);
}

void MSBleNimble::setPin(uint32_t pin_code) {
  _pin_code = pin_code;
  NimBLEDevice::setSecurityPasskey(pin_code);
}

// -------- NimBLEServerCallbacks methods

uint32_t MSBleNimble::onPassKeyDisplay() {
  return _pin_code;   // static passkey, shown on the radio's screen / known to the user
}

void MSBleNimble::onConnect(NimBLEServer* pServer, NimBLEConnInfo& connInfo) {
  BLE_DEBUG_PRINTLN("onConnect(), conn_handle=%d", connInfo.getConnHandle());
  _conn_handle = connInfo.getConnHandle();
  pServer->setDataLen(_conn_handle, BLE_DLE_MAX_TX_OCTETS);   // before the MTU exchange (Apple guidelines 11.11)
  // don't rely on the phone to ask; once settled (even at 23) frames too big for it can be dropped
  auto done = [](uint16_t, const ble_gatt_error*, uint16_t, void* arg) { ((MSBleNimble*)arg)->_mtu_done = true; return 0; };
  if (ble_gattc_exchange_mtu(_conn_handle, done, this) != 0) _mtu_done = true;   // eg. the phone already did it
}

void MSBleNimble::onDisconnect(NimBLEServer* pServer, NimBLEConnInfo& connInfo, int reason) {
  BLE_DEBUG_PRINTLN("onDisconnect(), reason=0x%02X", reason);
  deviceConnected = false;
  _subscribed = false;
  _mtu_done = false;
  _conn_handle = BLE_HS_CONN_HANDLE_NONE;
}

void MSBleNimble::onMTUChange(uint16_t MTU, NimBLEConnInfo& connInfo) {
  BLE_DEBUG_PRINTLN("onMTUChange(), mtu=%d", MTU);
}

void MSBleNimble::onAuthenticationComplete(NimBLEConnInfo& connInfo) {
  if (connInfo.isEncrypted() && connInfo.isAuthenticated()) {
    BLE_DEBUG_PRINTLN("onAuthenticationComplete() - success");
    _conn_handle = connInfo.getConnHandle();   // bonded peers can encrypt before onConnect() arrives
    deviceConnected = true;
    _timing.linkUp(millis());
    askTiming();
  } else {
    BLE_DEBUG_PRINTLN("onAuthenticationComplete() - failure");
    pServer->disconnect(connInfo);
  }
}

void MSBleNimble::askTiming() {
  MSBleTiming::Range r = MSBleTiming::range(_timing.current);
  pServer->updateConnParams(_conn_handle, r.min, r.max, BLE_SLAVE_LATENCY, BLE_CONN_SUP_TIMEOUT);
}

void MSBleNimble::printLink() const {
  uint16_t h = _conn_handle;
  if (h == BLE_HS_CONN_HANDLE_NONE) { Serial.println("BLE no phone connected"); return; }
  NimBLEConnInfo i = pServer->getPeerInfoByHandle(h);
  Serial.printf("BLE interval=%u.%02u ms latency=%u mtu=%u waiting=%u bytes, longest wait %lu ms, new timings asked %u, before Wi-Fi %d\n",
    i.getConnInterval() * 5 / 4, i.getConnInterval() * 125 % 100, i.getConnLatency(), i.getMTU(), send_queue.used(),
    (unsigned long)_timing.worst_ms, _timing.changes, _prefer);
}

// -------- NimBLECharacteristicCallbacks methods

void MSBleNimble::onWrite(NimBLECharacteristic* pCharacteristic, NimBLEConnInfo& connInfo) {
  NimBLEAttValue value = pCharacteristic->getValue();

  if (value.size() == 0 || value.size() > MAX_FRAME_SIZE) {
    BLE_DEBUG_PRINTLN("ERROR: onWrite(), bad frame len=%d", value.size());
  } else if (!recv_queue.push(value.data(), value.size())) {
    BLE_DEBUG_PRINTLN("ERROR: onWrite(), recv_queue is full!");
  }
}

void MSBleNimble::onSubscribe(NimBLECharacteristic* pCharacteristic, NimBLEConnInfo& connInfo, uint16_t subValue) {
  BLE_DEBUG_PRINTLN("onSubscribe(), subValue=%d", subValue);
  _subscribed = subValue & 1;
}

// ---------- public methods

void MSBleNimble::clearBuffers() {
  recv_queue.clear();
  send_queue.clear();
  _timing.sent();
  _last_retry = 0;
}

void MSBleNimble::enable() {
  if (_isEnabled) return;

  _isEnabled = true;
  clearBuffers();

  pServer->advertiseOnDisconnect(true);
  NimBLEDevice::startAdvertising();
}

void MSBleNimble::disable() {
  _isEnabled = false;

  BLE_DEBUG_PRINTLN("MSBleNimble::disable");

  pServer->advertiseOnDisconnect(false);
  NimBLEDevice::stopAdvertising();
  if (_conn_handle != BLE_HS_CONN_HANDLE_NONE) {
    pServer->disconnect(_conn_handle);
  }
  deviceConnected = false;
}

size_t MSBleNimble::writeFrame(const uint8_t src[], size_t len) {
  if (len > MAX_FRAME_SIZE) {
    BLE_DEBUG_PRINTLN("writeFrame(), frame too big, len=%d", len);
    return 0;
  }

  if (deviceConnected && len > 0) {
    if (!send_queue.push(src, len)) {
      BLE_DEBUG_PRINTLN("writeFrame(), send_queue is full!");
      return 0;
    }
    return len;
  }
  return 0;
}

bool MSBleNimble::isWriteBusy() const {
  return send_queue.used() >= BLE_FRAME_QUEUE_SIZE * 2 / 3;
}

size_t MSBleNimble::checkRecvFrame(uint8_t dest[]) {
  if (!deviceConnected) {
    if (oldDeviceConnected) {
      clearBuffers();
      oldDeviceConnected = false;
      if (_prefer) { _prefer = false; esp_coex_preference_set(ESP_COEX_PREFER_BALANCE); }
    }
    // NimBLE drops the disconnect event of a link lost before onConnect() (eg. stale bond), so advertising never restarts.
    // Workaround for NimBLE-Arduino <= 2.5.1 (fixed upstream by h2zero/NimBLE-Arduino#1104, see #1082).
    if (_isEnabled && millis() - _last_adv_check >= ADVERT_CHECK_INTERVAL) {
      _last_adv_check = millis();
      if (pServer->getConnectedCount() == 0 && !NimBLEDevice::getAdvertising()->isAdvertising()) {
        NimBLEDevice::startAdvertising();
      }
    }
    return 0;
  }
  oldDeviceConnected = true;

  unsigned long now = millis();
  if (!send_queue.isEmpty() && _subscribed && _timing.starved(now)) {   // MSBleTiming.h: events lost to another link
    Serial.printf("BLE link starved, asking for timing %u\n", _timing.current);
    askTiming();
  }
  _timing.calm(now);
  if (_timing.prefer != _prefer) {
    _prefer = _timing.prefer;
    esp_coex_preference_set(_prefer ? ESP_COEX_PREFER_BT : ESP_COEX_PREFER_BALANCE);
    Serial.printf("BLE %s\n", _prefer ? "slow, goes before Wi-Fi" : "calm, equal shares with Wi-Fi");
  }
  if (!send_queue.isEmpty()   // first, check send queue
    && _subscribed            // notify() to a conn handle skips the CCCD check
    && (_last_retry == 0 || now - _last_retry >= BLE_RETRY_THROTTLE_MS)
  ) {
    const SerialBLEFrame& frame = send_queue.peek();
    uint16_t mtu = pServer->getPeerMTU(_conn_handle);

    if (frame.len + 3 > mtu) {
      if (_mtu_done) {   // else: MTU exchange not done yet, wait for it
        BLE_DEBUG_PRINTLN("writeBytes: sz=%d exceeds MTU, dropped", (uint32_t)frame.len);
        send_queue.pop();
      }
    } else if (pTxCharacteristic->notify(frame.buf, frame.len, _conn_handle)) {
      BLE_DEBUG_PRINTLN("writeBytes: sz=%d, hdr=%d", (uint32_t)frame.len, (uint32_t)frame.buf[0]);
      _last_retry = 0;
      send_queue.pop();
      _timing.sent();
    } else {
      _last_retry = now;   // stack out of buffers, back off
    }
  }

  if (!recv_queue.isEmpty()) {
    size_t len = recv_queue.peek().len;
    memcpy(dest, recv_queue.peek().buf, len);
    recv_queue.pop();
    BLE_DEBUG_PRINTLN("readBytes: sz=%d, hdr=%d", (uint32_t) len, (uint32_t) dest[0]);
    return len;
  }
  return 0;
}

bool MSBleNimble::isConnected() const {
  return deviceConnected;
}

#endif
