# The Bluetooth link to a phone: slow links and how to test

## What went wrong (V4, 24 December 2026)
After about five minutes without a phone, the next connection could move only 4 to 6 frames every four seconds. The signal
was strong, the main loop was not busy, and it lasted for the whole connection. It also happened with no app, only a
script that asks for the contacts.

| 172 contacts, V4 unconnected for 5 minutes before | Time |
|---|---|
| 2.4.3 before the fix, Wi-Fi on | more than 90 s (142 of 172 came) |
| 2.4.3 before the fix, Wi-Fi off | 7.9 s |
| 2.4.3 with the fix, Wi-Fi on | 2.4 s |

One run each. Reconnecting within seconds was always fast (14 of 14), which is why quick tests did not show it.

## What the firmware does now (`src/board/MSBleTiming.h`)
1. It asks for a connection interval of 15 to 30 ms (before: 15 to 45 ms).
2. A frame that waits 250 ms: Bluetooth goes before the radio's own Wi-Fi (they share one antenna), until 10 s are calm.
3. A frame that waits 900 ms: the phone is asked for another interval, again every 2 s while it stays slow.

In the run after the fix, steps 2 and 3 did not have to act. So on hardware only step 1 is shown to help; 2 and 3 have
native tests (`test/test_bletiming`). Whether the cause is the radio's Wi-Fi or a clash with another link of the phone or
computer is not proven.

## Test
- Leave the radio without a phone for at least five minutes, with Wi-Fi on, and send it no console commands that wake the
  screen. Then connect. A quick reconnect proves nothing.
- Console `ble`: interval, longest wait of a frame, new timings asked for. `prof`: main-loop pauses.
- On a Mac, `log show --info --debug --predicate 'process == "bluetoothd"'` shows the interval both sides agreed on.
- The simulator and the emulator have no Bluetooth. The app repo's `tools/ble_bridge.py` lets the app in either one use the
  computer's Bluetooth. That is a real link to the radio, but not a test of a phone's own Bluetooth.

## Pairings (2.4.5)
Up to 2.4.4 the radio kept only the last paired device that sends "client supported features" (iPhone, Mac, newer Android):
NimBLE sizes that table by connections (1), and when it is full deletes the oldest pairing. The first phone then failed
with "Peer removed pairing information" until the radio was forgotten on that phone. Now 8 of each, checked at build time in
`MSBleNimble.cpp`. Stored pairings are kept by the update.
