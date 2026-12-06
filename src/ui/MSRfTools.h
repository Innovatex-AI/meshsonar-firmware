// MeshSonar Firmware (GPL-3.0). Phase 6 radio tools, the parts that talk to the radio (no screen code):
//  - Noise floor trend: MeshCore's own noise floor (radio_driver.getNoiseFloor, the same figure as Radio stats) sampled
//    once a minute into a 24 h ring (1440 bytes, PSRAM). Passive: it never touches the radio.
//  - Channel scan: steps across the band measuring RSSI with the radio in receive, plus a LoRa activity check (CAD)
//    when it is quick enough at the mesh's SF/BW. See MSRfTools.cpp for how the mesh is kept safe.
#pragma once
#include <stdint.h>
#include "MSRfMath.h"

namespace MSRfTools {

void loop(uint32_t now);   // from the UI loop: the minute sample, and one scan step when due

// ---- noise floor trend
static const int NOISE_MINUTES = 1440;
static const int8_t NO_SAMPLE = -128;
int  noiseNow();                                  // dBm, 0 = MeshCore has not measured it yet
bool noiseSampleNow();                            // takes this minute's sample now (console); false = no value yet
uint32_t noiseSamples();
void noiseSaveNow();                              // console: save the 24 h history now (normally every 30 min)                          // samples taken since start
// the last n minutes, oldest first, NO_SAMPLE where none was taken (n <= NOISE_MINUTES)
void noiseMinutes(int8_t* out, int n);
struct Hour { int8_t avg, lo, hi; uint8_t n; };   // n = minutes sampled in that hour (0 = no data)
void noiseHours(Hour out[24]);                    // out[23] = the hour up to now
bool noiseSummary(int& lo, int& avg, int& hi);    // over 24 h; false = no samples yet

// ---- channel scan
static const uint32_t SCAN_MAX_MS = 60000;        // auto-stop
enum Stop : uint8_t { ST_NONE = 0, ST_USER, ST_TIMEOUT, ST_LEFT_PAGE, ST_ERROR };
struct Chan {
  int16_t last10, avg10, peak10;   // dBm x10: newest sweep, mean of all sweeps, highest single sample
  uint16_t sweeps;                 // sweeps that measured it
  uint16_t act;                    // sweeps where LoRa activity was seen (CAD or a preamble)
};
// why_not gets a plain sentence when the scan cannot start
bool scanStart(const char** why_not);
void scanStop(Stop why);
bool scanning();
uint32_t scanLeftMs();
Stop lastStop();
const char* stopText(Stop s);
MSRf::Band scanBand();             // the band of the current (or last) scan
const Chan* scanChannels();        // scanBand().n entries; nullptr before the first scan
int  scanMeshIndex();              // the channel the mesh frequency is in, -1 outside the band
uint32_t scanSweeps();             // full sweeps finished
bool scanCadOn();                  // activity check used (false when the SF/BW is too slow for it)
// the radio settings saved at the start and whether they read back the same after the stop
bool scanRestored(float& freq, float& bw, uint8_t& sf, uint8_t& cr);
uint32_t scanMaxStepMs();          // longest time one step kept the radio off the mesh frequency
uint32_t scanSkips();              // steps skipped because the radio was busy with a packet

}  // namespace MSRfTools
