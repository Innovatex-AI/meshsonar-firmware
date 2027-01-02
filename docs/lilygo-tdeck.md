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

| Alt + letter | a shortcut; hold Alt for the list, change them in Settings > Lock and keys > Shortcuts |
| Alt alone, on a map | brings the tabs back, or puts them away |
| Backspace, nothing typed | back |

Alt needs keyboard firmware from June 2025 or later. An older keyboard reports only Alt + C, which locks; Settings > Lock and keys > Check the
keyboard again, and the Keyboard line in the hardware check, say which one it is.

**Pocket lock:** Alt + L, the lock in the status bar, or by itself after the screen went off. Dark screen; touch and ball do nothing. It opens
with any key twice, Alt + L or a held Space (Settings > Lock and keys).

**Settings** has eight groups; typing on the page looks for a setting. Settings > Device > **Hardware check** shows what the radio found.

## The screens (2.5.0 on the T-Deck, all four radios since 2.6.0)
One set for every radio. What a board lacks is asked with `MS_HAS_SD`, `MS_HAS_MIC`, `MS_KEY_NAV`, `MS_NO_TOUCH`, `MS_SHORTCUTS` or `MS_ALT_KEYS`,
never by its name.
- `src/ui/MSKit.*`: the one set of parts (rows, chips, buttons, sheets, bubbles) and the `Look` choices. A page takes its colors, heights and
  radii from there and never its own, so Settings > Look changes every page at once.
- Tabs: Chats, Contacts, Map, Drive, Analyze, Tools, Settings (`build_rail` in `MSUI.cpp`). Map pages are 320 px wide and the tabs slide over them.
- Contacts and people: `MSUINodes.cpp`, `MSUIPeople.*`, `MSPeople.*`. A nickname, note, color or block is a record on the radio, separate from
  MeshCore's contact, because an advert overwrites a contact's name. Other apps see MeshCore's own contacts, unchanged.
- Drive (`MSUIDrive.cpp`), change of region (`MSUIRegion.cpp`), map packs (`MSMapLib.*`, `MSUIPacks.cpp`), Analyze (`MSUIAnalyze.cpp`, `MSHeard.*`),
  link test, waypoints, files, backup and voice notes (`MSUITools2.cpp`, `MSMic.*`).
- Large scratch arrays go to PSRAM with `MS_BIG` (`src/board/MSBig.h`): internal memory is what Bluetooth and Wi-Fi need.

## Storage
`partitions_tdeck_16MB.csv`: two 3.1 MB app slots and 4.75 MB for the built-in map. Identity, contacts, settings and messages keep their places.
**2.4.31 and older have smaller app slots, so 2.5.0 cannot arrive over the air: it takes one USB install, without erasing** (bootloader,
partitions, boot_app0 and app). The map has to be loaded again. Every pack fits without a card (docs/map-packs.md).

## How it works
- Memory card (FAT32, seen at a start of the radio). `/meshsonar/maps` map packs, `backup`, `shots`, `voice`, and by switches in Tools > Files:
  `drives` (CSV + GPX, on at first), `messages` (a CSV a month, off), `packets` (a CSV a day, off). Code: `MSSd`, `MSMapDl`, `MSMapLib`,
  `MSCardLog`. Console: `sd`, `sd test [KB]`, `sd hz N`, `mapdl all`, `mapdl stop`, `cardlog`.
- Screen, memory card and LoRa share one SPI bus (`MS_ONE_SPI_BUS`): one host, one lock, drawing in small pieces.
- Touch, keyboard and sensors share one I2C bus. The GT911 answers at 0x5D or 0x14; both are tried. A touch ends after 250 ms without a
  frame, so a silent chip never leaves a finger on the screen.
- First start (country, name, path bytes, basics): `docs/first-start.md`.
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
