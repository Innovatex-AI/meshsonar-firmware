// Drive: a coverage drive run from the radio itself (start / stop, pings while moving, heard or not heard, trail).
// The engine lives in MSDrive.cpp; the Drive tab (MSUIDrive.cpp) and the Map trail layer read this interface only.
#pragma once
#include <stdint.h>

namespace MSDrive {

struct Point {             // one ping (or a position-only trail point when ping == 0)
  int32_t lat_e6, lon_e6;  // position when the ping went out
  uint32_t ts;             // UTC seconds
  uint8_t ping;            // 1 = a ping was sent here, 0 = trail point only
  uint8_t heard;           // 0 not heard, 1 heard (repeated back by at least one repeater), 2 pending (waiting)
  uint8_t repeaters;       // how many distinct repeaters were heard repeating it
  int8_t best_snr4;        // best SNR x4 of what came back (only when heard)
};

enum State { IDLE = 0, RUNNING = 1, PAUSED = 2 };

State state();
uint32_t startedAt();      // UTC seconds of the current or last drive, 0 = none
int pointCount();          // points of the current or last drive, oldest first
bool point(int i, Point& out);
uint32_t version();        // changes whenever points change (for redraws)

}  // namespace MSDrive
