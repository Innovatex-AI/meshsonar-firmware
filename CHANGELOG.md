# Changelog

## 2.6.1: online map tiles on the V4
- V4: online map tiles load also when the free memory is in pieces. Before, zooming closer than the map pack could stay on the enlarged pack.
- Coverage and repeaters on the map: a failed fetch is tried again after a minute (three times), then every 5 minutes as before.

## 2.6.0: one set of screens for all four radios
- Heltec V4, V4-R8 and ThinkNode M9 get the screens 2.5.0 gave the T-Deck: tabs for Drive and Analyze, full-screen map with layers, contacts with
  nickname, note and color, people from channels, Look, grouped settings with search, pocket lock, link test and waypoints. The flag
  `MS_TDECK_UI` is gone; only hardware differs (see docs/FEATURES.md). Upright screens have the tabs as icons along the bottom.
- ThinkNode M9: Chat, Home, Map and Location keys go one step further when pressed again, Ctrl opens a list of letters that jump to a page,
  OK held locks it, and the keyboard light can be set.
- Map packs: 90 packs did not fit the T-Deck without a card. They are stored smaller now (same pixels, `tools/mapsqueeze.py`), so all 211 fit
  every radio. A radio that has the older file keeps it; it is the same map.
- V4 (2 MB PSRAM): map tiles and the rows of pages that are not shown are given back when a page is left. Before, a tour of the new pages left
  90 KB and map downloads failed.
- Fixed: the radio could restart when Map packs loaded its list again while the Download tab was open (2.5.0 too).
- Fixed: the "Set up" row in Settings wrote past the end of its list (2.5.0, all radios).
- Program space: no kerning between accented letters, LVGL's null checks out.

## 2.5.0: a new T-Deck, and a first start that asks what it needs
All radios:
- First start: a new radio asks for your country (MeshCore's radio presets), your name, path bytes, and basics (time zone, clock, distances,
  colors, position). Only on a radio without settings, never after an update. Settings > Set up opens it again.
- Radio settings: "Choose a preset" has MeshCore's presets for 22 places, not only USA and Canada. Ten more time zones.

LilyGo T-Deck and T-Deck Plus; needs one USB install (bigger app slots, nothing is erased):
- Pocket lock: dark screen, touch and ball do nothing, opens with keys. Alt + letter shortcuts, all changeable.
- Chats: add or message anyone you see in a channel, block, pin, delete with Undo. Contacts: nickname, note, color, path, permissions, and a
  Heard list of everyone whose advert came in.
- Map: buttons that fade, layers, map packs from MeshSonar over Wi-Fi, more of them on a card. Drive and Analyze are tabs of their own.
- Tools: link test, waypoints, files, backup, voice notes, screenshots. Settings in eight groups with search; Look changes every page.
- Memory card: all 211 map packs with one tap, a Format button for a card the radio cannot read, and drives (CSV, GPX), messages and packets
  kept on the card, each with its own switch under Tools > Files.
- Themes Light and Red night.
- Fixed on the radios with 8 MB of fast memory (T-Deck, V4-R8, ThinkNode M9): opening the MeshSonar sharing page restarted the radio. Thanks
  to cdp1337 for the report.

## 2.4.31: the T-Deck starts in 5 seconds, and its install page works in Chrome on a Mac
- Start: 36 s down to 5 s, timed on a real T-Deck Plus. SPIFFS reads through the whole storage to say that a file is not there, and the
  start asked for dozens of such files. `src/board/MSFsNames.*` reads the names once and answers from that list. `prof` shows the counts.
- T-Deck map: the zoom and locate buttons are 26 px, not 44, in a column on graphite (`MS_SMALL_MAP_BUTTONS`).
- An empty card slot no longer costs seconds: a card is asked for with one command before the SD library tries three speeds (T-Deck, ThinkNode M9).
- Install page (T-Deck, ThinkNode M9): Chrome on a Mac lost bytes while the radio was read, so Connect and Copy failed. The page now reads
  in small confirmed packets, asks again for only the 16 KB that differ, and skips empty storage by the chip's own MD5. After an install a
  radio with its own USB restarts through the chip's watchdog, which also works when it was put into install mode by hand.

## 2.4.30: V4-R8, the touch test finds the right numbers
- Heltec V4-R8: the first photos from 2.4.28 showed that the touch test had taken other numbers of the touch chip for its sensors, and had
  read only half of its memory. It now reads all of it, and only takes the 12 numbers from which the place of your finger can be worked out.
  Hold each cross until the next one shows, about half a second, then take a photo of each of the two codes. Thanks to Battlehippo for the photos.
- Touch itself works as in 2.4.27. Nothing changes for the Heltec V4, the LilyGo T-Deck and the ThinkNode M9.

## 2.4.29: a cursor while you type
- All radios: the text field shows a blinking cursor from the moment the keyboard opens, in messages, passwords, names and commands. Until now
  it only came after a touch in the text, so a space at the end of a word could not be seen. Thanks to Battlehippo for the report.
- All radios: when a space fills the line, the text moves up so the cursor stays in sight.

## 2.4.28: V4-R8, the touch test finds the sensors by itself
- Heltec V4-R8: the touch chip in a real V4-R8 runs a newer program than the one we had read, and keeps its 12 sensors in another place. So
  the square codes of 2.4.26 and 2.4.27 held no sensor values. The touch test now reads the chip's whole working memory and finds
  the sensors by itself, in any version of that program. Hold each cross until the next one shows, then take a photo of each of the two codes.
- Heltec V4-R8: corrected: the zero point shown by 2.4.25 was read from the wrong place too, so it said nothing. Whether the zero point is
  right is open again, and this test shows it.
- Touch itself works as in 2.4.27. Nothing changes for the Heltec V4, the LilyGo T-Deck and the ThinkNode M9.

## 2.4.27: V4-R8, touch held sideways
- Heltec V4-R8: held sideways, touches landed too low on the screen. The touch correction was made from tests with the radio upright, and
  part of it pushed the wrong way sideways. Sideways now has its own. On the first touch test made sideways, 19 presses, it brings
  the average from 15 pixels off to 12 and the worst press from 32 to 20. Thanks to Battlehippo for the test.
- Heltec V4-R8: with that, the top of the Enter key no longer counts for backspace.
- Upright nothing changes. Nothing changes for the Heltec V4, the LilyGo T-Deck and the ThinkNode M9.

## 2.4.26: V4-R8, the touch test shows what the touch chip feels
- Heltec V4-R8: in the touch test (Settings > Advanced > Touch test) you now hold each cross until the next one shows. The last two pages
  are square codes with every press, what the 12 sensors of the touch chip felt, and the settings the chip runs with. A photo of each is
  enough for us to work out why touches land beside the finger. There is nothing personal in them.
- Heltec V4-R8: the new zero point of 2.4.25 is gone again. It made no difference on a real V4-R8. (The number it showed there was not a real reading, see 2.4.28.)
- Nothing changes for the Heltec V4, the LilyGo T-Deck and the ThinkNode M9.

