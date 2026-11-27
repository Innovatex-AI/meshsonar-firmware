#pragma once
#include <stdint.h>
namespace MSCmd { struct Reply { uint32_t at_ms; int16_t noise_floor; int8_t last_rssi, last_snr4; uint32_t air_tx_s, air_rx_s, pk_recv, pk_sent, pk_sent_flood, pk_sent_direct, pk_recv_flood, pk_recv_direct, pk_recv_err; };
  static Reply r{0,-110,-80,20,12,300,100,10,5,5,60,40,1}; static void stats(int) {} static const Reply* lastRadio() { return &r; } static const Reply* lastPackets() { return &r; } }
