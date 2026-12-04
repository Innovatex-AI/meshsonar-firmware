// Radio settings check before they are applied (pure, unit-tested natively in test/test_band).
//
// The whole channel, not just its centre, must sit inside the US 902-928 MHz ISM band (FCC part 15.247): centre minus
// half the bandwidth >= 902.000 MHz and centre plus half <= 928.000 MHz. TX power may not be above the board's
// MAX_LORA_TX_POWER (22 dBm on the Heltec V4: the SX1262 setting; the V4's front end adds gain, see MSBoard) or below
// MeshCore's -9 dBm. SF 5-12, CR 5-8 and the LoRa bandwidths are MeshCore's own limits (CMD_SET_RADIO_PARAMS).
// The idea of checking the channel edges against a region's sub-bands is Faro's RadioRegions.h (Apache-2.0); this code
// is ours and knows only the US band: MeshSonar firmware is built for US 915 MHz radios.
#pragma once
#include <stdio.h>
#include <math.h>

namespace MSBand {
  static const float US_LO = 902.000f, US_HI = 928.000f;
  enum Result { OK = 0, FREQ_OUT, TX_HIGH, TX_LOW, BW_BAD, SF_BAD, CR_BAD };

  inline bool bwKnown(float bw_khz) {
    static const float BWS[] = { 7.8f, 10.4f, 15.6f, 20.8f, 31.25f, 41.7f, 62.5f, 125.0f, 250.0f, 500.0f };
    for (float b : BWS) if (fabsf(b - bw_khz) < 0.2f) return true;
    return false;
  }
  inline bool inBand(float freq_mhz, float bw_khz) {
    float half = bw_khz / 2000.0f;
    return freq_mhz - half >= US_LO - 0.0005f && freq_mhz + half <= US_HI + 0.0005f;
  }
  inline Result check(float freq_mhz, float bw_khz, int sf, int cr, int tx_dbm, int max_tx_dbm) {
    if (!bwKnown(bw_khz)) return BW_BAD;
    if (sf < 5 || sf > 12) return SF_BAD;
    if (cr < 5 || cr > 8) return CR_BAD;
    if (!inBand(freq_mhz, bw_khz)) return FREQ_OUT;
    if (tx_dbm > max_tx_dbm) return TX_HIGH;
    if (tx_dbm < -9) return TX_LOW;
    return OK;
  }
  // the message shown when Save is refused
  inline const char* message(Result r, float freq_mhz, float bw_khz, int tx_dbm, int max_tx_dbm, char* out, size_t n) {
    switch (r) {
      case OK: snprintf(out, n, "OK"); break;
      case FREQ_OUT: {
        float half = bw_khz / 2000.0f;
        snprintf(out, n, "%.3f MHz with %g kHz bandwidth uses %.4f-%.4f MHz: outside the US band (902-928 MHz). Not saved.",
                 freq_mhz, bw_khz, freq_mhz - half, freq_mhz + half);
        break;
      }
      case TX_HIGH: snprintf(out, n, "TX power %d dBm is above this radio's limit of %d dBm. Not saved.", tx_dbm, max_tx_dbm); break;
      case TX_LOW: snprintf(out, n, "TX power %d dBm is below the -9 dBm minimum. Not saved.", tx_dbm); break;
      case BW_BAD: snprintf(out, n, "%g kHz is not a LoRa bandwidth. Not saved.", bw_khz); break;
      case SF_BAD: snprintf(out, n, "Spreading factor must be 5 to 12. Not saved."); break;
      case CR_BAD: snprintf(out, n, "Coding rate must be 4/5 to 4/8. Not saved."); break;
    }
    return out;
  }
}