## 2.4.25: V4-R8, the touch chip finds its zero point again
- Heltec V4-R8: the touch chip restarts together with the screen, so it stored its zero point (what its sensors give with no finger
  there) while the screen was still dark. A lit screen shifts the sensors, and one sensor that is off far enough stops the chip from
  ever correcting itself. The radio now asks the chip for a new zero point once the screen is lit and nobody has touched it for 1.5
  seconds. It happens by itself, after every start and every wake. If the old zero was that far off, our own correction for the
  edges is left out. This comes from reading and running the chip's own program; a real V4-R8 has yet to show how much it gains.
- Heltec V4-R8: the touch test's result shows how far the zero point was off.
- Heltec V4-R8: held sideways, backspace only answered when pressed almost a row too high. The touch correction of 2.4.24 left out a
  strip of the panel. That strip lies under backspace when the radio is held sideways, and near the double tick when it is held upright. Sideways, the top edge of
  the Enter key also counts for backspace.
- Heltec V4-R8: the double tick in Chats (mark all read) takes the whole upper right corner, and is there only while something is unread.
- Heltec V4-R8: the touch test (Settings > Advanced > Touch test) has four more crosses, in the strips it did not cover.
- Not run on a real V4-R8 yet.
- Nothing changes for the Heltec V4, the LilyGo T-Deck and the ThinkNode M9.

## 2.4.24: V4-R8, touch lands on the button you meant
- Heltec V4-R8: a second touch correction, from 90 presses on a real V4-R8. After the top of the screen (2.4.22) it now also covers
  the middle, the right side and the lower right corner.
- Heltec V4-R8: a press just beside a button counts for that button.
- Heltec V4-R8: in a message, a press between two letters goes to the one the word goes on with. A press on the middle of a letter
  always types that letter. It follows Settings > Messages, sounds > Word suggestions.
- Nothing changes for the Heltec V4, the LilyGo T-Deck and the ThinkNode M9.
- Thanks to Battlehippo for testing touch on the V4-R8 again and again, and to 511 for testing the ThinkNode M9.

## 2.4.23: ThinkNode M9, smaller controls
- ThinkNode M9: the zoom buttons and other controls are much smaller, so more of the map and of every page fits on the screen.
  They were sized for a finger, and the M9 is used with keys.
- ThinkNode M9: the map's icons are easier to see, and "Contacts" is whole in the side menu.
- Nothing changes for the Heltec V4, the V4-R8 and the LilyGo T-Deck.

## 2.4.22: V4-R8 touch near the edges
- Heltec V4-R8: touches near the top landed too low and too far right, and at the lower right a little too far left. This is now
  corrected, by the average of three touch tests on one V4-R8. The middle of the screen is as before. About 12 pixels of error stay:
  they differ from one press to the next.
- The touch test's result also shows what the panel itself reported, at the first contact and with the finger held.
- Nothing changes for the Heltec V4.

## 2.4.21: V4-R8 touch, and the button can turn the screen
- Heltec V4-R8: the touch controller starts anew each time the screen comes back on, with no finger on the glass. A touch on the dark
  screen lights it when the finger lifts.
- Heltec V4-R8: Settings > Advanced > Touch test. Press 15 crosses, and the screen shows where each press landed and how far off it was.
- Settings > Screen > Press the button twice: "Turn the screen" is a new choice (V4 and V4-R8).

## LilyGo T-Deck and T-Deck Plus, first version (2.4.20)
- One download for both. Touch, keyboard, trackball, speaker and GPS (Plus) work together; the ball reaches every button.
- Your identity, contacts and channels stay when the radio ran MeshCore. Storage the radio can't read is never erased without your word.
- Settings > Device > Hardware check shows what the radio found, on one page.
- Nothing changes for the Heltec V4 and V4-R8.

## ThinkNode M9, first version (2.4.20)
- One download for both hardware versions of the Elecrow ThinkNode M9. It finds out by itself which one it runs on.
- Every page, button and list is used with the keyboard: arrows move an orange outline, OK presses, Back goes back, the @ key opens
  what a long press opens on a touch screen. Letters start a message in a chat. On the map the arrows move the map.
- The word suggestions of 2.4.19 stand over the text: Down goes to them, OK takes one.
- Nothing changes for the Heltec V4 and V4-R8.

## 2.4.20: numbers and names are no longer cut off
- Drive: the closed strip under the map showed "..." in place of its numbers (heard, last ping, next). With large letters upright the third
  number no longer runs out of the line.
- Drive, open strip: "repeaters" is whole upright and in Large text (it was "repeat..."), and so are the numbers over the words.
- Drive, map: in Large text sideways the town name no longer lies on the map's scale; it is left out while the strip is open there.
- Drive, Repeaters: a long name takes its room from the signal bar beside it, and gets smaller letters before it is cut.
- Chats: upright, the line under a name shows the whole SNR ("SNR 8.2", it was "direct · SNR ..."). The route still stands with every
  message, and in the bar when the radio lies sideways.

## 2.4.19: word suggestions and a T9 keypad
- Messages: while you type a word, the words that fit it stand over the keyboard (upright under the text, sideways in the top bar).
  A touch puts the word in with a space after it, and a period, comma or question mark takes that space back. Nothing you typed
  is changed by itself. 5,000 English words, chosen by how often people use them in short messages, with the words of the mesh.
- T9: the T9 key next to 1# turns the keyboard into twelve wide keys. One press for each letter; "next word" goes through the
  words that fit, "Spell" types a name letter by letter, and holding a key types its number. The radio keeps your choice.
- Passwords, names and repeater commands keep the keyboard they had and get no suggestions. The suggestions learn nothing from what you type.
- Settings > Messages, sounds: Word suggestions, on or off.
- Send sends with one touch, always. After a touch lit the screen the first Send used to ask for a second one, on T9 nearly every time.
  Sharing a contact no longer asks either.
- Full keyboard: from the second message on, the second letter could come out as a capital too ("TIme"). One capital, then small letters.
- A text typed on the radio in a long chat arrived but often showed "Not delivered": the radio was busy drawing the chat or writing to
  its flash when the answer came back. Now both wait until the answer is here, or was due, about half a second.
- The radio's own web pages are orange on dark like the rest of MeshSonar.
- Fonts, town names and the web page take less space, which made room for this. Every letter and all 3,692 town names are still there.

## 2.4.18: a slide is not a hold
- Keyboard: a finger that started on a quick phrase (Test, Copy, Ack) and slid off it for half a second sent the phrase. Now only a
  touch adds it and only a hold on it sends it.

## 2.4.17: V4-R8 touch, and plain facts about a repeater
- V4-R8: a touch counts where your finger lands. The reports of that kit's panel wander while a finger holds still, and since 0.4
  the last one before the lift decided, so a key or a row next to your finger could be picked. No calibration is needed, and it
  holds in every rotation. One row of the screen that never answered to a touch answers now.
