# LilyGo T-Deck and T-Deck Plus

Env `meshsonar_lilygo_tdeck`, one image for both. The T-Deck Pro, Max and the 2026 V2 are other hardware and are not covered.
Board code: `src/variant/tdeck/`, `src/board/MSKeysTDeck.*`, `src/board/alt/MSTouch.cpp` (touch GT911, also for other boards than the
Heltecs; `src/board/MSTouch.cpp` stays the V4's and R8's alone).

## Using it
| Input | Does |
|---|---|
| Roll the ball | moves the orange outline |
| Click the ball | presses what is outlined |
| Hold the ball down | what a long touch does |
| Keyboard | types; in a chat it starts a message |
| #% next to Send | signs the keyboard lacks: % & < = > [ ] { } ^ ~ \| \\ ` |
| Touch | everything, as on the other radios |

Settings > Screen > **Invert colors** (some panels come reversed). Settings > Advanced > **Reverse trackball**. Settings > Device > **Hardware check**
shows what the radio found and counts keys, ball steps and packets.

## How it works
- Screen, memory card and LoRa share one SPI bus (`MS_ONE_SPI_BUS`): one host, one lock, drawing in small pieces.
- Touch, keyboard and sensors share one I2C bus. The GT911 answers at 0x5D or 0x14; both are tried. A touch ends after 250 ms without a
  frame, so a silent chip never leaves a finger on the screen.
- GPS: looked for at the first starts and remembered (a plain T-Deck has none). GPS page > **Look for a GPS** tries again.
- DIO2 switches the antenna (true), TCXO 1.8 V.
- No radio found: the screen says so and the USB stays free, so the install page can put the old firmware back.

- Start: about 5 s (timed on a T-Deck Plus, `src/board/MSFsNames.h` says why it once took 36 s).
- `esptool` needs `--after watchdog-reset`: after its usual reset a radio that was put into download mode by hand stays there.

## Data guard (`MS_DATA_GUARD`, `src/board/MSGuard*`)
MeshCore formats storage it can't read and makes a new identity when it finds none. The guard runs just before that, at the end of
`radio_init()`:
1. Storage empty: formats it. Not empty and not readable: nothing happens until the owner types ERASE.
2. No identity file: looks in the other places companion firmware keeps the key, in the settings area and on the card. A key from the
   settings area is taken over; one on the card is used after USE; contacts without a key need NEW.
3. More than 350 contacts: the whole list is kept in `/contacts3.full`, the radio gets the favorites and the newest.
`test/test_guard` runs the rules on a computer.

## Install page
`/firmware/lilygo-tdeck/`, listed on `/firmware/` as a test build (`"test": True` in `tools/release.py`). See `docs/UPDATES.md`, "Test builds".
