# MeshSonar firmware features

## RF tools (Tools > Spectrum, Tools > Signal probe) — `src/ui/MSUIRf.cpp`, `src/ui/MSRf.h`

### Spectrum scan
- Sweeps a band with the SX1262 and reads the instantaneous RSSI (GetRssiInst, best of 4 readings per step).
  Bands: US 902-928 MHz (default, 0.2 MHz steps), around the mesh frequency (±1 MHz), EU 863-870, or any range typed
  as `from to step` (150-960 MHz, at most 1024 steps). Step button cycles 0.025 / 0.05 / 0.1 / 0.2 / 0.5 / 1 MHz.
- Chart: bars = last sweep, orange tick = peak hold (Clear resets it), red dashed line = mesh frequency.
- The screen says that mesh receive is paused while the scan runs. The scan runs in bursts of at most ~12 ms with at
  least 25 ms of normal mesh receive between them, only while MeshCore is idle-receiving (never during a transmit or while
  a packet is arriving). After every burst the radio is put back on the mesh frequency in receive mode and checked.
- Stops by itself after 60 s (console: the seconds given, default 15, at most 600), when the page closes, or on a
  restore error. It never transmits.
- On stop the radio is fully restored (image calibration for the mesh frequency, sync word / RX gain / Heltec RX patch
  registers compared and rewritten if needed, `CustomSX1262::startReceive()`), every value is read back, and the screen
  and console report when MeshCore receives its next packet.

### Signal probe
- A probe is a zero-hop node discovery (`UITask::startDiscovery`, answers collected for 8 s), optionally followed by a
  status ping to the strongest repeater that answered and that this radio is logged in to (a repeater only answers
  status requests from its clients).
- Modes: Probe now; Auto (probe when GPS shows you moved the set distance, 50 m to 2 km, or at the set interval, 1 to 60
  min or "only when moved"). Auto probes are at least 30 s apart and are skipped while the TX budget is under the set
  percent (10/25/50/75). The airtime card shows MeshCore's TX budget (Dispatcher `getRemainingTxBudget`, aged with the
  airtime factor's duty cycle) and the TX airtime from the companion radio stats (`MSCmd::stats(1)`).
- Each result (time, GPS position, how many answered, best SNR, best RSSI when "Log what this radio hears" is on, the
  nodes, ping result) goes into a 64-entry PSRAM list on the page and into `/mslog.bin` as record kind 2.

### Probe records are local only (not uploaded)
The MeshSonar ingest (`meshsonar-infra/stack/ingest/src/normalise.ts`) accepts only the `packets`, `status`, `raw`,
`neighbors` and `serial/responses` subtopics; a `packets` message must carry a decodable MeshCore `raw` packet, and
shape rejects count toward the observer's automatic `bad_format` quarantine. There is no probe or position message, so
probe records are kept in the on-radio log only and are never published. The discovery answers themselves are ordinary
received packets and upload like any other packet when sharing is on.

Log record kind 2 (`/mslog.bin`, same 24-byte header as packets: 0xA5, kind, len, snr x4 = best SNR, seq, ts, ms,
rssi = best RSSI (127 = not known), lat, lon in 1e-6 degrees): payload byte 0 format (1), 1 trigger (0 manual, 1 moved,
2 interval, 3 console), 2 answered, 3 ping (0 off, 1 answered, 2 no answer, 3 no logged-in repeater), 4-5 ping ms (LE),
6-9 ping repeater key prefix, 10 node count k (≤ 21), then k × 8 bytes: key prefix[4], node type, SNR we heard x4,
SNR it heard us x4, RSSI (127 = not known).

### Console
- `scan 902 928 0.2 [seconds]`, `scan stop`, `scan status`, `scan dump` (every bin: `SCANBIN MHz last peak`).
- `probe now`, `probe list`, `probe status`, `probe auto on|off`, `probe ping on|off`.