- The V4's touch is unchanged, and a test keeps it that way.
- Contacts, a repeater or a room: "From MeshSonar" shows when it was last heard and by which observer, the packets it passed on, its
  neighbors, its share of the region's traffic and its battery. It no longer rates the repeater or tells you what to do.
- Lock screen: a swipe that started on the clock or between two items went back to the last page. Now only a touch does.

## 2.4.16: a swipe is not a touch
- Lock screen: a finger that swiped over an item opened it, and a slow swipe opened its choice. Now only a touch or a hold does.

## 2.4.15: small corrections
- Updates: after an update over USB the page could still name an older version as the newest one. It now forgets the result of
  an earlier version.
- Chats, the command line and Discover show AM or PM with the time, as the clock does.
- The small line under a message is no longer cut off. Under your own messages the mark for sent, delivered, heard or failed
  shows again; only its words were left.
- The size of an update is given in MB.
- Offline map: a download started right after Wi-Fi came back tries up to three times before it says that the server cannot be reached.

## 2.4.13: no more pause when Wi-Fi comes back
- Each time the radio signed in to MeshSonar or another server, at the start and whenever Wi-Fi came back, the screen, touch and
  the mesh could stand still for up to 3 seconds. The sign-in now runs on the chip's other core, beside them.

## 2.4.12: every path of a message, one by one
- A message often reaches you by several paths. Its Details now list each one: hops, how often it was heard, how much later
  than the first copy, signal and the repeaters by name.
- Touch a path to see it alone on the map, its repeaters numbered in order. "All paths" shows them together, each with its
  own color and number. Touch a line or a number to pick one.
- Your own radio is the white dot named "You". A long path counts its middle ("4 more"); touch the text to read every name.
- A dashed line means that a repeater is likely but not certain, because its ID is only one byte. A dotted line passes a
  repeater whose position is not known.
- The same for messages you sent: the paths by which repeaters passed them on.
- A packet in the Rx log lists the paths of all its copies too.
- The radio keeps the paths of the newest 96 messages, also after a restart.
- Discover, GPS, Radio and the other tools opened from the lock screen light the tab they belong to, and Back goes there.
- Drive settings: with large text the time of a long drive is no longer cut off.

## 2.4.11: a lock screen worth looking at, and every emoji
- New lock screen: a big clock, your direct messages, your three newest channels, Drive with start and stop, Discover,
  position and radio, each with its figures. Touch one to open it. Hold one to put something else there.
  Drive starts and stops with two touches, so a brush in a pocket does neither. After a touch lit the screen, Start
  drive on the map and in the quick panel wants two as well.
- After a touch lit the screen, the first Send asks for a second touch, unless you typed the message or pressed the button.
  In a test of 1,000 dark screens touched like in a pocket, 53 messages went out instead of 251.
- With "Button only", a message that lights the screen no longer lets touches through before you press the button.
- A new message lights the lock screen and shows on its item. It used to jump to the last page with a banner over it. The
  button lights it too, and a second press goes back.
- Tiles or a list: Settings > Screen > Lock screen. "Messages on the lock screen" hides names and texts and keeps the counts.
- A touch on the clock at the top of any page opens the same screen.
- Every emoji shows: 1,406 instead of 55. Accented letters, curly quotes and signs like € and → show too, in messages, names
  and channel names.
- An emoji reaction from another app shows under the message it belongs to. It used to show as text like "r:eb83:02".
- Quick messages start with 34 emoji.
- A chat with new messages opens with the line "2 new" at the top and the new messages under it. With one new message, the
  line used to be the last thing on the screen and the message was below the edge.
- The Drive item says that it waits for GPS, or that the fix is lost, instead of "0 of 0".
- An open list or question closes when the screen goes dark, so a touch in a pocket cannot answer it. Esc on a keyboard
  closes a list.
- Drive settings: a long time or distance of the last drive is no longer cut off in normal text.
- Time zones for Manitoba, Alberta with the Northwest Territories, and British Columbia with Yukon, which no longer change
  their clocks. The list opens with the time in each zone. A zone you chose before stays as it is.
- A backup of the settings also keeps the wake setting, the 24-hour clock, the units and the lock screen.

## 2.4.10: the drive count fits
- In a drive with unread messages, or with new repeaters found, the drive count in the top bar was cut off. It now shows
  as much as fits: "DRIVE 12/40", then "12/40", then the mark alone.
- With large text, sideways, the map credit no longer runs under the zoom button.

## 2.4.9: settings that show and stay
Every setting was changed, looked at and looked at again after a restart. These were wrong:
- Bluetooth switched off stays off after a restart, from Settings and from the Quick panel. It used to come back on.
- Position sharing, acks, the amplifier, RX boosted gain and the three telemetry settings show the new value at once. The
  old one used to stay on the screen for a second or more.
- Trying a radio setting and pressing Revert shows the old value again. The page kept showing the one you gave up.
- A region code you type shows in capitals, as it is saved.
- Sideways, the middle of the map is the middle of the part the buttons leave free, at every zoom. The zoom button used to
  cover your position.
- With 256 direct messages waiting for the phone and no channel message among them, the radio keeps those and leaves
  the next one out of the phone's list, as MeshCore does. The oldest used to go. Every message is still in the radio's chats.
- A name on the map no longer lies over another repeater's pin, a button, the scale or your position. A name with no free
  side is left out; tap the pin to see it. Town names keep clear of the buttons and of you. A long name on the pin's card takes two lines instead of covering the text.

## 2.4.8: every repeater on a path by name
- Device info: the amplifier has its own line, and "Drive upload" fits. Both were cut off with large text sideways.
- Repeater page: how long ago you logged in is no longer cut off with large text, and a position is not split in the middle
  of a number.
- A message's path names every repeater in your contacts. The last 8 contacts of the list were left out, and a long path
  was cut short.
- Every other place with a path names its repeaters too: a contact's page, a trace, Discover and the Rx log. A known
  repeater shows its name alone, one without a known name shows its ID.
- Typing a command offers commands with that name first, then those that only mention it.

## 2.4.7: a clearer idle screen, and repeater commands in their own place
- The idle screen always says how to wake the radio: "Touch to wake", or "Press the button to wake" when touch is off.
  With Button only, a touch on it lights that line, so the screen never looks frozen.
- The idle screen shows the date, phone link, battery, clock, a running drive and your newest unread messages. With a
  screen PIN it shows only how many there are. Frequency, noise, node count and region are gone from it.
- Commands sent to repeaters, rooms and sensors no longer show up as chats. Each node has Commands on its own page, with
  a log of what you sent and what it answered. Earlier commands are there too.
- Commands lists every command MeshCore 1.19 takes over the air, in groups, each with Get, Set or Send.
- Typing a command offers what fits, by its name or its meaning ("power" finds tx). The line above the field says what
  goes after it, and the usual values are one tap. Tab completes on a hardware keyboard.
