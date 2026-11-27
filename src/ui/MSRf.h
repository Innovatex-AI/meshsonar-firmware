// RF tools (MSUIRf.cpp): spectrum scan with the SX1262 and the signal (coverage) probe.
//
// Spectrum scan: short bursts of RSSI readings across a band while MeshCore's receive is paused. Each burst is at most
// ~12 ms; at the end of every burst the radio is put back on the mesh frequency in receive mode (CustomSX1262::startReceive,
// the same call MeshCore uses) and checked, so the mesh is never left paused. The scan never transmits.
// Signal probe: zero-hop node discovery (and optionally a status ping to the nearest logged-in repeater), recorded with
// time and GPS position in a PSRAM list and in the on-radio log (/mslog.bin, record kind 2, local only).
#pragma once
#include <stdint.h>

namespace MSRf {
  void loop();                         // called from MSUI::loop (the Arduino loop, same task as the_mesh.loop())

  // spectrum
  bool scanStart(float f0_mhz, float f1_mhz, float step_mhz, uint32_t run_ms, bool from_console, char* err, int errlen);
  void scanStop(const char* why);
  bool scanning();

  // probe; trig: 0 manual, 1 moved, 2 interval, 3 console
  bool probeNow(uint8_t trig, char* why, int whylen);
  int  txBudgetPct();                  // estimated TX airtime budget left, 0..100

  // serial console (MSConsole): "scan 902 928 0.2 [seconds]", "scan stop", "scan dump", "scan status", "scan mode",
  // "scan diag 0|1|2" (diagnostics for console scans: 1 = first bursts + every 25th, 2 = every burst and step);
  // "probe now", "probe list", "probe auto on|off", "probe status"
  void consoleScan(char* arg);
  void consoleProbe(char* arg);
}
