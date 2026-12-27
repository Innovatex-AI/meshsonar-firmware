// MeshSonar Firmware (GPL-3.0). Phase 6 radio tools: noise floor trend and the channel scan (see MSRfTools.h).
//
// How the channel scan keeps the mesh safe. MeshCore's mesh loop and this UI loop run on the same task, one after the
// other, so the scan never has to stop MeshCore: each step (one channel, about 25-45 ms) runs inside the UI loop and
// puts the radio back on the mesh frequency, in receive, before it returns. MeshCore therefore never runs while the
// radio sits on a scan channel, and nothing it sends can go out anywhere but the mesh frequency. The scan itself never
// transmits. A step only starts when the radio is idle in receive (no packet arriving, no interrupt pending, nothing
// being sent); between steps the mesh gets 60 ms on its own frequency. Packets that arrive while a step is away are
// missed, which is why the screen says "Mesh paused". Only the frequency is changed: SF, bandwidth, coding rate and TX
// power are never touched; at the stop the saved frequency is written back and all four read back for the check.
//
// While scanning, the radio listens with no interrupt line mapped (DIO1 mask 0): MeshCore's receive interrupt cannot
// fire for a packet heard on a scan channel, so no foreign packet ever reaches the mesh. Activity is read by polling the
// chip's IRQ register: a LoRa preamble seen during the RSSI dwell, or a CAD (channel activity detection, LoRa symbols
// at the mesh's SF and bandwidth) run with the same no-interrupt mapping, when 4 symbols fit in 40 ms (SF7-SF10 at
// 62.5 kHz, SF7-SF11 at 125 kHz, ...). Slower settings get RSSI only (a CAD at SF12 / 62.5 kHz takes over 250 ms).
#include "MSRfTools.h"
#include "MSDrive.h"
#include <Arduino.h>
#include <esp_heap_caps.h>
#include <target.h>
#include <math.h>
#include <SPIFFS.h>
#include "MSFsWriter.h"

extern RADIO_CLASS radio;   // the SX1262 itself (variants/heltec_v4*/target.cpp)

#ifdef USE_LR1110
// ThinkNode M9. The same steps with the LR1110's names. No activity check there: RadioLib always puts its result on the
// interrupt line, where MeshCore would take it for a packet. Preambles heard while measuring still count.
#define SCAN_RX_DONE RADIOLIB_LR11X0_IRQ_RX_DONE
#define SCAN_HEARD (RADIOLIB_LR11X0_IRQ_PREAMBLE_DETECTED | RADIOLIB_LR11X0_IRQ_SYNC_WORD_HEADER_VALID)
#define SCAN_RECEIVE LR1110::startReceive
#define SCAN_NO_TIMEOUT RADIOLIB_LR11X0_RX_TIMEOUT_INF
#define SCAN_RSSI(r) radio.getRssiInst(&r)          // getRSSI() would take the radio out of receive
#else
#define SCAN_RX_DONE RADIOLIB_SX126X_IRQ_RX_DONE
#define SCAN_HEARD (RADIOLIB_SX126X_IRQ_PREAMBLE_DETECTED | RADIOLIB_SX126X_IRQ_HEADER_VALID)
#define SCAN_RECEIVE SX1262::startReceive
#define SCAN_NO_TIMEOUT RADIOLIB_SX126X_RX_TIMEOUT_INF
#define SCAN_RSSI(r) r = radio.getRSSI(false)
#endif