- Capital letters no longer break a command: "VEr" is sent as "ver". "?" and "help" open the list, and a command MeshCore
  does not know is named as such while you type.
- Drive pings on #wardriving that carry a position are left out of the chats like the others.
- Commands that can cut a node off or change its password (reboot, set radio, password and others) ask first.
- The keyboard fills the whole screen when the radio lies sideways. A strip of the page behind it used to show.

## 2.4.6: the radio's settings over Bluetooth
- The app can read and change the radio's own settings, sharing, updates and packet log over Bluetooth. Before, that
  needed the radio and the phone on the same Wi-Fi. No extra pairing. (docs/APP-INTEGRATION.md, 4b)
- Asking for the packet log no longer stops the radio. With a full log, working out its size took seconds and could
  restart the radio, over Wi-Fi and Bluetooth, in every version since the log moved to its own storage.
- The radio keeps the screen brightness you chose after a restart.

## 2.4.5: every screen read again
- Same words as MeshCore: "Zero-hop advert" and "Flood advert" instead of Announce, "path" instead of route, "RX boosted
  gain", "1 ack" or "2 acks". Signal is Excellent, Good, Fair, Weak or Edge everywhere.
- Sharing is On, Live or Off. On was called "Hand off": the app uploads, or the radio does every 15 minutes on Wi-Fi.
- Text that was cut off now fits: radio stats, GPS, Sensors, Device info, chat titles, Updates. With large text, every
  figure in those lists has its own line.
- Radio and node: each value stands right under its name.
- Sensors, GPS and Device info use the unit you chose for distances (°F, ft and mph, or °C, m and km/h), not both.
- Shorter explanations on Radio, GPS, Sensors, Sounds, Noise floor, Updates and MeshSonar account.
- Turning Bluetooth off in Settings asks first while the phone is connected.
- Repeat packets says at once when MeshCore does not allow it on your frequency. Before, the switch jumped back by itself.
- Drive settings no longer repeats the list of repeaters: it is the Repeaters tab. Stats captions fit on the screen.
- The radio remembers 8 paired phones, tablets or computers. Pairing a second one used to delete the first, which then
  could not connect until it was forgotten and paired again.
- A message that arrives in a chat left open on the radio stays unread, so a locked phone still shows its alert. The
  next touch on that chat reads it.
- An open channel no longer reads the radio's flash every second.
- Share contact says so when this radio has no advert of that contact to send, instead of "radio busy".
- Without a GPS fix, Sensors no longer shows an altitude of 0. The Clock row and quiet hours show AM and PM like the
  rest.
- Rx log names packets in plain words: Channel message, Message, Channel data.
- Discover shows each repeater's name on its own line, and the signal both ways is no longer cut off.
- The High contrast theme uses the same orange as the rest, no cyan or purple.
- A contact whose name starts with an emoji shows letters on its tile, not an empty square.
- Radio stats no longer has a second button to the Noise floor page. It is the tile above.

## 2.4.4: fewer things on a screen
- On Home, the line under Nodes no longer ends in dots: when the name of the newest node does not fit, only its age shows.
- Settings has six sections instead of nine: Phone and Wi-Fi, Radio, "Messages, sounds", Screen, MeshSonar, Device.
  Fourteen settings most people never touch are under Advanced at the end. No setting is gone.
- Drive settings, map layers, Device info, MeshSonar sharing and the page of a contact or repeater open with the few
  things you use. The rest is one tap away, under Advanced, Look, Technical, Admin commands or More.
- The buttons on a contact or repeater page no longer lose the ends of their names when the screen is held sideways.
- The check-up of a repeater comes below its buttons, so nothing moves under your finger. What to do about it is under More.
- Without a GPS fix, sharing stays connected and sends the radio's battery and uptime from its last position. Before, it
  dropped the connection after every packet indoors, and the website kept an old battery value.
- Answers to commands sent from the phone no longer fill the chats on the radio. They go to the app, as before.
- In Settings, the setting you pressed stays in the middle of the screen when the screen turns or is redrawn. On a radio
  without a motion sensor you can turn it all the way round without moving your finger. The quick panel stays open too.
- Close and back buttons at the top left have a larger touch area, also held upright.
- New under Settings, Screen: "Wake the screen with". Choose "Button only" and a brush over the dark screen does nothing;
  one press of the button turns it on. What pressing the button twice does is now set right below it.
- V4-R8: the touch screen is read at the rate that was good on the R8 itself, and two broken reports in a row no longer
  end a press.
- After a restart, a repeater that answers a request counts as logged in again.
- Held upright, Device info shows long lines whole.
- The app can show how many repeaters passed on a channel message typed on the radio. This needs a MeshSonar app that reads it.
- Chats and contact pages say "via 2 repeaters" or "Direct" instead of hops, as the app does.

## 2.4.3 (2026-12-24): the radio gets the messages only the phone has
- Messages that are on the phone and not on the radio are now copied to the radio, with their time, their place in the
  chat and whether they were read. This needs a MeshSonar app that supports it. The radio keeps 300 messages: when it is
  full, old channel messages go first, chats with contacts and repeaters stay.
- Copied messages make no sound and do not wake the screen. The radio never sends them again by itself, and a message you
  deleted on the radio does not come back while the radio still remembers it.
- When a phone app sets the time and the radio's clock was already right, the clock now counts as set by the phone.
  Before, the times of received messages stayed marked as unsure.
- A Bluetooth link could move only a few frames every four seconds although the phone was right beside the radio, so
  contacts and messages took minutes. The radio now notices that, puts Bluetooth before its own Wi-Fi and asks the phone
  for another connection timing. The console command `ble` shows the link.

## 2.4.2 (went out inside 2.4.3): every question and line readable
- A question above the keyboard is shown whole. PINs, times, voltages and the frequency open the number keys.
- No more cut-off or overlapping text: the drive title, dates in the drive history, Map layers, the list in Settings with
  large text, the date on Home, and Sounds.
- Map layers have short names and one short line each.
- The open tab on the map is orange like everywhere else, its third tab reads Repeaters, and the names in the bottom bar no
  longer run together.
- On Home, AM or PM stands beside the time. Times in lists have no leading zero with the 12-hour clock.

## 2.4.1 (2026-12-24): no more pauses while saving
- The map keeps its coverage squares, repeaters and the region's driving rules over a restart. On a radio with a full file
  system they were not saved and had to be downloaded again.
- The screen and the mesh no longer stop for seconds while the radio saves something. Deleted data was only cleaned up when
  a write needed the room. The radio now does that while it is idle.
- The radio no longer runs out of memory and restarts while you use the screens. Every page kept its rows after you left
  it, so the map, contacts, New chat and a busy channel one after the other used up the memory. A page now frees its rows
  when you leave it, and a chat shows 50 messages at a time, with buttons for older and newer ones.
