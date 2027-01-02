# ThinkNode M9

Env `meshsonar_thinknode_m9`, board code in `src/variant/m9/` and `src/board/MSKeysM9.*`. One image for both hardware versions.

## Keys
| Key | Does |
|---|---|
| Arrows | move the orange outline; scroll when nothing is left to stand on; move the map on the map page |
| OK | presses what is outlined; in a text: sends or saves it. Held: pocket lock |
| Back | closes what lies on top, then goes back a page |
| Chat | Chats; on Chats: the next unread chat |
| Home | Home; on Home: the map |
| Map | the map, then Drive, then Analyze |
| Location | the map, centered on you. Held: the GPS page |
| @ (menu key) | on Home with nothing outlined: Settings. Else what a long press does with touch: a message's menu, changing a home tile; on the map: to its buttons and back |
| Ctrl | a list of letters; the next letter opens that page (Ctrl, D: Drive). Ctrl twice: quick settings |
| Del, held | deletes a letter, the whole text |
| Letters | in a chat: start a message. On the map: + and - zoom, L layers |

The letters are those of the T-Deck's Alt shortcuts and change in Settings > Lock and keys > Shortcuts. What each key is for follows its picture
and what the radio's own manuals say: Elecrow's wiki pages for MeshCore and Meshtastic, the MeshCore user manual (PDF) and the owner's manual
sold with it (Chat goes to the next conversation, Home turns between home and map, Location centers the map).

A key on a dark screen only lights it. "Delete" and other hold-to-confirm questions want OK three times.

## How it works
- `src/ui/MSUIFocus.*` (flag `MS_KEY_NAV`) finds what can be pressed on any page by asking LVGL, so pages need no code of their own.
  OK makes a tap at that spot through the normal touch path. An object that only answers to a long press gets it from OK as well.
  `KEY_SKIP` on an object makes the arrows pass it by.
- `src/board/MSKeysM9.*` reads the keyboard chip on its own task every 15 ms; `MSKeysM9Core.h` decides what is one press
  (test_keys_m9). GPIO 20 is the keyboard's data line and also the ESP32-S3's own USB: that USB block is switched off first. The
  USB port is a separate CH340K chip on UART0, so flashing, backup and the console do not depend on it, and nothing has to be held.
- Hardware versions: the keyboard answers at 0x6C on older boards and 0x6D on newer ones; the GPS switch works the other way round on
  the newer ones. The driver tries the way that fits, then the others, until the GPS talks. Device info shows what was found.
- Radio: LR1110 through MeshCore's own wrapper. Its firmware is never updated by us. The channel scan has no activity check on this
  chip (RadioLib always puts that result on the interrupt line); it ends with standby, the mesh frequency and
  `CustomLR1110::startReceive()`, which sets the interrupt line and clears the flags the way MeshCore does for every receive.
- Screen, memory card and radio share one SPI bus (`MS_ONE_SPI_BUS`). The battery is not measured while Wi-Fi uses that converter.

- Sizes: `KEYSZ(touch, keys)` in `src/ui/MSUIPriv.h` gives the second size on a radio with only keys (`MS_NO_TOUCH`, the M9). A control
  that no finger has to hit is 22 to 30 px high, not 40 or more. Use it for every new control; the T-Deck, V4 and V4-R8 get the first
  size. The map's pins and names are a step smaller too (`MSMapLook.cpp`), and the side menu has its own narrow face so that
  "Contacts" is whole.

## Install page
`/firmware/thinknode-m9/`, listed on `/firmware/` as a test build (docs/UPDATES.md, "Test builds"). Its texts and pictures are the `m9` row in `tools/release.py`; the
pictures come from the simulator (`web/flasher/shots/thinknode-m9`). The radio is reached through its CH340K chip: 921600 baud, 115200
after two faults, and a restart over RTS at the end. Test with `node tools/test_safe_page.js /tmp/dist /tmp/pictures thinknode-m9`.

## First checks on a radio
Start and screen, a message each way, every key, GPS on both versions, battery percent, buzzer, sleep and wake, a channel scan
followed by a message, Bluetooth pairing, an update over Wi-Fi. Settings > Device info shows what the radio found.