namespace MSRfTools {

// ------------------------------------------------------------------ noise floor trend
static int8_t* ring = nullptr;        // NOISE_MINUTES, PSRAM
static uint32_t last_min = 0;         // minute index (millis / 60000) of the newest slot written
static bool have_any = false;
static uint32_t n_samples = 0, next_sample_ms = 60000;

// Minutes are counted from a fixed base so a history restored after a restart can sit before this boot's minute 0.
static const uint32_t MIN_BASE = 2000000;
static uint32_t minute_now() { return MIN_BASE + millis() / 60000UL; }

// The 24 h history survives restarts and updates: every 30 min (with the clock set) the minutes are saved with the
// time of the save (background writer); the first sample after a start puts them back where they belong in time.
static const char* NOISE_PATH = "/msnoise.bin";
static const uint32_t CLOCK_OK = 1735689600UL;   // 2025-01-01
static uint32_t last_save_ms = 0;
static bool restored = false;
static void noise_restore();
static void noise_save();

static bool ring_alloc() {
  if (ring) return true;
  ring = (int8_t*) heap_caps_malloc(NOISE_MINUTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (ring) memset(ring, NO_SAMPLE, NOISE_MINUTES);
  return ring != nullptr;
}

int noiseNow() {
  int nf = radio_driver.getNoiseFloor();
  return (nf < 0 && nf > -160) ? nf : 0;
}

static void put(uint32_t m, int8_t v) {
  if (have_any) {   // minutes with no sample between the last one and now stay empty
    uint32_t gap = m - last_min;
    if (gap > (uint32_t)NOISE_MINUTES) gap = NOISE_MINUTES;
    for (uint32_t i = 1; i < gap; i++) ring[(m - gap + i) % NOISE_MINUTES] = NO_SAMPLE;
  }
  ring[m % NOISE_MINUTES] = v;
  last_min = m; have_any = true;
}

bool noiseSampleNow() {
  if (!ring_alloc()) return false;
  int nf = noiseNow();
  if (!nf) return false;
  if (nf < -127) nf = -127;
  if (!restored) noise_restore();
  put(minute_now(), (int8_t)nf);
  if (millis() - last_save_ms > 30UL * 60000) noise_save();
  n_samples++;
  return true;
}

uint32_t noiseSamples() { return n_samples; }

static void noise_save() {
  uint32_t ep = rtc_clock.getCurrentTime();
  if (ep < CLOCK_OK || !ring) return;
  last_save_ms = millis();
  static int8_t* b = nullptr;   // 4 + 1440 B, PSRAM
  if (!b) b = (int8_t*) heap_caps_malloc(4 + NOISE_MINUTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!b) return;
  uint32_t em = ep / 60; memcpy(b, &em, 4);
  noiseMinutes(b + 4, NOISE_MINUTES);   // oldest first, the newest = this minute
  MSFs::replace(NOISE_PATH, b, 4 + NOISE_MINUTES);
}

void noiseSaveNow() { noise_save(); }

static void noise_restore() {
  restored = true;
  uint32_t ep = rtc_clock.getCurrentTime();
  if (ep < CLOCK_OK || !ring_alloc()) return;
  File f = SPIFFS.open(NOISE_PATH, FILE_READ);
  if (!f) return;
  uint32_t em = 0; int8_t* v = (int8_t*) heap_caps_malloc(NOISE_MINUTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  bool ok = v && f.read((uint8_t*)&em, 4) == 4 && f.read((uint8_t*)v, NOISE_MINUTES) == NOISE_MINUTES;
  f.close();
  uint32_t now_em = ep / 60;
  if (ok && now_em >= em && now_em - em < (uint32_t)NOISE_MINUTES) {
    uint32_t elapsed = now_em - em, last = minute_now() - elapsed;   // the saved newest minute in this boot's count
    for (int j = 0; j < NOISE_MINUTES; j++) {
      if (v[j] == NO_SAMPLE) continue;
      uint32_t m = last - (uint32_t)(NOISE_MINUTES - 1 - j);
      ring[m % NOISE_MINUTES] = v[j];
      if (!have_any || m > last_min) last_min = m;
      have_any = true;
    }
    Serial.printf("NOISE history restored (%lu min old)\n", (unsigned long)elapsed);
  }
  if (v) heap_caps_free(v);
}

void noiseMinutes(int8_t* out, int n) {
  if (n > NOISE_MINUTES) n = NOISE_MINUTES;
  uint32_t now_m = minute_now();
  for (int i = 0; i < n; i++) {
    uint32_t m = now_m - (n - 1 - i);
    bool ok = ring && have_any && m <= last_min && last_min - m < (uint32_t)NOISE_MINUTES && m <= now_m;
    out[i] = ok ? ring[m % NOISE_MINUTES] : NO_SAMPLE;
  }
}

void noiseHours(Hour out[24]) {
  static int8_t* mins = nullptr;   // 1440 B scratch, PSRAM
  if (!mins) mins = (int8_t*) heap_caps_malloc(NOISE_MINUTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!mins) { for (int h = 0; h < 24; h++) out[h] = { 0, 0, 0, 0 }; return; }
  noiseMinutes(mins, NOISE_MINUTES);
  for (int h = 0; h < 24; h++) {
    int sum = 0, n = 0, lo = 0, hi = -200;
    for (int i = h * 60; i < h * 60 + 60; i++) {
      int v = mins[i]; if (v == NO_SAMPLE) continue;
      sum += v; n++; if (!lo || v < lo) lo = v; if (v > hi) hi = v;
    }
    out[h].n = n;
    out[h].avg = n ? (int8_t)lroundf((float)sum / n) : 0;
    out[h].lo = n ? lo : 0; out[h].hi = n ? hi : 0;
  }
}

bool noiseSummary(int& lo, int& avg, int& hi) {
  Hour h[24]; noiseHours(h);
  long sum = 0; int n = 0; lo = 0; hi = -200;
  for (int i = 0; i < 24; i++) {
    if (!h[i].n) continue;
    sum += (long)h[i].avg * h[i].n; n += h[i].n;
    if (!lo || h[i].lo < lo) lo = h[i].lo;
    if (h[i].hi > hi) hi = h[i].hi;
  }
  if (!n) { lo = avg = hi = 0; return false; }
  avg = (int)lroundf((float)sum / n);
  return true;
}

// ------------------------------------------------------------------ channel scan
static const uint32_t STEP_GAP_MS = 60;     // the mesh's own time on its frequency between two steps
static const uint32_t DWELL_SAMPLES = 8;    // RSSI samples per step, 2 ms apart
static Chan* ch = nullptr;                  // SCAN_MAX, PSRAM
static MSRf::Band band = { 0, 0, 0, "" };
static bool on = false, cad_on = false, restored_ok = false;
static uint32_t t_start = 0, t_next = 0, sweeps = 0, max_step = 0, skips = 0;
static int k_next = 0, mesh_idx = -1;
static Stop stop_why = ST_NONE;
static float s_freq = 0, s_bw = 0; static uint8_t s_sf = 0, s_cr = 0;   // saved at the start

const char* stopText(Stop s) {
  switch (s) {
    case ST_USER: return "stopped";
    case ST_TIMEOUT: return "stopped after 60 s";
    case ST_LEFT_PAGE: return "stopped when you left the page";
    case ST_ERROR: return "stopped: the radio refused a setting";
    default: return "";
  }
}

bool scanStart(const char** why_not) {
  static const char* w;
  if (on) return true;
  if (MSDrive::state() != MSDrive::IDLE) { w = "A drive is running: stop it first (the scan would miss its echoes)."; if (why_not) *why_not = w; return false; }
  if (!ch) ch = (Chan*) heap_caps_calloc(MSRf::SCAN_MAX, sizeof(Chan), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!ch) { w = "Not enough memory for the scan."; if (why_not) *why_not = w; return false; }
  s_freq = radio.freqMHz; s_bw = radio.bandwidthKhz; s_sf = radio.spreadingFactor; s_cr = radio.codingRate;
  band = MSRf::scanBand(s_freq);
  mesh_idx = MSRf::bandIndex(band, s_freq);
  memset(ch, 0, MSRf::SCAN_MAX * sizeof(Chan));
#ifndef USE_LR1110
  cad_on = MSRf::cadPractical(s_sf, s_bw);
#endif
  sweeps = 0; max_step = 0; skips = 0; k_next = 0;
  t_start = millis(); t_next = t_start;
  restored_ok = false; stop_why = ST_NONE; on = true;
  Serial.printf("SCAN start %s, %d channels, mesh %.3f MHz BW %.1f SF%u, activity check %s\n", band.name, band.n, s_freq, s_bw, s_sf, cad_on ? "CAD" : "off (too slow at this SF/BW)");
  return true;
}

// back on the mesh frequency, in receive with MeshCore's own interrupt set-up (CustomSX1262::startReceive)
static bool back_to_mesh() {
  radio.standby();
  int e1 = radio.setFrequency(s_freq);
  int e2 = radio.startReceive();
  return e1 == RADIOLIB_ERR_NONE && e2 == RADIOLIB_ERR_NONE;
}

void scanStop(Stop why) {
  if (!on) return;
  on = false; stop_why = why;
  bool ok = back_to_mesh();
  if (!ok) { delay(5); ok = back_to_mesh(); }   // once more before giving up
  restored_ok = ok && radio.freqMHz == s_freq && radio.bandwidthKhz == s_bw && radio.spreadingFactor == s_sf && radio.codingRate == s_cr
                && radio_driver.isInRecvMode();
  Serial.printf("SCAN stop (%s) after %lu sweeps; radio %.3f MHz BW %.1f SF%u CR%u, receive %s -> %s\n", stopText(why),
                (unsigned long)sweeps, radio.freqMHz, radio.bandwidthKhz, radio.spreadingFactor, radio.codingRate + 4,
                radio_driver.isInRecvMode() ? "on" : "off", restored_ok ? "restored" : "NOT RESTORED");
}

bool scanning() { return on; }
uint32_t scanLeftMs() { if (!on) return 0; uint32_t e = millis() - t_start; return e >= SCAN_MAX_MS ? 0 : SCAN_MAX_MS - e; }
Stop lastStop() { return stop_why; }
MSRf::Band scanBand() { return band; }
const Chan* scanChannels() { return band.n ? ch : nullptr; }
int scanMeshIndex() { return mesh_idx; }
uint32_t scanSweeps() { return sweeps; }
bool scanCadOn() { return cad_on; }
uint32_t scanMaxStepMs() { return max_step; }
uint32_t scanSkips() { return skips; }
bool scanRestored(float& f, float& bw, uint8_t& sf, uint8_t& cr) { f = s_freq; bw = s_bw; sf = s_sf; cr = s_cr + 4; return restored_ok; }

// the radio is idle in receive: no packet arriving or waiting, nothing being sent
static bool radio_idle() {
  if (!radio_driver.isInRecvMode()) return false;               // sending, or MeshCore has not restarted receive yet
  if (digitalRead(P_LORA_DIO_1) == HIGH) return false;          // an interrupt is waiting for MeshCore
  if (radio.isReceiving()) return false;                        // preamble or header seen: a packet is arriving
  return (radio.getIrqFlags() & SCAN_RX_DONE) == 0;
}

static void step() {
  if (!radio_idle()) { skips++; t_next = millis() + 15; return; }
  uint32_t t0 = millis();
  int k = k_next;
  float f = MSRf::bandFreq(band, k);
  bool act = false;
  float sum = 0, peak = -200, last = 0; int n = 0;
  radio.standby();
  bool ok = radio.setFrequency(f) == RADIOLIB_ERR_NONE;
  // receive with no interrupt line: nothing heard here can reach MeshCore
  if (ok) ok = radio.SCAN_RECEIVE(SCAN_NO_TIMEOUT,
                                          (1UL << RADIOLIB_IRQ_PREAMBLE_DETECTED) | (1UL << RADIOLIB_IRQ_HEADER_VALID) | (1UL << RADIOLIB_IRQ_RX_DONE),
                                          0, 0) == RADIOLIB_ERR_NONE;
  if (ok) {
    delayMicroseconds(1000);   // RSSI settles
    for (uint32_t i = 0; i < DWELL_SAMPLES; i++) {
      float r = -120; SCAN_RSSI(r);
      sum += r; n++; if (r > peak) peak = r;
      if (i + 1 < DWELL_SAMPLES) delay(2);
    }
    last = sum / n;
    if (radio.getIrqFlags() & SCAN_HEARD) act = true;
#ifndef USE_LR1110
    if (cad_on && !act) {
      ChannelScanConfig_t cfg;
      cfg.cad.symNum = RADIOLIB_SX126X_CAD_PARAM_DEFAULT; cfg.cad.detPeak = RADIOLIB_SX126X_CAD_PARAM_DEFAULT;
      cfg.cad.detMin = RADIOLIB_SX126X_CAD_PARAM_DEFAULT; cfg.cad.exitMode = RADIOLIB_SX126X_CAD_PARAM_DEFAULT;
      cfg.cad.timeout = 0; cfg.cad.irqFlags = RADIOLIB_IRQ_CAD_DEFAULT_FLAGS; cfg.cad.irqMask = 0;   // no interrupt line
      if (radio.startChannelScan(cfg) == RADIOLIB_ERR_NONE) {
        uint32_t limit = (uint32_t)(MSRf::symbolMs(s_sf, s_bw) * 4.0f) + 15, c0 = millis();
        uint32_t irq = 0;
        while (millis() - c0 < limit) { irq = radio.getIrqFlags(); if (irq & RADIOLIB_SX126X_IRQ_CAD_DONE) break; delayMicroseconds(500); }
        if (irq & RADIOLIB_SX126X_IRQ_CAD_DETECTED) act = true;
      }
    }
#endif
  }
  bool back = back_to_mesh();
  uint32_t dt = millis() - t0;
  if (dt > max_step) max_step = dt;
  if (!ok || !back) {
    Serial.printf("SCAN error at %.3f MHz (set %d, back %d)\n", f, ok, back);
    scanStop(ST_ERROR);
    return;
  }
  Chan& c = ch[k];
  int16_t l10 = (int16_t)lroundf(last * 10), p10 = (int16_t)lroundf(peak * 10);
  c.avg10 = c.sweeps ? (int16_t)(((int32_t)c.avg10 * c.sweeps + l10) / (c.sweeps + 1)) : l10;
  c.last10 = l10;
  if (!c.sweeps || p10 > c.peak10) c.peak10 = p10;
  c.sweeps++;
  if (act) c.act++;
  if (++k_next >= band.n) { k_next = 0; sweeps++; }
  t_next = millis() + STEP_GAP_MS;
}

void loop(uint32_t now) {
  if ((int32_t)(now - next_sample_ms) >= 0) { next_sample_ms = now + 60000; noiseSampleNow(); }
  if (!on) return;
  if (now - t_start >= SCAN_MAX_MS) { scanStop(ST_TIMEOUT); return; }
  if ((int32_t)(now - t_next) >= 0) step();
}

}  // namespace MSRfTools