- Turning Wi-Fi off while the radio was loading something could restart it. Fixed.
- With the radio held upright, text is no longer cut off on Home, in page titles, on Device info, on the MeshSonar page
  and in the Rx log.
- A channel no longer shows the person button, which did nothing there.
- Contacts: the search button says Find, and "Announced recently" counts only what the list shows.
- Updates waits a moment for memory instead of giving up at once, and an old memory warning no longer stays on the page.
- The packet log from before 0.4 is deleted. Everything in it that was still waiting moved to the new log long ago.

## 2.4.0 (2026-12-23): the radio and the phone show the same chats
- With the MeshSonar app 1.0.26 or newer, the phone gets the radio's own message history: what you typed on the radio,
  what another phone already took, and when each message really arrived. Reading a chat on one marks it read on the other.
  Frames: `docs/message-history.md`. Other MeshCore apps never see them.
- A message sent from the phone, with any MeshCore app, now also shows in the radio's chat, with its delivery tick.
- Messages show the time they were sent, not the time the radio received them, unless the sender's clock is clearly wrong.
- When GPS, Wi-Fi or the phone corrects the radio's clock, the messages it stored with the wrong time are corrected too.
- A delivery confirmation that arrives while the phone is away is passed on when it is back.
- Drive pings no longer push messages out: they are the first to go when the waiting messages are full, and your own pings
  are no longer kept as chat.
- Drive pings are only the ping. The MeshSonar lines that some pings carried are gone, and so is their setting.
- A power cut in the middle of saving a message no longer loses the messages stored after it.
- About 40 KB more working memory. The radio had so little left that Wi-Fi stopped answering while it uploaded, so the
  phone could not connect and messages waited.
- Over Wi-Fi the app could not read the radio's channels, so channel chats stayed empty. Fixed.
- Drives follow the same rules as the phone app: a spot counts as mapped when a repeater heard a ping there in the last
  3 days, and the region's own rules (days, floods an hour, scope, checks only, listening only) apply on the radio too.
- Installing from the website can keep a MeshCore radio's identity, contacts, channels and radio settings. Going back to
  MeshCore without erasing keeps them too.
- A direct message still being tried when the radio restarts keeps its remaining tries.
- Packets logged in another region are handed to the phone and filed in the region they were heard in. This needs the
  matching app version; older apps work as before.
- The built-in place list has 281 Canadian cities and towns.
- Coverage squares on the map use the same signal colors and names as the site and the app. Heard squares were orange.
- The battery percent follows the same curve as the app, between your own empty and full points.
- "Confirm delivery twice" is now Direct message acks, 1 or 2, as in the app. Hints name the page a setting is really on.
- Time zones: Atlantic, Newfoundland and Saskatchewan.
- Install page: Erase and install asks for your map area first, with "No offline map" as a choice.
- Install page: MeshSonar's graphite and orange, and the reminder to save a backup first when you come from other MeshCore
  firmware.
- Built on MeshCore companion v1.19.0, unchanged.

## 2.3.2 (2026-12-13): no more restarts every minute
2.3.1 was a test build that went only to one radio over USB; 2.3.2 is the release. Fixes found by stress testing on top
of the 2.3.1 notes below:
- Turning Wi-Fi off while a connection was in its secure handshake could crash the radio (a socket freed a buffer the
  Wi-Fi driver had already released). Wi-Fi now disconnects at once and switches the driver off 30 s later.
- The uplink and broker connections' task stack is 6 KB (was 4.5 KB): the secure handshake overflowed it when internal
  RAM was short.
- The main loop's stack is 10 KB (was 8 KB): only 656 bytes were left after one boot.

## 2.3.1 (2026-12-13, test build): no more restarts every minute
- Fixed: the radio froze and restarted by itself every minute or so ("task watchdog" in Device info) when its MeshSonar
  uplink could not connect while a download wanted memory (drive upload, coverage map, region stats, update check).
  The main loop waited for the uplink connection to close, which takes up to 22 s while it is still connecting, and the
  20 s loop watchdog restarted the radio. The radio's own crash dump showed it (loopTask in esp_mqtt_client_stop, from
  the drive uploader asking for memory). The same freeze is why some radios went back from 2.3.0 to 2.1.2 after the
  update: they restarted before the update was confirmed after 1 minute.
- The MeshSonar uplink and the extra brokers are now opened, fed and closed by a small background worker, never on the
  main loop, so a slow or dead connection can no longer freeze the screen, the mesh or Bluetooth. A download that needs
  the uplink's memory waits until the connection has closed and then starts by itself.
- Console: `stall` prints where the main loop was stuck before the last restart (if it ever stops for 12 s) and how
  much stack each task has left.
- Tested on a Heltec V4 for 7 minutes of Wi-Fi off and on every 25 s, update checks, map list downloads, map and home
  pages and broker switching: no restart and no freeze over 4 s (2.1.2 restarted within a minute on the same radio).

