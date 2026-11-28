// RF tools: spectrum scan (P_SPECTRUM) and signal probe (P_PROBE), reached from Tools. See MSRf.h for the outline.
//
// How the radio is paused and restored (MeshCore is not patched; everything here runs in the Arduino loop task, the same
// task as the_mesh.loop(), so MeshCore never touches the radio while a burst runs):
//   before a burst: only when radio_driver.isInRecvMode() (not transmitting) and the SX1262 IRQ flags show no packet
//                   arriving (RX_DONE / HEADER_VALID / SYNC_WORD_VALID / fresh PREAMBLE_DETECTED);
//   pause:          radio.standby(STDBY_XOSC); snapshot freqMHz, bandwidthKhz, spreadingFactor, codingRate and the
//                   registers 0x0740-0x0741 (LoRa sync word), 0x08AC (RX gain), 0x08B5 (Heltec V4 RX patch);
//                   radio.setDioIrqParams(NONE, NONE) so DIO1 cannot fire MeshCore's receive interrupt;
//   per step:       radio.standby(STDBY_XOSC); radio.setFrequency(f, true); radio.setRx(0xFFFFFF); wait; radio.getRSSI(false)
//                   (GetRssiInst, max of 4 readings). Nothing here can transmit: no TX command is ever issued.
//   after a burst:  radio.standby(); radio.setFrequency(mesh_freq, skip_cal); radio.startReceive() (CustomSX1262's own
//                   override: MeshCore's IRQ flags, packet params, RX continuous); verified by freqMHz == mesh_freq,
//                   both calls returning OK, and the chip mode read in raw SPI (wait_rx: RX within 15 ms). A status that
//                   reads as another mode retries once, then stops the scan with a full restore; a status that cannot be
//                   read at all is counted ("unreadable") and the next mesh packet is the proof (see read_mode).
//   on stop:        radio.standby(); radio.calibrateImage(mesh_freq) (as SX1262::setFrequency did at boot);
//                   radio.setFrequency(mesh_freq, true); registers written back if they differ; radio.startReceive();
//                   every saved value read back and compared, and radio_driver.getPacketsRecv() watched until MeshCore
//                   receives a packet again.
// A burst lasts ~8 ms of steps plus ~5-6 ms for the restore (the TCXO restarts when startReceive leaves STDBY_RC), with at least 25 ms of normal mesh receive between bursts, and the scan stops itself after
// its run time (60 s from the screen), when the page closes, or on any restore error.
#include "MSAppHooks.h"
#include "MSUIPriv.h"
#include "MSRf.h"
#include "MSCmd.h"
#include "MSUplink.h"
#include <Preferences.h>
#include <esp_heap_caps.h>
#include <math.h>

extern RADIO_CLASS radio;          // variants/heltec_v4/target.cpp (CustomSX1262; RADIOLIB_GODMODE gives access to its state)

