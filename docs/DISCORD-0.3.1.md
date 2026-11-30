# MeshSonar firmware 0.3.1: Discord tour

Channel: `#announcements` on the MeshSonar Discord. A full tour of the firmware in four messages, sent in order, each
with the screenshots of what it describes (from `web/flasher/shots/`, plus `docs/montage-0.3.1.png` on the first).
Every message stays under 2000 characters. The shots are gathered into one folder first:

```
mkdir -p /tmp/ms-shots && cp web/flasher/shots/*.png docs/montage-0.3.1.png /tmp/ms-shots/
~/.venvs/inx/bin/python tools/post_discord.py --file docs/DISCORD-0.3.1.md --shots /tmp/ms-shots --dry-run
MESHSONAR_DISCORD_WEBHOOK_URL='<webhook URL>' ~/.venvs/inx/bin/python tools/post_discord.py --file docs/DISCORD-0.3.1.md --shots /tmp/ms-shots
```

<!-- message 1 -->
<!-- attach: montage-0.3.1.png, home.png, chats.png, compose.png -->
# MeshSonar firmware 0.3.1: the tour
**Your Heltec touch kit as a full MeshCore radio. Messages, nodes, offline maps and RF tools on the touch screen. No phone, no internet.**

It runs **unmodified MeshCore v1.18** (MIT) underneath: we built the screen, tools and uplink around it, so it talks to every MeshCore node exactly as normal, and the MeshCore and MeshSonar phone apps still pair over Bluetooth whenever you want.

Boards, both tested on hardware:
- **Heltec V4 + Expansion Kit (Touch)**
- **Heltec V4-R8 + Expansion Kit V2**

**Home**
Clock and nearest town, your newest unread message, nodes heard in the last hour, new repeaters, drive status and your region's numbers. A status bar shows unread, new repeaters, drive, Bluetooth and battery.

**Messaging, offline**
- DMs and channels from the screen, kept across power-off
- Join a #hashtag channel by name, add a private one with its key
- Filters: All, Unread, Not replied, Direct, Channels
- Delivery you can see: retries, path reset and flood, "Not delivered" with tap to resend. Your channel posts show **heard N repeats**
- Full QWERTY in portrait and landscape, emoji, and quick messages that fill in live hops, SNR and nearest town
- **Only Send at the top sends**: the bottom-right key is a new line, so a stray tap never sends a half-typed message
- Hold a message to Reply, Copy, Send again or see **Details**: the route, every hop with repeater names, SNR and RSSI
- Banners show the whole message. Mute a chat, mentions stand out

<!-- message 2 -->
<!-- attach: nodes.png, contact.png, discover.png, thread.png -->
**Nodes and repeater admin**
- Contacts, repeaters and rooms with filters, search and distance
- Each node: last heard, path, distance and bearing, with Message, Telemetry and On map one tap away
- Repeater admin: log in once (kept across restarts), then Status, Telemetry, Neighbours, Trace, Advert, Reboot and the repeater command line
- Repeater ping: the SNR/RSSI it heard you at, its battery, uptime and round trip
- Choose which new contacts are added automatically: everyone, companions, repeaters, or ask

**Discover**
Nearby repeaters, how well each hears you **and** how well you hear it, with Ping and Trace on every row.

<!-- message 3 -->
<!-- attach: map.png, drive.png, sonar.png -->
**Maps and Drive, offline**
- The street map lives in the radio's own flash. **Every US MeshSonar region** has one: pick your area on the install page and press **Write map**, or download it on the radio over Wi-Fi (More > Updates > Offline map)
- Pan, zoom, centre on me, node markers and packet pulses, plus MeshSonar coverage and repeater overlays kept for offline use
- **Drive** tab: the map with a Start button. It pings #wardriving, maps which repeaters answer, draws your trail and uploads the drive to MeshSonar over Wi-Fi. The radio gets its own driver key, nothing to type
- **Coverage now**: live SNR and RSSI of what the radio hears, with a 10-minute chart

**MeshSonar uplink**
- Logs every packet it hears with time and GPS, no network needed
- **Hand off** (default): keeps what it hears and hands it to the MeshSonar app over Bluetooth, or uploads it over Wi-Fi in short bursts. **Live** keeps an always-on connection
- Out of range? It keeps up to 7 days and uploads when you're back

<!-- message 4 -->
<!-- attach: packets.png, tools.png, region.png, settings.png -->
**RF tools**
- **Packets**: every packet heard with type, route, hops, SNR and RSSI. Tap one for its analysis: hops with names, advert name and position, text of your channels
- Trace a path, radio stats, airtime, advert here or flood, GPS page
- Repeat packets (act as a repeater), path hash size 1/2/3 bytes, flood scope. 22 dBm by default

**Settings > MeshSonar region**
One region for Home, the map and repeater names, automatic or a code you set. **Refresh region data** pulls repeater names and positions, coverage and the figures at once; it also refreshes by itself every 6 hours on Wi-Fi.

**Device**
Sounds with quiet hours, PIN lock screen, Large text, rotation (tap to turn on kits without a motion sensor), dim-clock screensaver, up to 5 Wi-Fi networks, touch sensitivity, Bluetooth PIN **000000** by default.

**Updates**
On the radio: More > Updates > Check now over Wi-Fi, with SHA-256 and board checks and automatic rollback. Or update from the browser.

**Install or update: <https://meshsonar.com/firmware/>**
Chrome or Edge on a computer, a USB-C **data** cable. **Update** keeps contacts and settings; **Install** erases the radio. Coming from 0.2.x, phones pair again once.

Bugs and ideas: #bug-reports and #feature-requests. Tell us what your radio hears!