## 2.3.0 (2026-12-12): messages like the MeshCore app, repeater check-up, distances in miles or km
- Repeater check-up: a repeater's or room's contact page now opens with MeshSonar's check-up, the same one meshsonar.com
  and the MeshSonar app show: Healthy, Needs a look, Down or Not heard yet, one plain line on why, and what to do about the
  worst problem (read over Wi-Fi from `GET /v1/nodes/<key>/checkup`, for the radio's MeshSonar region).
- Drive uploads: a Smart pinging discover that a repeater answered now uploads as heard (that repeater as a one-hop
  echo, outcome "echo"), the same as the radio's own map, the MeshSonar app 1.0.12 and MeshMapper. Up to 2.2.1 it
  uploaded as "no reply", so meshsonar.com counted it as not heard; the server now repairs those uploads too.
- Settings > Display > **Distances**: Automatic, Miles and feet, or Kilometres and metres, the same three choices as the
  Display menu on meshsonar.com. Automatic uses kilometres when the radio's MeshSonar region is in Canada, else miles.
  Every distance follows it: nodes, the map's scale bar, drive figures and speed (mph or km/h), "move 120 ft more",
  map downloads and the RF tools. Up to 2.2.1 the radio showed only US units.
- One name per setting on site, app and radio: **Confirm delivery twice** (was Extra ACKs for DMs), **Share position
  in announces** (was Position in my announcements), **Who can request my telemetry**.
- Settings > Clock and battery said "24 h" on its tile even with the 12-hour clock; it now says what is set.

Messages, like the MeshCore app:
Built on MeshCore companion v1.19.0 (unmodified). Same flash layout; the saved messages file keeps its format.

- Auto-retry now works like the MeshCore app (v1.51): up to 4 tries by the known route, then the route is reset and
  up to 4 more by flood. The wait before each try is the firmware's estimate plus 20 % plus a random 0 to 1 s, so two
  radios don't retry in step. A text over 158 bytes gets 4 tries (MeshCore needs one extra byte from the 5th try on).
- While it retries, the message says "try 2 of 8 · direct" (or "by flood"); Details shows the tries.
- Send again is a new send (new time, attempt 0), as in the MeshCore app, not try number 9.
- Drafts per chat: leave a chat with half a message typed and it is still there when you come back (12 chats).
- The keyboard shows how many bytes are left near the end (red at 10) and stops at the limit without cutting a
  character in half. A channel message's limit counts your name, as MeshCore does. A refused send keeps your text.
- Opening a chat goes to the newest message; new messages no longer pull you down while you read older ones.
- Channel history follows the channel, not the slot number: remove a channel and add another in its place, and the
  old channel's messages no longer show in the new one.
- A busy channel can no longer push your DMs out of the 300-message memory: chats keep up to 200 of the 300.
- Sender names up to 31 bytes show as the sender (before, names of 24 bytes or more stayed inside the text).

## 2.2.1 (2026-12-11): new map icons and names
Built on MeshCore companion v1.19.0 (unmodified). Updates over Wi-Fi from 2.0.0 and later (same flash layout).

The screen map now uses the same icons and names as meshsonar.com and the MeshSonar app (iOS, Android and CarPlay).
- Three icon sets: **Beacon** (the default; map pins whose tip is the exact spot and whose outline is the status),
  **Chart** (flight-chart hexagons with ticks when heard today) and **Pulse** (bold discs with a soft glow when heard today).
- The status reads the same everywhere: blue heard today, amber heard this week (dashed), grey older (faded). MeshSonar's
  own repeaters use their MeshSonar status (active, quiet, stale).
- Names show the hash (the first byte of the key, in orange Plex Mono) and the name, on a dark pill, with an outline,
  or in flight-chart capitals. Names never cover each other, the town names or the buttons.
- Map > options > Icons and names: icon set, icon size (S, M, L, XL), what names show, name style, name font
  (IBM Plex Sans, Plex Mono or the standard font), name colour (white, grey, warm or status) and name size. Picking a set
  also picks the name style and font that come with it, as on the website. Reset puts everything back.
- The map legend draws the symbols of the set you picked.
- Console: `maplook` shows the look; `maplook set=chart icon=l style=caps ...` changes it.
- Your own contacts that are also MeshSonar repeaters are drawn once, not twice.
## 2.2.0 (2026-12-11): caught up with the app
Built on MeshCore companion v1.19.0 (unmodified). Updates over Wi-Fi from 2.0.0, 2.1.x (same flash layout).

Driving, matching the MeshSonar app 1.0.11
- Smart pinging is now the app's hybrid mode, on by default: where MeshSonar's coverage map already shows the spot as
  covered (or this drive had two well-heard pings within 250 m), the radio checks nearby repeaters with one quiet
  zero-hop discover instead of flooding #wardriving. Only repeaters in direct range answer and nothing is repeated
  across the mesh. When no repeater answers, the spot is a gap after all and the full ping goes out at once. At most
  one check every 30 s (repeaters answer 4 per 2 minutes). Manual pings always flood. Before, the setting ("Skip
  covered spots", off by default) just left the ping out.
- MeshSonar notes in pings, on by default (Drive > Settings > MeshSonar notes): the first and last ping of a drive,
  and about one every 12 to 18 minutes, carry a short line with your area's map link (for example
  aus.meshsonar.com). The same 20 notes as the app; a due note waits for a ping a repeater heard; no note repeats in a
  drive; no city name unless the region's name is a plain place name. The ping still starts with MS:<tag>.
- Drive uploads work in every region. Since 2.0 the radio sent drives outside Columbus to /api/<region>/drive-upload,
  an address the server never had, so they never uploaded. Every upload now goes to the one MeshSonar API address,
  and the server files each ping under the region it was taken in.

Chats, matching the app
- Delete one message: hold a message, then Delete. A direct message still being sent stops trying first. Deleted
  messages stay deleted (a resend from the sender is not shown again).

Wording, matching the app and meshsonar.com
- "Announce" instead of "Advert" on every screen: Nodes (Announced recently, repeater admin Announce / Announce
  nearby), Tools (Announce your radio), the packet list, packet types and filter chips, Settings (Position when
  announcing, Announced position), contacts and link help. Console commands and protocol names keep "advert".

## 2.1.2 (2026-12-06): no more missed messages
Built on MeshCore companion v1.19.0 (unmodified). Updates over Wi-Fi from 2.0.0, 2.1.0 and 2.1.1 (same flash layout).

Messages between the radio and the phone apps (MeshSonar app, the stock MeshCore app and any other MeshCore app)
- The radio keeps every message it receives in an inbox saved to flash until an app has it. Before, MeshCore kept them in
  RAM only, so a restart, a flat battery or an update lost every message waiting for the phone.
- A message is deleted from the radio only when the app asks for the next one, which proves it got it. Before, it was
  deleted the moment it was handed out: a Bluetooth drop, a phone that suspended or closed the app, or a full send
  buffer lost it for good. A message that was on its way when the link dropped is sent again on the next connect.
- Works over Bluetooth and Wi-Fi, and across switching apps: whichever app connects next gets everything waiting.
- Holds 256 messages; when full, the oldest channel message makes room first, then the oldest direct message.
- Console: `inbox` shows what is waiting; `reboot` restarts after writing it.
- Wi-Fi app link (port 5000) sends its answers again: since 0.4 it read the app's commands but never wrote a reply
  (the socket's free-space check always said 0 on this framework).

Status message
- The MQTT status message carries `stats.temp_c`: the ESP32-S3 internal sensor in degC, one decimal (for example
  50.4). It reads the chip, so it runs well above the air temperature. The SX1262 has no temperature read that does not
  stop reception, so it is not sent. Older ingests ignore the field.
- Console `upstatus` prints the status message as the radio publishes it.

## 2.1.0 (2026-12-06): miles, region-aware, drive polish
Built on MeshCore companion v1.19.0 (unmodified). Tested on the Heltec V4; the V4-R8 build is the same code and not
yet tested on hardware. Updates over Wi-Fi from 2.0.0 (same flash layout).

Units and wording, matching the MeshSonar app and site
- Distances in feet and miles everywhere: map scale, contacts, map node card, drive figures, home zone, map pack list,
  RF tools (miles first, km in brackets). Altitude shows feet first.
- "Announce" instead of "Advert" on the Quick panel and Tools; the packet log is now "Rx log".
- 12-hour clock by default (24-hour stays in Settings); the idle clock and the Display summary follow it.
- No Columbus defaults: region prompts and hashtag examples are neutral; the region comes from GPS or the map pack.

Status and region
- Status bar shows a GPS icon (green with a fix) and a Wi-Fi icon when connected.
- The Quick panel title names the region the radio files under.
- Settings > MeshSonar shows how many packets are waiting, and when they wait for a GPS fix.
- Settings sections you open stay open after a restart.

Drive
- Start or stop a drive from the Quick panel (green Start, red Stop).
- Starting a drive opens the map, follows you and zooms to street level.
- The screen no longer sleeps during a drive.
- "no GPS fix" on the drive bar opens the GPS page when tapped.
- Collapsed drive bar is 40 px tall, easier to grab.

Look
- Platform colours: graphite page and panels, softer ink, and the shared status colours (ok green, amber, red).
  Orange stays the main colour: signal orange #ff7a00, from the shared tokens (v2).
- Status bar: the unread and drive marks move right of the clock, so "4:26 PM" no longer overlaps them.

Touch and layout
- Map markers have a larger touch area.
- Contacts filter pills and the drive GPS hint reach 44 px touch areas; one cut Settings summary fixed
  (uiaudit: 0 cut labels, 0 small targets on every screen in both orientations, map labels at the edge aside).
- Chats: the "Not replied" filter is hidden (it never had anything in it on the radio).

## 2.0.0 (2026-12-06): version 2, like the phone app
Built on MeshCore companion v1.19.0 (unmodified, MIT); MeshSonar firmware GPL-3.0. For the Heltec
V4 and V4-R8.

Install: one USB update from 0.3.1 or 0.4 (new flash layout). Identity, contacts, channels and settings are kept;
the map pack is written again. Radios on older versions are told to use the web flasher instead of updating over Wi-Fi.

Navigation and look
- Opens on Chats. Five tabs like the phone app: Chats, Contacts, Map, Tools, Settings (rail in landscape, bar in portrait).
- Quick panel from the status bar: advert nearby or by flood, brightness, sleep, Wi-Fi, Bluetooth, rotation lock.
- Back goes to where you came from. Home is now the idle screen when the display dims.
- Contacts: one compact list with People / Nodes, filters (All, Fav, Heard, Repeaters, Rooms) and sort.
- Tools: tiles or a list. Settings: one list with a collapsible section per area.
- New look: orange as the one main colour, green for map, drive and GPS; darker page and outlined cards; Montserrat
  text at 12/14/16/20 px and Lucide icons. Every tappable thing has a touch area of at least 44 px; no cut-off text
  (checked on every screen in both orientations).
- 12- or 24-hour clock (Settings > Clock and battery).
- Removed: Link budget, Channel scan, repeater Ping (Status does it), the Trace shortcut, the Home Mesh card and
  "Share position when moving".

Touch and speed
- Touch is read in its own task every 10 ms (as Meshtastic and wadamesh on the same panel), so a busy moment never
  loses a tap; one dropped report no longer ends a press; scrolling starts after 20 px; long press 500 ms.
- Repeated taps on one spot are no longer mistaken for a stuck screen protector.
- Lag: the battery read, unread count and status bar no longer stall the screen every second; sensor-log saves moved
  off the main loop (a 680 ms freeze every 5 minutes is gone).
- Map: 44 px orange zoom and locate buttons at the bottom right; locate turns follow on and off; offline zoom stops one
  step past the map pack (no blocky streets).

Wi-Fi
- A phone-style Wi-Fi screen: switch, connected network with Disconnect and Forget, saved and other networks, hidden
  networks, masked password with show/hide. A network is saved only after it connects.
- Fixed: Wi-Fi never came back after a drop (a join after a scan was cancelled at once); a refused password is asked
  for again instead of retried every 30 s.

Region and uplink
- The region follows where the radio is: the last GPS fix is kept for 24 hours, the map pack's area is used when there
  is no fix, and a region set by hand gives way to a GPS fix far outside it.
- Offline log on its own 1.5 MB flash area. Every record keeps the region it was heard in and is cleared only after
  MeshSonar (MQTT QoS 1, HTTPS batch) or the phone app confirms it; drives upload per region.
- The official MeshCore app no longer receives MeshSonar frames it did not ask for.

## 0.4.0 (2026-12-04): flagship rebuild for the Heltec V4
Licence: GPL-3.0 from this release (0.3.1 and earlier stay MIT). Built on MeshCore companion v1.19.0 (fixes a 1.18
channel-message crash). Research behind it: meshsonar-infra `docs/planning/research-2026-12-03-firmware/`.

Look and layout
- Redesigned screens (Andy approved the mockups 2026-12-04): landscape has a navigation rail on the left (Home, Chats,
  Nodes, Drive, Tools, Settings, More), portrait an icon bar (Home, Chats, Nodes, Drive, More). One colour per area:
  blue chats, purple people, amber radio and repeaters, green drive, teal MeshSonar and your own messages.
- Home: big clock and six live cards (Chats, Nodes, Mesh packets per hour, Radio, Drive, MeshSonar), each opens its screen.
- Chats: type badges, unread pills, your last message's delivery state; conversations show delivered / retrying 2 of 3 /
  heard by N / not delivered under each of your messages.
- Nodes: rows (portrait) or cards (landscape) with type, hops, distance and direction, signal bars and age; signal from
  every advert heard.
- Settings: the nine groups as tiles with their current values.
- Drive: Live (map with each ping coloured heard / weak / none, two-way, next ping), Stats (8 figures and SNR per ping),
  Repeaters (who carried you, trace / node / map), History (past drives, upload state, CSV / KML / GPX).
- SOS (Tools) and "Share position when moving" (Privacy), both off until set up.
- Map: town names (GeoNames) where the tiles have none: online tiles, outside the pack, enlarged tiles. A few per screen,
  no overlaps, all three themes. Map options > Town names.
- Privacy > Share position when moving (Off by default): a nearby advert after moving 500 m / 1 km / 5 km, at most every
  5 minutes, never inside the Drive home zone, only while your position is shared.
- Settings is a short menu: Display, Sounds and alerts, Radio, Messages, Phone and Wi-Fi, MeshSonar, Privacy, Clock and
  battery, Device. Radio settings (name, frequency, power) and MeshSonar sharing moved here from Tools.
- Tools holds field tools only: Nodes, Discover, Trace, Packets, Advert, GPS, Radio stats, Channel scan, Link budget.
- Themes: Dark, Amber night (no blue, for driving at night), High contrast (bright sun).
- Keyboard types the key under your finger when you lift it, and a touch between keys picks the nearest key.
- Hold to confirm (1 s) for anything that deletes or restarts; dialogs ignore taps for 0.3 s after opening.

Phone links
- Wi-Fi app link (TCP 5000) next to Bluetooth: the official MeshCore app and the MeshSonar app can be connected at once.
  A new Wi-Fi app is allowed on the screen first; keys, PIN and factory reset are refused over Wi-Fi.
- Replies go only to the app that asked (no more stray replies in your phone app when the radio sends something).
- Hand-off v2 for a future app: nothing is lost while the app is in the background.

Sharing and observer
- Packets are filed under your real MeshSonar region (picked from your GPS position or set by hand), never Columbus by
  default; packets heard elsewhere are held, not filed under the wrong region.
- Uploaded packets carry the community observer fields (hash, path, route, type, length): readable by any
  CoreScope-style analyzer. "Also share with" a community analyzer (LetsMesh, MeshMapper, CHIMesh and others).

Wardrive
- Drives keep running with a phone connected. Two-way check after each ping (how well a repeater hears you). Home
  zone (no pings or uploads near home). A ping needs a fresh GPS fix; a repeater in the same car is ignored.
  Skip covered spots (optional). Export drives as CSV (MeshMapper), GPX and KML from the radio's web page.

Messages and radio
- DM auto-retry: 3 tries on the stored route, then 2 floods, each try with the same message time and text so the receiver can drop repeats.
- Flood scope: default and per channel, with Find regions nearby. Radio settings are checked against the US band and
  must be kept within 60 s or they revert.

Tools
- Discover gives a two-way verdict per repeater. Channel scan (the mesh keeps running, settings restored), noise floor
  chart (last hour, 24 h; the history survives restarts and updates), visual trace bars, link budget with a realistic
  ground range.

Reliability
- Flash writes moved off the main loop (screen and mesh no longer freeze for up to 2 s while saving).
- MeshCore's own contact, channel and advert saves also go through the background writer (an 80-contact list stalled
  the mesh up to 1.26 s); restarts finish queued writes first.
- USB stays answering after a computer stops reading half way (Arduino USB driver flaw worked around).
- 20 s main-loop watchdog; Device info shows the last restart reason and what the radio was doing before a crash.
- Wi-Fi scans before joining (the network list is never empty by mistake). Backup and restore of settings, channels
  and contacts from the radio's web page (never the private key or passwords).

## 0.3.1 (2026-11-29)
- Keyboard: the bottom-right key is now a new line. Messages are sent only with Send at the top (the old send key sent
  half-typed messages by accident). A Wi-Fi password or name prompt stays one line.
- New message popup shows the whole message and stays up longer for long ones.
- Settings > MeshSonar region: one region for Home, the map and repeater names (automatic or a code you set), Refresh
  region data (repeater names and positions, coverage, Home figures), and a refresh by itself every 6 hours on Wi-Fi.
  Before, repeater names were updated only while the Map page was open.
- Settings rows with a long value no longer draw the value over the title.

## 0.3.0 (2026-11-29)
**Every phone must pair again once** (Bluetooth now uses NimBLE): forget the radio in the phone's Bluetooth settings, then pair with the radio's PIN.
- Offline maps for every US MeshSonar region (211 packs, docs/map-packs.md): `tools/regionpacks.py` builds them from the
  MeshSonar region list (whole region at zoom 8-10, street level around the centre), served from the server at
  `/firmware/maps/` with `index.json` / `index.txt` (meshsonar-infra `stack/fwmaps`). More > Updates > Offline map
  downloads the pack for the radio's MeshSonar region or position over Wi-Fi (header written last, SHA-256 checked;
  console `mapdl`). The web flasher has an area picker ("Use my location") that writes the chosen pack during Install or
  Update. Update no longer rewrites the map; Install still writes Columbus when no area is picked.