namespace MSRf {

using MSUI::T;

// ================================================================== spectrum engine
static const int MAXBINS = 1024;
static const int16_t NOVAL = INT16_MIN;
static const uint32_t BURST_US = 8000, BURST_GAP_MS = 25, SETTLE_US = 2000;   // measured on the V4: RSSI reads the -127 floor for ~1.5 ms after RX starts   // BURST_US: time for steps; the restore adds ~5-6 ms (TCXO start)
static const uint16_t BUSY_IRQ = RADIOLIB_SX126X_IRQ_RX_DONE | RADIOLIB_SX126X_IRQ_HEADER_VALID | RADIOLIB_SX126X_IRQ_SYNC_WORD_VALID;

static int16_t* s_cur = nullptr;   // half-dB, last sweep (PSRAM)
static int16_t* s_peak = nullptr;  // half-dB, peak hold (PSRAM)
static float s_f0 = 902.0f, s_f1 = 928.0f, s_step = 0.2f;
static int s_n = 0, s_idx = 0;
static bool s_on = false, s_console = false, s_need_cal = false, s_cal_each = false, s_full_pending = false;
static uint32_t s_started = 0, s_until = 0, s_last_burst = 0, s_busy_since = 0, s_full_since = 0;
static uint32_t s_sweeps = 0, s_bursts = 0, s_waits = 0, s_max_burst_us = 0;
static uint32_t s_seq = 1;
static char s_note[160] = "";                 // last restore result, for the screen and the console
static bool s_restore_ok = true;
static uint32_t s_restored_at = 0, s_rx_at_restore = 0, s_rx_ok_after_ms = 0;
static bool s_rx_watch = false;
static int s_diag = 1;                        // console diagnostics: 0 off, 1 bursts, 2 bursts and every step ("scan diag N")
static uint32_t s_unverified = 0;             // restores where no status byte could be read (see read_mode)

struct Snap { float freq, bw; uint8_t sf, cr; uint8_t sync[2]; uint8_t rxgain, patch; bool valid; };
static Snap snap = {};

static bool alloc_bins() {
  if (s_cur) return true;
  s_cur = (int16_t*) heap_caps_malloc(2 * MAXBINS * sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!s_cur) return false;
  s_peak = s_cur + MAXBINS;
  return true;
}

bool scanning() { return s_on; }
static bool probe_busy();

static void take_snap() {
  snap.freq = radio.freqMHz; snap.bw = radio.bandwidthKhz; snap.sf = radio.spreadingFactor; snap.cr = radio.codingRate;
  radio.readRegister(RADIOLIB_SX126X_REG_LORA_SYNC_WORD_MSB, snap.sync, 2);
  radio.readRegister(RADIOLIB_SX126X_REG_RX_GAIN, &snap.rxgain, 1);
  radio.readRegister(0x08B5, &snap.patch, 1);
  snap.valid = true;
}

// ---- chip mode check
// The first build checked RX with RadioLib's SX126x::getStatus() and on the V4 that returned 0x00 after every restore,
// although MeshCore then received normally (probe heard 3 repeaters). 0x00 is not a valid SX126x status byte (chip mode
// 0 is "unused"), so it was a failed read, not a radio left out of receive. The mode is now read three independent ways
// in raw SPI transactions (BUSY waited for first) and decoded from every byte position the datasheet says carries the
// status: GetStatus (0xC0 + 2 NOPs: bytes 1 and 2), ReadRegister 0x0740 (0x1D, addr, NOP: bytes 1-3) and GetIrqStatus
// (0x12 + 3 NOPs: byte 1). RadioLib's own getStatus() is kept in the diagnostics for comparison.
struct ModeRead { uint8_t lib, gs[3], rr[5], ir[4]; uint8_t busy; int mode; };
static const char* MODE_NAME[8] = { "unused", "rfu", "STBY_RC", "STBY_XOSC", "FS", "RX", "TX", "rfu7" };

static void raw_xfer(const uint8_t* out, uint8_t* in, int n) {
  Module* m = radio.mod;
  uint32_t t = millis();
  while (m->hal->digitalRead(m->gpioPin) && millis() - t < 20) m->hal->yield();   // BUSY low before the transfer
  uint8_t o[8]; memcpy(o, out, n);
  m->hal->spiBeginTransaction();
  m->hal->digitalWrite(m->csPin, m->hal->GpioLevelLow);
  m->hal->spiTransfer(o, n, in);
  m->hal->digitalWrite(m->csPin, m->hal->GpioLevelHigh);
  m->hal->spiEndTransaction();
  t = millis();
  delayMicroseconds(2);
  while (m->hal->digitalRead(m->gpioPin) && millis() - t < 20) m->hal->yield();   // and after it
}

// a status byte: bit 7 reserved 0, bits 6:4 chip mode 2..6; 0x00 / 0xFF are a bus that did not answer
static int status_mode(uint8_t s) {
  if (s == 0x00 || s == 0xFF || (s & 0x80)) return -1;
  int m = (s >> 4) & 7;
  return (m >= 2 && m <= 6) ? m : -1;
}

static int read_mode(ModeRead* r) {
  ModeRead x;
  Module* m = radio.mod;
  x.busy = m->hal->digitalRead(m->gpioPin) ? 1 : 0;
  x.lib = radio.getStatus();
  static const uint8_t GS[3] = { 0xC0, 0x00, 0x00 };
  static const uint8_t RR[5] = { 0x1D, 0x07, 0x40, 0x00, 0x00 };
  static const uint8_t IR[4] = { 0x12, 0x00, 0x00, 0x00 };
  raw_xfer(GS, x.gs, 3);
  raw_xfer(RR, x.rr, 5);
  raw_xfer(IR, x.ir, 4);
  const uint8_t cand[6] = { x.gs[1], x.gs[2], x.rr[1], x.rr[2], x.rr[3], x.ir[1] };
  x.mode = -1;
  for (int i = 0; i < 6; i++) { int md = status_mode(cand[i]); if (md == 5) { x.mode = 5; break; } if (md >= 0 && x.mode < 0) x.mode = md; }
  if (x.mode < 0) x.mode = status_mode(x.lib);
  if (r) *r = x;
  return x.mode;
}

static void print_mode(const char* tag, const ModeRead& r) {
  Serial.printf("SCANDIAG %s mode=%s lib_getStatus=%02X busy=%u GetStatus=%02X %02X %02X ReadReg0740=%02X %02X %02X %02X %02X GetIrq=%02X %02X %02X %02X\n",
                tag, r.mode < 0 ? "unreadable" : MODE_NAME[r.mode], r.lib, r.busy, r.gs[0], r.gs[1], r.gs[2], r.rr[0], r.rr[1], r.rr[2], r.rr[3], r.rr[4],
                r.ir[0], r.ir[1], r.ir[2], r.ir[3]);
}

// waits up to 15 ms for RX (the chip starts the TCXO when it leaves STDBY_RC): 1 = RX seen, 0 = readable, other mode,
// -1 = no status byte readable at all
static int wait_rx(ModeRead* last, uint32_t* took_us) {
  uint32_t t0 = micros(); int md = -1; ModeRead r = {};
  do {
    md = read_mode(&r);
    if (md == 5) break;
    delayMicroseconds(300);
  } while (micros() - t0 < 15000);
  if (last) *last = r;
  if (took_us) *took_us = micros() - t0;
  return md == 5 ? 1 : md < 0 ? -1 : 0;
}


// mesh idle-receiving and no packet on the way in
static bool radio_quiet(uint32_t now) {
  if (!radio_driver.isInRecvMode()) { s_busy_since = 0; return false; }
  uint32_t irq = radio.getIrqFlags();
  if (irq & (BUSY_IRQ | RADIOLIB_SX126X_IRQ_PREAMBLE_DETECTED)) {
    if (!s_busy_since) s_busy_since = now ? now : 1;
    if (irq & RADIOLIB_SX126X_IRQ_RX_DONE) return false;                 // MeshCore reads it on its next loop
    if ((irq & BUSY_IRQ) && now - s_busy_since < 4000) return false;     // a packet is arriving (stale flags after 4 s)
    if (now - s_busy_since < 250) return false;                          // fresh preamble
    return true;
  }
  s_busy_since = 0;
  return true;
}

struct Restore { int e1, e2, rx; uint32_t us, rx_us; ModeRead mr; };
// true unless something positively shows the radio is not receiving on the mesh frequency
static bool restore_quick(Restore* rs) {
  uint32_t t0 = micros();
  radio.standby();
  rs->e1 = radio.setFrequency(snap.freq, !s_cal_each);   // far scans recalibrate the image band on the way back
  rs->e2 = radio.startReceive();                         // CustomSX1262::startReceive: MeshCore's receive set-up
  rs->rx = wait_rx(&rs->mr, &rs->rx_us);
  rs->us = micros() - t0;
  if (rs->rx < 0) s_unverified++;
  return rs->e1 == RADIOLIB_ERR_NONE && rs->e2 == RADIOLIB_ERR_NONE && radio.freqMHz == snap.freq && rs->rx != 0;
}

static void restore_full() {
  radio.standby();
  radio.calibrateImage(snap.freq);
  radio.setFrequency(snap.freq, true);
  uint8_t sync[2] = { 0, 0 }, g = 0, p = 0;
  radio.readRegister(RADIOLIB_SX126X_REG_LORA_SYNC_WORD_MSB, sync, 2);
  radio.readRegister(RADIOLIB_SX126X_REG_RX_GAIN, &g, 1);
  radio.readRegister(0x08B5, &p, 1);
  bool fixed = false;
  if (memcmp(sync, snap.sync, 2) != 0) { radio.writeRegister(RADIOLIB_SX126X_REG_LORA_SYNC_WORD_MSB, snap.sync, 2); fixed = true; }
  if (g != snap.rxgain) { radio.writeRegister(RADIOLIB_SX126X_REG_RX_GAIN, &snap.rxgain, 1); fixed = true; }
  if (p != snap.patch) { radio.writeRegister(0x08B5, &snap.patch, 1); fixed = true; }
  int e = radio.startReceive();
  // read everything back
  radio.readRegister(RADIOLIB_SX126X_REG_LORA_SYNC_WORD_MSB, sync, 2);
  radio.readRegister(RADIOLIB_SX126X_REG_RX_GAIN, &g, 1);
  radio.readRegister(0x08B5, &p, 1);
  ModeRead mr; uint32_t rx_us = 0;
  int rxs = wait_rx(&mr, &rx_us);
  bool rx = rxs == 1;
  bool ok = e == RADIOLIB_ERR_NONE && rxs != 0 && radio.freqMHz == snap.freq && radio.bandwidthKhz == snap.bw && radio.spreadingFactor == snap.sf &&
            radio.codingRate == snap.cr && memcmp(sync, snap.sync, 2) == 0 && g == snap.rxgain && p == snap.patch;
  s_restore_ok = ok;
  snprintf(s_note, sizeof(s_note), "%s: %.3f MHz, BW %g kHz, SF%u, sync %02X%02X, RX gain %02X, %s%s",
           ok ? "Radio restored and checked" : "RADIO RESTORE CHECK FAILED", radio.freqMHz, radio.bandwidthKhz, radio.spreadingFactor,
           sync[0], sync[1], g, rx ? "receiving (chip status RX)" : rxs < 0 ? "status unreadable, confirmed by the next mesh packet" : "NOT receiving",
           fixed ? " (registers rewritten)" : "");
  s_restored_at = millis();
  s_rx_at_restore = radio_driver.getPacketsRecv();
  s_rx_watch = true; s_rx_ok_after_ms = 0;
  s_full_pending = false;
  s_seq++;
  Serial.printf("SCAN restore %s freq=%.3f bw=%g sf=%u cr=%u sync=%02X%02X rxgain=%02X patch=%02X mode=%s rx_after=%luus err=%d unverified_bursts=%lu\n",
                ok ? (rx ? "OK" : "OK-UNVERIFIED") : "FAIL", radio.freqMHz, radio.bandwidthKhz, radio.spreadingFactor, radio.codingRate, sync[0], sync[1], g, p,
                mr.mode < 0 ? "unreadable" : MODE_NAME[mr.mode], (unsigned long)rx_us, e, (unsigned long)s_unverified);
  print_mode("restore", mr);
}

static void print_summary() {
  Serial.printf("SCAN done %.3f-%.3f step %.3f bins=%d sweeps=%lu bursts=%lu waits=%lu max_burst=%luus status_unreadable_bursts=%lu\n", s_f0, s_f1, s_step, s_n,
                (unsigned long)s_sweeps, (unsigned long)s_bursts, (unsigned long)s_waits, (unsigned long)s_max_burst_us, (unsigned long)s_unverified);
  int shown[10]; int ns = 0;   // the ten strongest bins (peak hold)
  for (int k = 0; k < 10; k++) {
    int b = -1;
    for (int i = 0; i < s_n; i++) {
      if (s_peak[i] == NOVAL) continue;
      bool dup = false; for (int j = 0; j < ns; j++) if (shown[j] == i) dup = true;
      if (!dup && (b < 0 || s_peak[i] > s_peak[b])) b = i;
    }
    if (b < 0) break;
    shown[ns++] = b;
    Serial.printf("SCAN top%d %.3f MHz peak %.1f dBm last %.1f dBm\n", k + 1, s_f0 + b * s_step, s_peak[b] / 2.0f, s_cur[b] == NOVAL ? -999.0f : s_cur[b] / 2.0f);
  }
}

void scanStop(const char* why) {
  if (!s_on) return;
  s_on = false;
  Serial.printf("SCAN stop (%s)\n", why ? why : "");
  // the radio is already back in mesh receive after every burst; the full restore (image calibration, register check)
  // waits for a quiet moment so it does not cut into a packet, at most 3 s
  s_full_pending = true; s_full_since = millis();
  if (radio_quiet(millis())) restore_full();
  if (s_console) print_summary();
  s_seq++;
}

bool scanStart(float f0, float f1, float step, uint32_t run_ms, bool from_console, char* err, int errlen) {
  if (f1 < f0) { float t = f0; f0 = f1; f1 = t; }
  if (f0 < 150.0f || f1 > 960.0f) { snprintf(err, errlen, "range must be inside 150-960 MHz"); return false; }
  if (step < 0.01f) { snprintf(err, errlen, "step must be at least 0.01 MHz"); return false; }
  int n = (int)floorf((f1 - f0) / step + 0.5f) + 1;
  if (n < 2 || n > MAXBINS) { snprintf(err, errlen, "%d steps; use 2 to %d (bigger step or smaller range)", n, MAXBINS); return false; }
  if (!alloc_bins()) { snprintf(err, errlen, "no memory for the scan"); return false; }
  if (s_on) scanStop("restarted");
  s_f0 = f0; s_f1 = f0 + (n - 1) * step; s_step = step; s_n = n; s_idx = 0;
  for (int i = 0; i < n; i++) { s_cur[i] = NOVAL; s_peak[i] = NOVAL; }
  s_sweeps = s_bursts = s_waits = s_max_burst_us = 0; s_unverified = 0;
  if (from_console) { ModeRead r; read_mode(&r); print_mode("idle (MeshCore receiving, before the scan)", r); }
  float mid = (s_f0 + s_f1) / 2;
  s_cal_each = fabsf(mid - radio.freqMHz) >= 20.0f || (s_f1 - s_f0) > 40.0f;
  s_need_cal = true;
  s_console = from_console;
  s_started = millis(); s_until = s_started + (run_ms ? run_ms : 60000); s_last_burst = 0;
  s_on = true; s_rx_watch = false; s_full_pending = false;   // the radio is in mesh receive here (restored after every burst)
  s_note[0] = 0;
  s_seq++;
  Serial.printf("SCAN start %.3f-%.3f step %.3f bins=%d run=%lus mesh=%.3f MHz\n", s_f0, s_f1, s_step, s_n, (unsigned long)((s_until - s_started) / 1000), radio.freqMHz);
  return true;
}

static void burst(uint32_t now) {
  uint32_t t0 = micros();
  bool dlog = s_console && (s_diag >= 2 || (s_diag >= 1 && (s_bursts < 3 || s_bursts % 25 == 0)));
  uint32_t irq_pre = radio.getIrqFlags();
  radio.standby(RADIOLIB_SX126X_STANDBY_XOSC);   // RX -> STDBY_XOSC keeps the TCXO running
  take_snap();                                    // the radio is on the mesh settings here (checked after every burst)
  radio.setDioIrqParams(RADIOLIB_SX126X_IRQ_NONE, RADIOLIB_SX126X_IRQ_NONE);
  uint32_t t_cal = 0;
  if (s_need_cal || s_cal_each) {
    uint32_t c0 = micros();
    radio.standby();                              // image calibration runs from STDBY_RC
    radio.calibrateImageRejection(s_f0, s_f1);
    radio.standby(RADIOLIB_SX126X_STANDBY_XOSC);
    delayMicroseconds(radio.tcxoDelay + 300);     // TCXO start-up after RC
    s_need_cal = false;
    t_cal = micros() - c0;
  }
  uint32_t ts0 = micros(); int steps = 0, first = s_idx;
  while (s_idx < s_n && micros() - ts0 < BURST_US) {
    uint32_t st0 = micros();
    float f = s_f0 + s_idx * s_step;
    radio.standby(RADIOLIB_SX126X_STANDBY_XOSC);
    radio.setFrequency(f, true);
    radio.setRx(0xFFFFFF);                        // RX continuous, no interrupts mapped
    delayMicroseconds(SETTLE_US);
    float mx = -200;
    for (int k = 0; k < 8; k++) { float v = radio.getRSSI(false); if (v > mx) mx = v; delayMicroseconds(400); }   // ~3 ms of readings, peak kept
    int16_t h = (int16_t)lroundf(mx * 2);
    s_cur[s_idx] = h;
    if (s_peak[s_idx] == NOVAL || h > s_peak[s_idx]) s_peak[s_idx] = h;
    if (dlog && s_diag >= 2) Serial.printf("SCANSTEP %.3f %.1f dBm %luus\n", f, mx, (unsigned long)(micros() - st0));
    s_idx++; steps++;
  }
  uint32_t t_steps = micros() - ts0;
  Restore r1 = {}, r2 = {};
  bool ok = restore_quick(&r1), retried = false;
  if (!ok) { retried = true; ok = restore_quick(&r2); }
  uint32_t dt = micros() - t0;
  if (dt > s_max_burst_us) s_max_burst_us = dt;
  s_bursts++; s_last_burst = now;
  if (s_idx >= s_n) { s_idx = 0; s_sweeps++; }
  s_seq++;
  const Restore& rl = retried ? r2 : r1;
  if (dlog || !ok || retried || rl.rx < 0) {
    if (dlog || !ok || retried || s_unverified <= 3)
      Serial.printf("SCANDIAG burst %lu steps %d (%.3f-%.3f) irq_before=%04X cal=%luus steps=%luus restore=%luus rx_after=%luus setFreq=%d startReceive=%d rx=%s%s total=%luus\n",
                    (unsigned long)s_bursts, steps, s_f0 + first * s_step, s_f0 + (first + steps - 1) * s_step, (unsigned)irq_pre, (unsigned long)t_cal,
                    (unsigned long)t_steps, (unsigned long)rl.us, (unsigned long)rl.rx_us, rl.e1, rl.e2,
                    rl.rx == 1 ? "RX" : rl.rx < 0 ? "unreadable" : "NOT-RX", retried ? " (retried)" : "", (unsigned long)dt);
    if (dlog || !ok || (rl.rx < 0 && s_unverified <= 3)) print_mode("after burst", rl.mr);
  }
  if (!ok) {
    Serial.printf("SCAN ERROR radio did not return to receive (freq %.3f, mode %s)\n", radio.freqMHz, rl.mr.mode < 0 ? "unreadable" : MODE_NAME[rl.mr.mode]);
    s_on = false;
    restore_full();
    if (s_console) print_summary();
  }
}

static void spectrum_loop(uint32_t now) {
  if (s_full_pending && (radio_quiet(now) || now - s_full_since > 3000)) restore_full();
  if (s_rx_watch && radio_driver.getPacketsRecv() != s_rx_at_restore) {
    s_rx_watch = false; s_rx_ok_after_ms = now - s_restored_at; if (!s_rx_ok_after_ms) s_rx_ok_after_ms = 1;
    Serial.printf("SCAN mesh receiving again: packet %lu heard %lu ms after the restore\n", (unsigned long)radio_driver.getPacketsRecv(), (unsigned long)s_rx_ok_after_ms);
    s_seq++;
  }
  if (!s_on) return;
  if (now > s_until) { scanStop("run time over"); return; }
  if (!s_console && MSUI::cur_page != MSUI::P_SPECTRUM) { scanStop("page closed"); return; }
  if (probe_busy()) { s_waits++; return; }          // let a running probe hear its answers first
  if (now - s_last_burst < BURST_GAP_MS) return;
  if (!radio_quiet(now)) { s_waits++; return; }
  burst(now);
}

// ================================================================== probe engine
struct ProbeNode { uint8_t prefix[4]; uint8_t type; int8_t snr_in4, snr_out4, rssi; };
struct ProbeRec {
  uint32_t id, ts, ms; int32_t lat, lon;
  uint8_t trig, answered, nn, ping;          // ping: 0 off, 1 answered, 2 no answer, 3 no logged-in repeater nearby
  int8_t best_snr4, best_rssi;               // best_rssi 127 = not known (logging off)
  uint16_t ping_ms; uint8_t ping_prefix[4];
  ProbeNode node[8];                         // strongest first
};
static const int PMAX = 64;
static ProbeRec* p_ring = nullptr; static uint32_t p_total = 0, p_next_id = 1;
static const int8_t NO_RSSI = 127;
static const char* TRIG[4] = { "manual", "moved", "interval", "console" };

// settings
static bool p_auto = false, p_ping = false;
static uint16_t p_dist_m = 100;     // moved this far since the last probe
static uint8_t p_every_min = 5;     // 0 = only when moving
static uint8_t p_min_budget = 25;   // skip auto probes below this TX budget (percent)
static bool p_loaded = false;

// state
enum { PS_IDLE, PS_LISTEN, PS_PING };
static int p_state = PS_IDLE;
static uint32_t p_started = 0, p_last = 0, p_ping_sent = 0, p_ping_seq = 0, p_skipped = 0, p_next_auto_check = 0;
static uint8_t p_ping_pub[32];
static ProbeRec p_work;
static bool p_have_pos = false; static double p_last_lat = 0, p_last_lon = 0;
static char p_status[120] = "Idle";
static const uint32_t LISTEN_MS = 8000, PING_MS = 12000, MIN_GAP_MS = 30000;
static bool probe_busy() { return p_state != PS_IDLE; }

// discovery answers copied out of UITask (PSRAM, not the loop task's stack)
static UITask::Discovered* p_disc = nullptr;
static int disc_read() {
  if (!p_disc) p_disc = (UITask::Discovered*) heap_caps_malloc(24 * sizeof(UITask::Discovered), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  return p_disc && T ? T->discovered(p_disc, 24) : 0;
}

static void p_load() {
  if (p_loaded) return;
  p_loaded = true;
  Preferences p;
  if (!p.begin("msrf", true)) return;
  p_auto = p.getBool("auto", false); p_ping = p.getBool("ping", false);
  p_dist_m = p.getUShort("dist", 100); p_every_min = p.getUChar("every", 5); p_min_budget = p.getUChar("budget", 25);
  p.end();
}
static void p_save() {
  Preferences p;
  if (!p.begin("msrf", false)) return;
  p.putBool("auto", p_auto); p.putBool("ping", p_ping); p.putUShort("dist", p_dist_m); p.putUChar("every", p_every_min); p.putUChar("budget", p_min_budget);
  p.end();
}

static bool gps_fix(double& lat, double& lon) {
  LocationProvider* lp = T && T->sensors() ? T->sensors()->getLocationProvider() : nullptr;
  if (lp && lp->isValid()) { lat = lp->getLatitude() / 1e6; lon = lp->getLongitude() / 1e6; return true; }
  return false;
}

static double dist_m(double la1, double lo1, double la2, double lo2) {
  const double R = 6371000.0, d2r = M_PI / 180.0;
  double dla = (la2 - la1) * d2r, dlo = (lo2 - lo1) * d2r;
  double a = sin(dla / 2) * sin(dla / 2) + cos(la1 * d2r) * cos(la2 * d2r) * sin(dlo / 2) * sin(dlo / 2);
  return 2 * R * atan2(sqrt(a), sqrt(1 - a));
}

// TX budget: MeshCore's Dispatcher refills it only when it sends, so the value is aged here with the same duty cycle
static uint32_t b_raw = 0, b_raw_at = 0;
int txBudgetPct() {
  float af = T ? T->prefs()->airtime_factor : 1.0f;
  if (af < 0) af = 0;
  float duty = 1.0f / (1.0f + af);
  float maxb = 3600000.0f * duty;
  uint32_t raw = the_mesh.getRemainingTxBudget(), now = millis();
  if (raw != b_raw || b_raw_at == 0) { b_raw = raw; b_raw_at = now; }
  float est = b_raw + (now - b_raw_at) * duty;
  if (est > maxb) est = maxb;
  int pct = (int)(est * 100.0f / maxb + 0.5f);
  return pct < 0 ? 0 : pct > 100 ? 100 : pct;
}

// RSSI of a discovery answer, from the RF monitor ring (filled while "Log what this radio hears" is on)
static int8_t answer_rssi(const uint8_t* prefix, uint32_t since_ms) {
  static MSUplink::RfPkt* pk = nullptr;
  if (!pk) pk = (MSUplink::RfPkt*) heap_caps_malloc(48 * sizeof(MSUplink::RfPkt), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!pk) return NO_RSSI;
  int n = MSUplink::recentPackets(pk, 48);
  int8_t best = NO_RSSI;
  for (int i = 0; i < n; i++) {
    const MSUplink::RfPkt& p = pk[i];
    if ((int32_t)(p.ms - since_ms) < 0 || p.len < 4) continue;
    uint8_t hdr = p.raw[0];
    int route = hdr & 3, type = (hdr >> 2) & 15;
    if (type != PAYLOAD_TYPE_CONTROL) continue;
    int o = (route == 0 || route == 3) ? 5 : 1;
    int lim = p.len < (int)sizeof(p.raw) ? p.len : (int)sizeof(p.raw);
    if (o >= lim) continue;
    int hsz = (p.raw[o] >> 6) + 1, cnt = p.raw[o] & 63;
    int pl = o + 1 + hsz * cnt;
    if (pl + 10 > lim) continue;
    if ((p.raw[pl] & 0xF0) != 0x90) continue;               // CTL_TYPE_NODE_DISCOVER_RESP
    if (memcmp(&p.raw[pl + 6], prefix, 4) != 0) continue;
    if (best == NO_RSSI || p.rssi > best) best = p.rssi;
  }
  return best;
}

static const char* rssi_txt(int8_t v, char* buf) { if (v == NO_RSSI) return "n/a"; sprintf(buf, "%d", v); return buf; }

static void p_finish() {
  ProbeRec& r = p_work;
  if (!p_ring) p_ring = (ProbeRec*) heap_caps_calloc(PMAX, sizeof(ProbeRec), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (p_ring) { p_ring[p_total % PMAX] = r; p_total++; }
  // log record (kind 2): format 1, trig, answered, ping, ping ms (LE16), ping repeater prefix[4], node count, 8 bytes per node
  // (prefix[4], type, snr_in x4, snr_out x4, rssi; rssi 127 = not known)
  int n = disc_read();
  UITask::Discovered* d = p_disc;
  static uint8_t* buf = nullptr;
  if (!buf) buf = (uint8_t*) heap_caps_malloc(184, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!buf) { p_state = PS_IDLE; return; }
  int o = 0;
  buf[o++] = 1; buf[o++] = r.trig; buf[o++] = r.answered; buf[o++] = r.ping;
  buf[o++] = r.ping_ms & 0xFF; buf[o++] = r.ping_ms >> 8;
  memcpy(buf + o, r.ping_prefix, 4); o += 4;
  int k = n < 21 ? n : 21;
  buf[o++] = (uint8_t)k;
  for (int i = 0; i < k; i++) {
    memcpy(buf + o, d[i].prefix, 4); o += 4;
    buf[o++] = d[i].type; buf[o++] = (uint8_t)d[i].snr_in4; buf[o++] = (uint8_t)d[i].snr_out4;
    buf[o++] = (uint8_t)answer_rssi(d[i].prefix, p_started);
  }
  bool logged = MSUplink::logProbe(buf, (uint8_t)o, r.best_snr4, r.best_rssi);
  char pos[40] = "no-fix", t1[8], t2[8];
  if (r.lat || r.lon) snprintf(pos, sizeof(pos), "%.5f,%.5f", r.lat / 1e6, r.lon / 1e6);
  snprintf(p_status, sizeof(p_status), "Last probe: %d answered%s", r.answered, logged ? ", saved in the log" : " (logging is off: kept on this screen only)");
  Serial.printf("PROBE %lu %s answered=%d best_snr=%.1f best_rssi=%s pos=%s ping=%d %ums logged=%d\n", (unsigned long)r.id, TRIG[r.trig & 3], r.answered,
                r.answered ? r.best_snr4 / 4.0f : 0.0f, rssi_txt(r.best_rssi, t1), pos, r.ping, r.ping_ms, logged);
  for (int i = 0; i < r.nn; i++)
    Serial.printf("PROBE   node %02X%02X%02X%02X %s heard-us %.1f we-heard %.1f rssi %s\n", r.node[i].prefix[0], r.node[i].prefix[1], r.node[i].prefix[2], r.node[i].prefix[3],
                  MSUI::type_name(r.node[i].type), r.node[i].snr_out4 / 4.0f, r.node[i].snr_in4 / 4.0f, rssi_txt(r.node[i].rssi, t2));
  p_state = PS_IDLE;
}

static void p_collect() {
  ProbeRec& r = p_work;
  int n = disc_read();
  UITask::Discovered* d = p_disc;
  r.answered = n; r.nn = 0; r.best_snr4 = -128; r.best_rssi = NO_RSSI;
  // strongest (as we heard them) first
  for (int i = 0; i < n; i++) for (int j = i + 1; j < n; j++) if (d[j].snr_in4 > d[i].snr_in4) { UITask::Discovered t = d[i]; d[i] = d[j]; d[j] = t; }
  for (int i = 0; i < n; i++) {
    int8_t rs = answer_rssi(d[i].prefix, p_started);
    if (d[i].snr_in4 > r.best_snr4) r.best_snr4 = d[i].snr_in4;
    if (rs != NO_RSSI && (r.best_rssi == NO_RSSI || rs > r.best_rssi)) r.best_rssi = rs;
    if (r.nn < 8) { ProbeNode& pn = r.node[r.nn++]; memcpy(pn.prefix, d[i].prefix, 4); pn.type = d[i].type; pn.snr_in4 = d[i].snr_in4; pn.snr_out4 = d[i].snr_out4; pn.rssi = rs; }
  }
  if (!n) r.best_snr4 = 0;
}

bool probeNow(uint8_t trig, char* why, int whylen) {
  p_load();
  if (!T) { snprintf(why, whylen, "not ready"); return false; }
  if (p_state != PS_IDLE) { snprintf(why, whylen, "a probe is already running"); return false; }
  if (s_on) { snprintf(why, whylen, "the spectrum scan is running"); return false; }
  if (!T->startDiscovery()) { snprintf(why, whylen, "MeshCore had no free packet"); return false; }
  uint32_t now = millis();
  memset(&p_work, 0, sizeof(p_work));
  p_work.id = p_next_id++; p_work.ts = rtc_clock.getCurrentTime(); p_work.ms = now; p_work.trig = trig;
  double la, lo;
  if (gps_fix(la, lo)) { p_work.lat = (int32_t)lround(la * 1e6); p_work.lon = (int32_t)lround(lo * 1e6); p_have_pos = true; p_last_lat = la; p_last_lon = lo; }
  p_started = now; p_last = now;
  p_state = PS_LISTEN;
  snprintf(p_status, sizeof(p_status), "Probing: asked nodes in direct range to answer");
  why[0] = 0;
  return true;
}

static void probe_loop(uint32_t now) {
  p_load();
  if (p_state == PS_LISTEN && now - p_started >= LISTEN_MS) {
    p_collect();
    if (!p_ping) { p_work.ping = 0; p_finish(); return; }
    // nearest repeater = best SNR among the answers that we are logged in to (a repeater answers status only to its clients)
    ContactInfo* pick = nullptr; int8_t best = -128;
    int n = disc_read(); UITask::Discovered* d = p_disc;
    for (int i = 0; i < n; i++) {
      if (d[i].type != ADV_TYPE_REPEATER) continue;
      ContactInfo* c = the_mesh.lookupContactByPubKey(d[i].prefix, 8);
      if (!c || !MSCmd::loggedIn(c->id.pub_key)) continue;
      if (!pick || d[i].snr_in4 > best) { pick = c; best = d[i].snr_in4; }
    }
    if (!pick) { p_work.ping = 3; p_finish(); return; }
    memcpy(p_ping_pub, pick->id.pub_key, 32);
    memcpy(p_work.ping_prefix, pick->id.pub_key, 4);
    p_ping_seq = MSCmd::seq();
    MSCmd::status(p_ping_pub);
    p_ping_sent = now; p_state = PS_PING;
    snprintf(p_status, sizeof(p_status), "Probing: status ping to %.32s", pick->name);
    return;
  }
  if (p_state == PS_PING) {
    if (MSCmd::seq() != p_ping_seq) {
      p_ping_seq = MSCmd::seq();
      const MSCmd::Reply& r = MSCmd::last();
      if (r.kind == MSCmd::RK_STATUS && memcmp(r.prefix, p_ping_pub, 6) == 0) {
        uint32_t rtt = now - p_ping_sent;
        p_work.ping = 1; p_work.ping_ms = rtt > 65535 ? 65535 : rtt;
        p_finish(); return;
      }
    }
    if (now - p_ping_sent > PING_MS) { p_work.ping = 2; p_finish(); }
    return;
  }
  // automatic probes
  if (!p_auto || p_state != PS_IDLE || now < p_next_auto_check) return;
  p_next_auto_check = now + 1000;
  if (s_on) return;
  if (p_last && now - p_last < MIN_GAP_MS) return;
  uint8_t trig = 0xFF;
  double la, lo;
  if (gps_fix(la, lo) && (!p_have_pos || dist_m(p_last_lat, p_last_lon, la, lo) >= p_dist_m)) trig = 1;
  else if (p_every_min && (!p_last || now - p_last >= (uint32_t)p_every_min * 60000UL)) trig = 2;
  if (trig == 0xFF) return;
  int b = txBudgetPct();
  if (b < p_min_budget) {
    p_skipped++; p_last = now;   // look again after the minimum gap
    snprintf(p_status, sizeof(p_status), "Auto probe skipped: TX budget %d %% is under %u %%", b, p_min_budget);
    Serial.printf("PROBE skipped (TX budget %d%% < %u%%)\n", b, p_min_budget);
    return;
  }
  char why[60];
  if (!probeNow(trig, why, sizeof(why))) { snprintf(p_status, sizeof(p_status), "Auto probe not started: %s", why); p_last = now; }
}

void loop() {
  uint32_t now = millis();
  spectrum_loop(now);
  if (T) probe_loop(now);
}

// ================================================================== console
void consoleScan(char* arg) {
  if (!arg || !*arg) { Serial.println("ERR scan <from MHz> <to MHz> <step MHz> [seconds] | scan stop | scan dump | scan status | scan mode | scan diag 0|1|2"); return; }
  if (strcmp(arg, "stop") == 0) { if (s_on) scanStop("console"); else Serial.println("OK scan not running"); return; }
  if (strncmp(arg, "diag", 4) == 0) { s_diag = atoi(arg + 4); if (s_diag < 0) s_diag = 0; if (s_diag > 2) s_diag = 2; Serial.printf("OK scan diag %d\n", s_diag); return; }
  if (strcmp(arg, "mode") == 0) { ModeRead r; read_mode(&r); print_mode("now", r); return; }
  if (strncmp(arg, "steptest", 8) == 0) {
    // steptest <MHz> <mode>: mode 0 = the scan's path (standby XOSC, setFrequency, setRx), 1 = startReceive(),
    // 2 = like 0 but standby RC first; reads RSSI every 250 us for 6 ms, then restores mesh receive.
    float f = 910.525f; int mode = 0; sscanf(arg + 8, "%f %d", &f, &mode);
    if (s_on) { Serial.println("ERR stop the scan first"); return; }
    float mesh = radio.freqMHz;
    if (mode == 2) radio.standby(); else radio.standby(RADIOLIB_SX126X_STANDBY_XOSC);
    int e1 = radio.setFrequency(f, true);
    int e2 = mode == 1 ? radio.startReceive() : radio.setRx(0xFFFFFF);
    char line[400]; int o = snprintf(line, sizeof(line), "SCANSTEPTEST f=%.3f mode=%d setFreq=%d rx=%d rssi:", f, mode, e1, e2);
    uint32_t t0 = micros();
    for (int k = 0; k < 24 && o < (int)sizeof(line) - 8; k++) {
      while (micros() - t0 < (uint32_t)(k + 1) * 250) { }
      uint8_t q[3] = { 0x15, 0, 0 }, in[3] = { 0, 0, 0 }; raw_xfer(q, in, 3);
      o += snprintf(line + o, sizeof(line) - o, " %d", -(int)in[2] / 2);
    }
    radio.standby(); radio.setFrequency(mesh, true); radio.startReceive();
    Serial.println(line);
    return;
  }
  if (strncmp(arg, "listen", 6) == 0) {
    // Reads the chip's instant RSSI on the mesh frequency while MeshCore keeps receiving (nothing is changed), every ~2 ms,
    // to show what the chip reports with no scan involved: the noise floor and the peaks of real mesh packets.
    int secs = atoi(arg + 6); if (secs < 1) secs = 3; if (secs > 8) secs = 8;
    if (s_on) { Serial.println("ERR stop the scan first"); return; }
    uint32_t t0 = millis(), n = 0, above = 0; int mn = 999, mx = -999; long sum = 0; int hist[8] = { 0 };
    uint8_t lib_last = 0;
    while (millis() - t0 < (uint32_t)secs * 1000UL) {
      uint8_t o[3] = { 0x15, 0x00, 0x00 }, in[3] = { 0, 0, 0 };
      raw_xfer(o, in, 3);
      int dbm2 = -(int)in[2];        // half-dB
      lib_last = (uint8_t)(-radio.getRSSI(false) * 2);
      n++; sum += dbm2; if (dbm2 < mn) mn = dbm2; if (dbm2 > mx) mx = dbm2;
      if (in[2] != 0xFF) above++;
      int b = (-dbm2) / 20; if (b > 7) b = 7; if (b < 0) b = 0; hist[b]++;   // 10 dB buckets from 0 dBm down
      delay(2);
    }
    Serial.printf("SCANLISTEN %.3f MHz %d s reads=%lu min=%.1f max=%.1f avg=%.1f dBm above_floor=%lu lib_last_raw=%u mesh_packets=%lu\n",
                  radio.freqMHz, secs, (unsigned long)n, mn / 2.0f, mx / 2.0f, n ? (sum / (float)n) / 2.0f : 0.0f, (unsigned long)above,
                  lib_last, (unsigned long)radio_driver.getPacketsRecv());
    Serial.printf("SCANLISTEN buckets (0..-10,-10..-20,...,<=-70 dBm): %d %d %d %d %d %d %d %d\n", hist[0], hist[1], hist[2], hist[3], hist[4], hist[5], hist[6], hist[7]);
    return;
  }
  if (strcmp(arg, "status") == 0) {
    Serial.printf("SCAN %s %.3f-%.3f step %.3f bins=%d sweeps=%lu bursts=%lu waits=%lu max_burst=%luus radio=%.3f MHz mode=%s budget=%d%%\n",
                  s_on ? "running" : "idle", s_f0, s_f1, s_step, s_n, (unsigned long)s_sweeps, (unsigned long)s_bursts, (unsigned long)s_waits,
                  (unsigned long)s_max_burst_us, radio.freqMHz, [] { int m = read_mode(nullptr); return m < 0 ? "unreadable" : MODE_NAME[m]; }(), txBudgetPct());
    if (s_note[0]) Serial.printf("SCAN last restore: %s\n", s_note);
    if (s_restored_at) Serial.printf("SCAN mesh packets since the restore: %lu\n", (unsigned long)(radio_driver.getPacketsRecv() - s_rx_at_restore));
    return;
  }
  if (strcmp(arg, "dump") == 0) {
    if (!s_cur || !s_n) { Serial.println("ERR no scan data"); return; }
    for (int i = 0; i < s_n; i++)
      Serial.printf("SCANBIN %.3f %.1f %.1f\n", s_f0 + i * s_step, s_cur[i] == NOVAL ? -999.0f : s_cur[i] / 2.0f, s_peak[i] == NOVAL ? -999.0f : s_peak[i] / 2.0f);
    Serial.println("SCANBIN end");
    return;
  }
  float f0 = 0, f1 = 0, st = 0.2f; int secs = 15;
  int got = sscanf(arg, "%f %f %f %d", &f0, &f1, &st, &secs);
  if (got < 2) { Serial.println("ERR scan <from MHz> <to MHz> <step MHz> [seconds]"); return; }
  if (secs < 1) secs = 1;
  if (secs > 600) secs = 600;
  char err[80];
  if (scanStart(f0, f1, st, (uint32_t)secs * 1000UL, true, err, sizeof(err))) Serial.printf("OK scan %d s (mesh receive paused in bursts)\n", secs);
  else Serial.printf("ERR scan %s\n", err);
}

void consoleProbe(char* arg) {
  p_load();
  if (!arg || !*arg || strcmp(arg, "status") == 0) {
    Serial.printf("PROBE status auto=%d move=%um every=%umin min_budget=%u%% ping=%d budget=%d%% probes=%lu skipped=%lu state=%d \"%s\"\n",
                  p_auto, p_dist_m, p_every_min, p_min_budget, p_ping, txBudgetPct(), (unsigned long)p_total, (unsigned long)p_skipped, p_state, p_status);
    return;
  }
  if (strcmp(arg, "now") == 0) {
    char why[60];
    if (probeNow(3, why, sizeof(why))) Serial.printf("OK probe started (answers for %lu s)\n", (unsigned long)(LISTEN_MS / 1000));
    else Serial.printf("ERR probe %s\n", why);
    return;
  }
  if (strncmp(arg, "auto", 4) == 0) { p_auto = strstr(arg, "on") != nullptr; p_save(); Serial.printf("OK probe auto %s\n", p_auto ? "on" : "off"); return; }
  if (strncmp(arg, "ping", 4) == 0) { p_ping = strstr(arg, "on") != nullptr; p_save(); Serial.printf("OK probe ping %s\n", p_ping ? "on" : "off"); return; }
  if (strcmp(arg, "list") == 0) {
    int n = p_total < (uint32_t)PMAX ? p_total : PMAX;
    for (int i = 0; i < n && i < 20; i++) {
      const ProbeRec& r = p_ring[(p_total - 1 - i) % PMAX];
      char t1[8];
      Serial.printf("PROBE#%lu ts=%lu %s answered=%d best_snr=%.1f rssi=%s lat=%.6f lon=%.6f ping=%d %ums\n", (unsigned long)r.id, (unsigned long)r.ts, TRIG[r.trig & 3],
                    r.answered, r.best_snr4 / 4.0f, rssi_txt(r.best_rssi, t1), r.lat / 1e6, r.lon / 1e6, r.ping, r.ping_ms);
    }
    Serial.printf("PROBE list end (%d)\n", n);
    return;
  }
  Serial.println("ERR probe now | probe list | probe status | probe auto on|off | probe ping on|off");
}

// spectrum bins for the app API (/api/app/v1/spectrum, src/net/MSAppApi.cpp)
bool scanView(ScanView& v) {
  if (!s_cur || !s_peak || s_n <= 0) return false;
  v.f0 = s_f0; v.f1 = s_f1; v.step = s_step; v.n = s_n; v.sweeps = s_sweeps; v.seq = s_seq; v.last = s_cur; v.peak = s_peak;
  return true;
}

}  // namespace MSRf

// ================================================================== screens
namespace MSUI {

// ------------------------------------------------------------------ spectrum
static lv_obj_t *sp_chart = nullptr, *sp_sub, *sp_warn, *sp_info, *sp_start_l, *sp_band_l, *sp_step_l, *sp_ax_l, *sp_ax_m, *sp_ax_r;
static lv_timer_t* sp_timer = nullptr;
static uint32_t sp_drawn_seq = 0, sp_last_lbl = 0;
static int sp_band = 0;                 // 0 US band, 1 around the mesh frequency, 2 EU 868, 3 custom
static float sp_cf0 = 902, sp_cf1 = 928, sp_cstep = 0.2f;
static const float STEPS[] = { 0.025f, 0.05f, 0.1f, 0.2f, 0.5f, 1.0f };
static int sp_stepi = 3;
static const int DB_TOP = -40, DB_BOT = -130;
// SDR-style waterfall under the spectrum: one row per finished sweep, newest at the top, colour = signal strength
static const float SPEC_FRAC = 0.5f;          // share of the chart box used by the spectrum; the rest is the waterfall
static const int WF_ROW = 2;                   // pixels per sweep row
static uint16_t* wf_buf = nullptr; static int wf_w = 0, wf_h = 0; static uint32_t wf_sweeps = 0xFFFFFFFF;
static lv_image_dsc_t wf_dsc;
static float wf_floor = -120.0f;               // noise floor of the band (low end of the colour scale), tracked per sweep
static uint16_t wf_color(int16_t half_db) {     // like an SDR: floor = dark blue, +12 dB cyan, +24 dB yellow, +36 dB red
  if (half_db == MSRf::NOVAL) return 0;
  float v = half_db / 2.0f, t = (v - wf_floor) / 36.0f; if (t < 0) t = 0; if (t > 1) t = 1;
  uint8_t r, g, b;
  if (t < 0.33f) { float k = t / 0.33f; r = 0; g = (uint8_t)(160 * k); b = (uint8_t)(60 + 160 * k); }
  else if (t < 0.66f) { float k = (t - 0.33f) / 0.33f; r = (uint8_t)(255 * k); g = (uint8_t)(160 + 95 * k); b = (uint8_t)(220 * (1 - k)); }
  else { float k = (t - 0.66f) / 0.34f; r = 255; g = (uint8_t)(255 * (1 - k)); b = 0; }
  return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
}
static void wf_alloc(int w, int h) {
  if (wf_buf && w == wf_w && h == wf_h) return;
  if (wf_buf) heap_caps_free(wf_buf);
  wf_buf = (uint16_t*) heap_caps_calloc((size_t)w * h, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  wf_w = wf_buf ? w : 0; wf_h = wf_buf ? h : 0; wf_sweeps = 0xFFFFFFFF;
  memset(&wf_dsc, 0, sizeof(wf_dsc));
  wf_dsc.header.magic = LV_IMAGE_HEADER_MAGIC; wf_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
  wf_dsc.header.w = wf_w; wf_dsc.header.h = wf_h; wf_dsc.header.stride = wf_w * 2;
  wf_dsc.data_size = (uint32_t)wf_w * wf_h * 2; wf_dsc.data = (const uint8_t*) wf_buf;
}
// newest row = the sweep in progress (top WF_ROW lines); a finished sweep pushes everything down one row
static void wf_update() {
  int n = MSRf::s_n;
  if (!wf_buf || !MSRf::s_cur || n < 2) return;
  {   // floor = the 20th percentile of this sweep's readings (cheap: 32-bucket histogram over -140..-40 dBm)
    int hist[32] = { 0 }, cnt = 0;
    for (int i = 0; i < n; i++) if (MSRf::s_cur[i] != MSRf::NOVAL) { int k = (MSRf::s_cur[i] / 2 + 140) * 32 / 100; if (k < 0) k = 0; if (k > 31) k = 31; hist[k]++; cnt++; }
    if (cnt > 8) { int want = cnt / 5, acc = 0; for (int k = 0; k < 32; k++) { acc += hist[k]; if (acc >= want) { float f = -140 + (k + 0.5f) * 100 / 32.0f; wf_floor += (f - wf_floor) * 0.3f; break; } } }
  }
  if (MSRf::s_sweeps != wf_sweeps) {
    if (wf_sweeps != 0xFFFFFFFF && MSRf::s_sweeps > wf_sweeps)
      memmove(wf_buf + (size_t)wf_w * WF_ROW, wf_buf, (size_t)wf_w * (wf_h - WF_ROW) * 2);
    wf_sweeps = MSRf::s_sweeps;
  }
  for (int x = 0; x < wf_w; x++) {
    int b = x * n / wf_w; if (b >= n) b = n - 1;
    uint16_t c = wf_color(MSRf::s_cur[b]);
    for (int r = 0; r < WF_ROW; r++) wf_buf[(size_t)r * wf_w + x] = c;
  }
  lv_image_cache_drop(&wf_dsc);
}

static void sp_range(float& f0, float& f1) {
  float m = T->prefs()->freq;
  switch (sp_band) {
    case 0: f0 = 902; f1 = 928; break;
    case 1: f0 = m - 1.0f; f1 = m + 1.0f; break;
    case 2: f0 = 863; f1 = 870; break;
    default: f0 = sp_cf0; f1 = sp_cf1; break;
  }
}
static float sp_cur_step() { return sp_band == 3 ? sp_cstep : STEPS[sp_stepi]; }

static void sp_start() {
  float f0, f1; sp_range(f0, f1);
  char err[80];
  if (!MSRf::scanStart(f0, f1, sp_cur_step(), 60000, false, err, sizeof(err))) toast("Spectrum", err, -1);
  refresh_spectrum(false);
}
static void sp_back(lv_event_t* e) { (void)e; MSRf::scanStop("page closed"); showPage(P_TOOLS); }
static void sp_startstop(lv_event_t* e) { (void)e; if (MSRf::scanning()) MSRf::scanStop("stopped on screen"); else sp_start(); refresh_spectrum(false); }
static void sp_band_cb(lv_event_t* e) { (void)e; sp_band = sp_band >= 2 ? 0 : sp_band + 1; if (MSRf::scanning()) sp_start(); refresh_spectrum(false); }
static void sp_step_cb(lv_event_t* e) {
  (void)e; sp_stepi = (sp_stepi + 1) % 6; if (sp_band == 3) sp_band = 0;
  if (MSRf::scanning()) sp_start();
  refresh_spectrum(false);
}
static void sp_custom_done(const char* t) {
  float a = 0, b = 0, s = 0.2f;
  if (sscanf(t, "%f %f %f", &a, &b, &s) < 2) { toast("Spectrum", "Type: from to step, e.g. 902 928 0.2", -1); return; }
  sp_cf0 = a; sp_cf1 = b; sp_cstep = s; sp_band = 3;
  sp_start();
}
static void sp_custom_cb(lv_event_t* e) { (void)e; promptText("Scan range in MHz: from to step", "902 928 0.2", sp_custom_done); }
static void sp_clear_cb(lv_event_t* e) {
  (void)e;
  if (MSRf::s_cur) for (int i = 0; i < MSRf::s_n; i++) MSRf::s_peak[i] = MSRf::s_cur[i];
  if (wf_buf) { memset(wf_buf, 0, (size_t)wf_w * wf_h * 2); lv_image_cache_drop(&wf_dsc); }   // Clear also clears the waterfall
  MSRf::s_seq++;
}

static int db_y(int half_db, int y1, int h) {
  float v = half_db / 2.0f;
  if (v > DB_TOP) v = DB_TOP;
  if (v < DB_BOT) v = DB_BOT;
  return y1 + (int)((DB_TOP - v) * (h - 1) / (float)(DB_TOP - DB_BOT));
}

// bars = last sweep, orange tick = peak hold, red dashed line = mesh frequency, white tick = sweep position
static void sp_draw(lv_event_t* e) {
  lv_obj_t* o = lv_event_get_target_obj(e);
  lv_layer_t* layer = lv_event_get_layer(e);
  lv_area_t a; lv_obj_get_coords(o, &a);
  int W = lv_area_get_width(&a), Hall = lv_area_get_height(&a);
  int H = (int)(Hall * SPEC_FRAC);
  lv_area_t wa = { a.x1, a.y1 + H + 2, a.x2, a.y2 };     // waterfall area
  wf_alloc(W, lv_area_get_height(&wa));
  if (wf_buf) {
    lv_draw_image_dsc_t id; lv_draw_image_dsc_init(&id); id.src = &wf_dsc;
    lv_draw_image(layer, &id, &wa);
  }
  lv_draw_line_dsc_t ld; lv_draw_line_dsc_init(&ld);
  ld.color = C(C_OUTLINE_V); ld.width = 1; ld.opa = LV_OPA_COVER;
  for (int db = -100; db <= -60; db += 40) {
    int y = db_y(db * 2, a.y1, H);
    ld.p1.x = a.x1; ld.p1.y = y; ld.p2.x = a.x2; ld.p2.y = y;
    lv_draw_line(layer, &ld);
  }
  int n = MSRf::s_n;
  if (!MSRf::s_cur || n < 2) return;
  int cols = n < W / 2 ? n : W / 2;
  lv_draw_rect_dsc_t bar; lv_draw_rect_dsc_init(&bar); bar.bg_color = C(C_ACCENT_CT); bar.bg_opa = LV_OPA_COVER; bar.radius = 0;
  lv_draw_rect_dsc_t top; lv_draw_rect_dsc_init(&top); top.bg_color = C(C_ACCENT); top.bg_opa = LV_OPA_COVER; top.radius = 0;
  lv_draw_rect_dsc_t pk; lv_draw_rect_dsc_init(&pk); pk.bg_color = C(C_BEACON); pk.bg_opa = LV_OPA_COVER; pk.radius = 0;
  for (int c = 0; c < cols; c++) {
    int b0 = c * n / cols, b1 = (c + 1) * n / cols; if (b1 <= b0) b1 = b0 + 1;
    int16_t cur = MSRf::NOVAL, peak = MSRf::NOVAL;
    for (int b = b0; b < b1 && b < n; b++) { if (MSRf::s_cur[b] > cur) cur = MSRf::s_cur[b]; if (MSRf::s_peak[b] > peak) peak = MSRf::s_peak[b]; }
    int x0 = a.x1 + c * W / cols, x1 = a.x1 + (c + 1) * W / cols - 1;
    if (x1 - x0 >= 2) x1--;
    if (x1 < x0) x1 = x0;
    if (cur != MSRf::NOVAL) {
      lv_area_t r = { x0, db_y(cur, a.y1, H), x1, a.y1 + H - 1 };
      lv_draw_rect(layer, &bar, &r);
      lv_area_t t = { x0, r.y1, x1, r.y1 + 1 };
      lv_draw_rect(layer, &top, &t);
    }
    if (peak != MSRf::NOVAL) {
      int y = db_y(peak, a.y1, H);
      lv_area_t r = { x0, y, x1, y + 1 };
      lv_draw_rect(layer, &pk, &r);
    }
  }
  float fm = T->prefs()->freq, f0 = MSRf::s_f0, f1 = MSRf::s_f1;
  if (fm >= f0 && fm <= f1 && f1 > f0) {
    int x = a.x1 + (int)((fm - f0) / (f1 - f0) * (W - 1));
    ld.color = C(C_DANGER); ld.width = 1; ld.dash_width = 3; ld.dash_gap = 3;
    ld.p1.x = x; ld.p1.y = a.y1; ld.p2.x = x; ld.p2.y = a.y2;   // through the waterfall too
    lv_draw_line(layer, &ld);
  }
  if (MSRf::scanning()) {
    int x = a.x1 + MSRf::s_idx * (W - 1) / (n - 1);
    lv_draw_rect_dsc_t cd; lv_draw_rect_dsc_init(&cd); cd.bg_color = C(C_TEXT); cd.bg_opa = LV_OPA_COVER; cd.radius = 0;
    lv_area_t r = { x - 1, a.y1 + H - 4, x + 1, a.y1 + H - 1 };
    lv_draw_rect(layer, &cd, &r);
  }
}

static void sp_tick(lv_timer_t* t) {
  (void)t;
  if (cur_page != P_SPECTRUM || !sp_chart) return;
  if (MSRf::s_seq == sp_drawn_seq) return;
  sp_drawn_seq = MSRf::s_seq;
  wf_update();
  lv_obj_invalidate(sp_chart);
  if (millis() - sp_last_lbl > 500) refresh_spectrum(false);
}

void build_spectrum() {
  lv_obj_t* p = pages[P_SPECTRUM] = make_page(true);
  header(p, "Spectrum scan", sp_back, nullptr, nullptr, &sp_sub);
  int y = 34;
  sp_warn = label(p, &ms_font_11, C_BEACON, "");
  lv_obj_set_width(sp_warn, SW - 12); lv_label_set_long_mode(sp_warn, LV_LABEL_LONG_WRAP);
  lv_obj_set_pos(sp_warn, 6, y + 2);
  y += portrait() ? 44 : 30;
  int btn_h = 36, info_h = portrait() ? 44 : 28, axis_h = 14;
  int chart_h = FH() - y - axis_h - info_h - btn_h - 8;
  int lm = 30;   // room for the dB labels
  lv_obj_t* cbox = box(p, SW - lm - 6, chart_h, C_SURF, 4);
  lv_obj_set_pos(cbox, lm, y);
  lv_obj_add_event_cb(cbox, sp_draw, LV_EVENT_DRAW_MAIN_END, nullptr);
  sp_chart = cbox;
  for (int i = 0; i < 2; i++) {
    int db = -60 - 40 * i;   // -60 and -100: the spectrum part is short
    char t[8]; snprintf(t, sizeof(t), "%d", db);
    lv_obj_t* l = label(p, &ms_font_11, C_MUTED, t);
    int sh = (int)(chart_h * SPEC_FRAC);
    lv_obj_set_pos(l, 2, y + (int)((DB_TOP - db) * (sh - 1) / (float)(DB_TOP - DB_BOT)) - 7);
  }
  y += chart_h + 1;
  sp_ax_l = label(p, &ms_font_11, C_MUTED, ""); lv_obj_set_pos(sp_ax_l, lm, y);
  sp_ax_m = label(p, &ms_font_11, C_DANGER, ""); lv_obj_align(sp_ax_m, LV_ALIGN_TOP_MID, lm / 2, y);
  sp_ax_r = label(p, &ms_font_11, C_MUTED, ""); lv_obj_align(sp_ax_r, LV_ALIGN_TOP_RIGHT, -6, y);
  y += axis_h;
  sp_info = label(p, &ms_font_11, C_TEXT, "");
  lv_obj_set_width(sp_info, SW - 12); lv_label_set_long_mode(sp_info, LV_LABEL_LONG_WRAP);
  lv_obj_set_pos(sp_info, 6, y);
  lv_obj_t* row = box(p, SW - 12, btn_h, NONE);
  lv_obj_set_pos(row, 6, FH() - btn_h - 4);
  flex(row, LV_FLEX_FLOW_ROW, 4, LV_FLEX_ALIGN_SPACE_BETWEEN);
  int bw = (SW - 12 - 4 * 4) / 5;
  lv_obj_t* b;
  b = button(row, bw, btn_h, C_ACCENT, C_ON_ACCENT, "Start", sp_startstop, nullptr); sp_start_l = lv_obj_get_child(b, 0);
  b = button(row, bw, btn_h, C_SURF_HI, C_TEXT, "US", sp_band_cb, nullptr); sp_band_l = lv_obj_get_child(b, 0);
  b = button(row, bw, btn_h, C_SURF_HI, C_TEXT, "0.2", sp_step_cb, nullptr); sp_step_l = lv_obj_get_child(b, 0);
  button(row, bw, btn_h, C_SURF_HI, C_TEXT, "Clear", sp_clear_cb, nullptr);
  button(row, bw, btn_h, C_SURF_HI, C_TEXT, "Set", sp_custom_cb, nullptr);
  if (!sp_timer) sp_timer = lv_timer_create(sp_tick, 200, nullptr);
  sp_drawn_seq = 0;
}

void refresh_spectrum(bool lists) {
  (void)lists;
  if (!sp_chart) return;
  sp_last_lbl = millis();
  bool on = MSRf::scanning();
  float f0, f1; sp_range(f0, f1);
  float step = sp_cur_step();
  if (MSRf::s_n > 1) { f0 = MSRf::s_f0; f1 = MSRf::s_f1; step = MSRf::s_step; }
  static const char* BN[4] = { "US band", "Around mesh", "EU band", "Custom" };
  lv_label_set_text_fmt(sp_sub, "%s · %.3f-%.3f MHz · step %g MHz", BN[sp_band & 3], f0, f1, step);
  lv_label_set_text(sp_start_l, on ? "Stop" : "Start");
  lv_label_set_text_fmt(sp_step_l, "%g", sp_cur_step());
  lv_label_set_text(sp_band_l, sp_band == 1 ? "Mesh" : sp_band == 2 ? "EU" : sp_band == 3 ? "Own" : "US");
  lv_label_set_text_fmt(sp_ax_l, "%.1f", f0);
  lv_label_set_text_fmt(sp_ax_r, "%.1f MHz", f1);
  float fm = T->prefs()->freq;
  if (fm >= f0 && fm <= f1) lv_label_set_text_fmt(sp_ax_m, "mesh %.3f", fm); else lv_label_set_text(sp_ax_m, "");
  if (on) {
    uint32_t left = MSRf::s_until > millis() ? (MSRf::s_until - millis()) / 1000 : 0;
    lv_label_set_text(sp_warn, portrait() ? LV_SYMBOL_WARNING " Mesh receive PAUSED while scanning (short bursts): messages may be missed. Nothing is transmitted." : LV_SYMBOL_WARNING " Mesh receive paused while scanning · nothing is transmitted");
    lv_obj_set_style_text_color(sp_warn, C(C_BEACON), 0);
    int best = -1;
    for (int i = 0; i < MSRf::s_n; i++) if (MSRf::s_peak[i] != MSRf::NOVAL && (best < 0 || MSRf::s_peak[i] > MSRf::s_peak[best])) best = i;
    if (best >= 0) lv_label_set_text_fmt(sp_info, "Sweep %lu · stops in %lu s · strongest %.3f MHz, %.1f dBm (orange: peak hold)",
                                         (unsigned long)MSRf::s_sweeps + 1, (unsigned long)left, MSRf::s_f0 + best * MSRf::s_step, MSRf::s_peak[best] / 2.0f);
    else lv_label_set_text_fmt(sp_info, "Starting · stops in %lu s", (unsigned long)left);
    lv_obj_set_style_text_color(sp_info, C(C_TEXT), 0);
  } else {
    lv_label_set_text(sp_warn, portrait() ? "Mesh receive is normal. Start pauses it while the scan runs (60 s at most). The radio never transmits during a scan." : "Start pauses mesh receive (60 s at most) · never transmits");
    lv_obj_set_style_text_color(sp_warn, C(C_MUTED), 0);
    if (MSRf::s_note[0]) {
      if (MSRf::s_rx_ok_after_ms) lv_label_set_text_fmt(sp_info, "%s · mesh receiving again (packet %.1f s after)", MSRf::s_note, MSRf::s_rx_ok_after_ms / 1000.0f);
      else lv_label_set_text_fmt(sp_info, "%s · waiting for the next mesh packet", MSRf::s_note);
      lv_obj_set_style_text_color(sp_info, C(MSRf::s_restore_ok ? C_TEXT : C_DANGER), 0);
    } else {
      lv_label_set_text(sp_info, "Signal strength (RSSI) across the band, measured by this radio. Red line: your mesh frequency.");
      lv_obj_set_style_text_color(sp_info, C(C_TEXT), 0);
    }
  }
  lv_obj_invalidate(sp_chart);
}

// ------------------------------------------------------------------ signal probe
static lv_obj_t *pr_sub, *pr_list = nullptr, *pr_auto_l, *pr_set_l[4], *pr_bud_l, *pr_bud_fill, *pr_bud_track, *pr_state;
static uint32_t pr_shown_total = 0xFFFFFFFF;
static void pr_back(lv_event_t* e) { (void)e; showPage(P_TOOLS); }
static void pr_now_cb(lv_event_t* e) {
  (void)e;
  char why[60];
  int b = MSRf::txBudgetPct();
  if (MSRf::probeNow(0, why, sizeof(why))) toast("Signal probe", b < MSRf::p_min_budget ? "Probing now (TX budget is low)" : "Probing: answers arrive within 8 s", -1);
  else toast("Signal probe", why, -1);
  refresh_probe(false);
}
static void pr_auto_cb(lv_event_t* e) { (void)e; MSRf::p_load(); MSRf::p_auto = !MSRf::p_auto; MSRf::p_save(); refresh_probe(false); }
static void pr_set_cb(lv_event_t* e) {
  int id = (int)(intptr_t) lv_event_get_user_data(e);
  MSRf::p_load();
  static const uint16_t D[] = { 50, 100, 250, 500, 1000, 2000 };
  static const uint8_t M[] = { 0, 1, 2, 5, 10, 15, 30, 60 };
  static const uint8_t B[] = { 10, 25, 50, 75 };
  if (id == 0) { int i = 0; while (i < 6 && D[i] != MSRf::p_dist_m) i++; MSRf::p_dist_m = D[(i + 1) % 6]; }
  if (id == 1) { int i = 0; while (i < 8 && M[i] != MSRf::p_every_min) i++; MSRf::p_every_min = M[(i + 1) % 8]; }
  if (id == 2) { int i = 0; while (i < 4 && B[i] != MSRf::p_min_budget) i++; MSRf::p_min_budget = B[(i + 1) % 4]; }
  if (id == 3) MSRf::p_ping = !MSRf::p_ping;
  MSRf::p_save();
  refresh_probe(false);
}
static void pr_row_cb(lv_event_t* e) {
  uint32_t id = (uint32_t)(uintptr_t) lv_event_get_user_data(e);
  int n = MSRf::p_total < (uint32_t)MSRf::PMAX ? MSRf::p_total : MSRf::PMAX;
  for (int i = 0; i < n; i++) {
    const MSRf::ProbeRec& r = MSRf::p_ring[(MSRf::p_total - 1 - i) % MSRf::PMAX];
    if (r.id != id) continue;
    char txt[240]; int o = 0;
    if (!r.nn) o += snprintf(txt + o, sizeof(txt) - o, "No node answered.");
    for (int k = 0; k < r.nn && o < (int)sizeof(txt) - 40; k++) {
      ContactInfo* c = the_mesh.lookupContactByPubKey(r.node[k].prefix, 4);
      char nm[20];
      if (c) snprintf(nm, sizeof(nm), "%.16s", c->name);
      else snprintf(nm, sizeof(nm), "%02X%02X%02X%02X", r.node[k].prefix[0], r.node[k].prefix[1], r.node[k].prefix[2], r.node[k].prefix[3]);
      o += snprintf(txt + o, sizeof(txt) - o, "%s%s %+.1f dB", k ? ", " : "", nm, r.node[k].snr_in4 / 4.0f);
    }
    if (r.answered > r.nn && o < (int)sizeof(txt) - 12) snprintf(txt + o, sizeof(txt) - o, " +%d more", r.answered - r.nn);
    toast("Probe answers", txt, -1);
    return;
  }
}

void build_probe() {
  MSRf::p_load();
  lv_obj_t* p = pages[P_PROBE] = make_page(true);
  header(p, "Signal probe", pr_back, nullptr, nullptr, &pr_sub);
  lv_obj_t* body = scroll_list(p, SW, FH() - 34);
  lv_obj_set_pos(body, 0, 34);
  flex(body, LV_FLEX_FLOW_COLUMN, 6, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_top(body, 6, 0);
  lv_obj_set_style_pad_bottom(body, 6, 0);
  lv_obj_t* r1 = box(body, SW - 12, 40, NONE);
  flex(r1, LV_FLEX_FLOW_ROW, 6, LV_FLEX_ALIGN_SPACE_BETWEEN);
  int hw = (SW - 12 - 6) / 2;
  button(r1, hw, 40, C_ACCENT, C_ON_ACCENT, LV_SYMBOL_GPS "  Probe now", pr_now_cb, nullptr);
  lv_obj_t* ab = button(r1, hw, 40, C_SURF_HI, C_TEXT, "Auto", pr_auto_cb, nullptr);
  pr_auto_l = lv_obj_get_child(ab, 0);
  lv_obj_t* r2 = box(body, SW - 12, LV_SIZE_CONTENT, NONE);
  flex(r2, LV_FLEX_FLOW_ROW_WRAP, 6, LV_FLEX_ALIGN_START);
  lv_obj_set_style_pad_row(r2, 6, 0);
  int cols = portrait() ? 2 : 4, sw = (SW - 12 - (cols - 1) * 6) / cols;
  for (int i = 0; i < 4; i++) {
    lv_obj_t* b = button(r2, sw, 34, C_SURF, C_TEXT, "-", pr_set_cb, (void*)(intptr_t)i);
    pr_set_l[i] = lv_obj_get_child(b, 0);
    lv_obj_set_style_text_font(pr_set_l[i], &ms_font_11, 0);
  }
  lv_obj_t* bc = card(body, SW - 12, 52);
  pr_bud_l = label(bc, &ms_font_11, C_TEXT, "");
  lv_obj_set_width(pr_bud_l, SW - 32); lv_label_set_long_mode(pr_bud_l, LV_LABEL_LONG_DOT);
  lv_obj_align(pr_bud_l, LV_ALIGN_TOP_LEFT, 8, 6);
  pr_bud_track = box(bc, SW - 32, 10, C_SURF_HST, 5);
  lv_obj_align(pr_bud_track, LV_ALIGN_BOTTOM_LEFT, 8, -8);
  pr_bud_fill = box(pr_bud_track, 1, 10, C_ACCENT, 5);
  lv_obj_align(pr_bud_fill, LV_ALIGN_LEFT_MID, 0, 0);
  pr_state = label(body, &ms_font_11, C_MUTED, "");
  lv_obj_set_width(pr_state, SW - 12); lv_label_set_long_mode(pr_state, LV_LABEL_LONG_WRAP);
  pr_list = box(body, SW, LV_SIZE_CONTENT, NONE);
  flex(pr_list, LV_FLEX_FLOW_COLUMN, 0, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  pr_shown_total = 0xFFFFFFFF;
}

void refresh_probe(bool lists) {
  if (!pr_list) return;
  MSRf::p_load();
  lv_label_set_text(pr_auto_l, MSRf::p_auto ? LV_SYMBOL_OK "  Auto: on" : "Auto: off");
  lv_label_set_text_fmt(pr_set_l[0], "Moved %u m", MSRf::p_dist_m);
  if (MSRf::p_every_min) lv_label_set_text_fmt(pr_set_l[1], "Every %u min", MSRf::p_every_min); else lv_label_set_text(pr_set_l[1], "Only when moved");
  lv_label_set_text_fmt(pr_set_l[2], "Skip under %u %%", MSRf::p_min_budget);
  lv_label_set_text(pr_set_l[3], MSRf::p_ping ? "Ping repeater: on" : "Ping repeater: off");
  // airtime: MeshCore's TX budget, plus totals from the companion radio stats (MSCmd::stats)
  static uint32_t asked = 0;
  if (cur_page == P_PROBE && millis() - asked > 15000) { asked = millis(); MSCmd::stats(1); }
  int pct = MSRf::txBudgetPct();
  float af = T->prefs()->airtime_factor; if (af < 0) af = 0;
  const MSCmd::Reply* rr = MSCmd::lastRadio();
  uint32_t up = millis() / 1000; if (!up) up = 1;
  uint32_t tx_s = rr ? rr->air_tx_s : the_mesh.getTotalAirTime() / 1000;
  lv_label_set_text_fmt(pr_bud_l, "TX budget left %d %% of %.0f s/hour · sent so far %lu s (%.2f %%)", pct, 3600.0f / (1.0f + af),
                        (unsigned long)tx_s, tx_s * 100.0f / up);
  int tw = SW - 32;
  int fw = tw * pct / 100; if (fw < 1) fw = 1;
  lv_obj_set_width(pr_bud_fill, fw);
  lv_obj_set_style_bg_color(pr_bud_fill, C(pct < MSRf::p_min_budget ? C_DANGER : C_ACCENT), 0);
  lv_label_set_text_fmt(pr_state, "%s. A probe asks nodes in direct range (zero hop) to answer: about %d ms of airtime. Auto probes skipped for low budget: %lu.",
                        MSRf::p_status, (int)radio_driver.getEstAirtimeFor(16), (unsigned long)MSRf::p_skipped);
  if (MSRf::p_state == MSRf::PS_LISTEN) {
    int n = MSRf::disc_read();
    lv_label_set_text_fmt(pr_sub, "Probing · %d answered so far", n);
  } else if (MSRf::p_state == MSRf::PS_PING) lv_label_set_text(pr_sub, "Probing · status ping");
  else lv_label_set_text_fmt(pr_sub, "%lu probes · auto %s", (unsigned long)MSRf::p_total, MSRf::p_auto ? "on" : "off");
  if (!lists && pr_shown_total == MSRf::p_total) return;
  pr_shown_total = MSRf::p_total;
  lv_obj_clean(pr_list);
  int n = MSRf::p_total < (uint32_t)MSRf::PMAX ? MSRf::p_total : MSRf::PMAX;
  for (int i = 0; i < n && i < 30; i++) {
    const MSRf::ProbeRec& r = MSRf::p_ring[(MSRf::p_total - 1 - i) % MSRf::PMAX];
    char tag[6], title[64], sub[110], clk[8], pos[32], ping[40], rs[16];
    snprintf(tag, sizeof(tag), "%d", r.answered);
    fmt_clock(clk, sizeof(clk), r.ts);
    if (r.answered) snprintf(title, sizeof(title), "%s · %d answered · best %+.1f dB", clk, r.answered, r.best_snr4 / 4.0f);
    else snprintf(title, sizeof(title), "%s · no answer", clk);
    if (r.lat || r.lon) snprintf(pos, sizeof(pos), "%.5f, %.5f", r.lat / 1e6, r.lon / 1e6); else snprintf(pos, sizeof(pos), "no GPS fix");
    if (r.best_rssi != MSRf::NO_RSSI) snprintf(rs, sizeof(rs), "%d dBm · ", r.best_rssi); else rs[0] = 0;
    switch (r.ping) {
      case 1: snprintf(ping, sizeof(ping), " · ping %.1f s", r.ping_ms / 1000.0f); break;
      case 2: snprintf(ping, sizeof(ping), " · ping: no answer"); break;
      case 3: snprintf(ping, sizeof(ping), " · ping: no logged-in repeater"); break;
      default: ping[0] = 0;
    }
    snprintf(sub, sizeof(sub), "%s%s · %s%s", rs, pos, MSRf::TRIG[r.trig & 3], ping);
    lv_obj_t* row = list_row(pr_list, tag, r.answered ? C_ACCENT_CT : C_SURF_HI, r.answered ? C_ON_ACCENT_CT : C_DANGER, title, sub, nullptr);
    lv_obj_add_event_cb(row, pr_row_cb, LV_EVENT_CLICKED, (void*)(uintptr_t)r.id);
  }
  if (n == 0) {
    lv_obj_t* l = label(pr_list, &ms_font_13, C_MUTED, "No probes yet. Probe now, or turn Auto on: it probes after you move the set distance (GPS) or at the interval, and skips when the TX budget is low. Results are saved in the MeshSonar log on this radio.");
    lv_obj_set_width(l, SW - 20); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP); lv_obj_set_style_pad_all(l, 10, 0);
  }
}

}  // namespace MSUI