- Touch (V4-R8 Kit V2): read like Meshtastic (16-byte frames, no smoothing, fixed mapping, no calibration), sensitivity
  setting; V4 kit touch no longer stops answering (checksum only on the Kit V2 controller).
- Keyboard in portrait and landscape, emoji, quick messages from real channel use ({hops}, {snr}, {near}).
- Chats: "new" line, mentions, hold a message for Reply / Copy / Send again / Details; Details shows route, every hop
  with repeater names, SNR/RSSI/size, and for your channel posts every repeater that passed it on.
- Nodes, contact page and Discover: repeater login kept across restarts, status, telemetry, neighbours, trace, admin
  panel; Discover with signal both ways, ping and trace per row.
- Drive tab: the map with Start/Stop, drive trail, Coverage now, upload to MeshSonar with a driver key the radio
  requests itself. Map memory: 4-bit tiles drawn into one screen buffer (V4 no longer runs out of memory).
- Status bar: unread, new repeaters, drive, Bluetooth, battery. Info-dense Home, GPS, Packets, Device info.
- Packets: tap a packet for its analysis (route, hops with names, advert name/position, text of your channels).
- MeshSonar sharing: Hand off (default) keeps what the radio hears and hands it to the MeshSonar app over Bluetooth,
  or uploads in short Wi-Fi bursts every 15 minutes; Live keeps the always-on connection. Backlog up to 7 days.
- Bluetooth transfers through the MeshSonar app: map packs, firmware updates, radio log. The local web server runs only
  on request (app or Wi-Fi screen) and stops after 10 idle minutes.
- Settings: outgoing path hash size (1, 2 or 3 bytes), repeat packets (allowed bands), flood scope (region), add new
  contacts by type, Bluetooth PIN 000000 by default (a stored PIN is kept), clock kept without Wi-Fi and settable by
  hand, rotation by tap on radios without a motion sensor.
- Default TX power 22 dBm. Radio changes no longer switch "repeat" off. Wi-Fi retries a refused join. Updates: Check
  now only (no daily check). Region stats hourly and when Home opens. One Advert tile (nearby or whole mesh).
- Memory: Bluetooth on NimBLE, TLS buffers in PSRAM, live upload steps aside for other network jobs (V4: ~55 KB
  internal RAM free with Bluetooth, Wi-Fi and uploads, was ~12 KB).
- Removed: spectrum scan and signal probe, Lua apps and the app catalog, web console, Terminal page, all plug-in
  environment sensor drivers (GPS kept), Sensors and Advert flood tiles (Sensors are in Device info).

## 0.2.0 (2026-11-28)
- Home is a launcher grid with every tool; bottom bar Home | Chats | Map | Tools | More; tool icons that match each tool.
- "RF monitor" renamed Packets; the Lua app is Packet stats.
- Spectrum scan reads real levels (RSSI settle fix) and has an SDR-style waterfall relative to the noise floor.
- Room posts show their author; failed DMs say "Not delivered"; emoji no longer drawn as boxes; list rows stay one line.
- Memory: allocations of 128 B and up go to PSRAM, one background HTTPS job at a time, network tasks at idle priority.
- Web console, local app API with signed pairing, mDNS, MeshSonar id over Bluetooth (`v1.18.0-ms<version>`).
- Map (markers, pulses, MeshSonar overlays, online tiles), sounds and quiet hours, CardKB, large text, screensaver,
  spectrum scan and signal probe, home sensor chart and network stats, contact cards, repeater ping, updates with
  rollback and web flasher, Lua apps, V4-R8 + Kit V2 and Wi-Fi TCP builds, MeshSonar account link.
- Per-board update feed and image id; web installs include the Columbus OH base map.

## 0.1.0 (2026-11-27)
- First touch firmware on unmodified MeshCore companion v1.18.0: chats, channels, nodes, repeater admin, discovery,
  trace, offline map pack, Wi-Fi, MeshSonar uplink with offline log and backlog, settings, lock, terminal, GPS, sensors.
