# MeshSonar firmware launch: Discord announcement

Channel: `#announcements` on the MeshSonar Discord. Three messages, sent in order. Each message's screenshots attach
to that message (files from `web/flasher/shots/`, the same ones the /firmware/ page shows). Each message must stay
under 2000 characters; `tools/post_discord.py --dry-run` checks the length and the files.

How to send (do not paste the webhook URL anywhere else):

```
~/.venvs/inx/bin/python tools/post_discord.py --dry-run          # prints all three messages, sizes and attachments
MESHSONAR_DISCORD_WEBHOOK_URL='<webhook URL>' ~/.venvs/inx/bin/python tools/post_discord.py
```

The parser reads only the blocks below: each starts with a `<!-- message N -->` line and an
`<!-- attach: a.png, b.png -->` line. Everything up to the next `<!-- message` line is the message text.

<!-- message 1 -->
<!-- attach: home.png, chats.png, map.png -->
# MeshSonar firmware is here
**Your Heltec V4 touch kit is now a full MeshCore radio. No phone, no internet: the whole mesh on the screen in your hand.**

MeshSonar firmware is an offline MeshCore companion *and* a MeshSonar observer in one. It runs **unmodified MeshCore v1.18.0** (MIT) underneath; we only built the touch screen, tools and uplink around it, so the mesh side behaves exactly like stock MeshCore. The phone app still pairs over Bluetooth whenever you want it.

**Home is a launcher**: every tool one tap away, with live status on each tile (unread, contacts, last packet, Wi-Fi, uplink)

**Messaging, offline**
- DMs and channels typed and sent from the touch screen, saved across power-off
- Join #hashtag channels by name or add private ones with a key
- Filters: All / Unread / Not replied / Direct / Channels
- Delivery you can see: retries, then path reset and flood; "Not delivered" with tap to resend; your channel posts show **heard N repeats**
- Full-width QWERTY with key popovers and quick replies, `@[name]` replies, per-chat mute, contact cards

**Nodes and repeater admin**
- Contacts, repeaters and rooms with filters, search and distance
- Log in, Status, Telemetry, Neighbours, Trace, repeater **Command line**, Reset path
- Repeater ping: the SNR/RSSI it heard you at, battery, uptime and round trip, right in the thread

**Maps, offline**
- The map lives in the radio's own flash. Web installs include a Columbus, OH base map
- Pan, zoom, node markers and packet pulses, plus MeshSonar coverage and repeater overlays cached for offline use
- On Wi-Fi: online vector tiles drawn on the radio

<!-- message 2 -->
<!-- attach: tools.png, packets.png, spectrum.png, sonar.png -->
**RF tools**
- **Packets**: every packet heard, with type, route, hops, SNR and RSSI
- **Spectrum**: sweep 902-928 MHz (or your own range) with peak hold and an **SDR-style waterfall**. Listen only, it never transmits
- **Signal probe**: zero-hop probes by hand or as you move, logged with GPS, kept inside your TX budget
- **Discover** nearby, **Trace** a path, radio stats, airtime, advert here or flood

**MeshSonar uplink, wardrive and offline backlog**
- Logs every packet it hears to flash with time and GPS. No network needed
- On Wi-Fi it shares live to meshsonar.com as an observer: a secure connection signed with the radio's own key
- **Wardrive** mode drops a GPS point every 15 s
- **Offline backlog**: what you hear out of range uploads when you're back online, up to 7 days later, and never shows as live traffic
- Home shows your region's numbers: repeaters and companions active today, packets in 24 h

**Lua apps**
- Lua 5.4 apps in a sandbox: they read the mesh and draw their own screen, and they can **never transmit**
- Built in: Airtime, Coverage, Packet stats, MeshSonar Region
- Get more from the MeshSonar catalog over Wi-Fi, or upload your own from a browser

<!-- message 3 -->
<!-- attach: app-airtime.png, nodes.png, settings.png -->
**Web console and app API**
- Open the radio in a browser on your Wi-Fi and approve it on the radio's screen
- Dashboard, Messages (read and send), a live **Screen** you can tap, Files, Settings, Map pack
- A local app API with pairing signed over Bluetooth, plus mDNS

**Updates**
- Install or update from the browser over USB, no tools to install
- On the radio: More > Updates > Check now over Wi-Fi, Stable or Beta, with SHA-256 and board checks
- Automatic rollback if a new build doesn't run

**Device**
- Sounds with quiet hours (plug-in buzzer module, or screen flash), PIN lock screen, CardKB keyboard, Large text, auto-rotate, dim-clock screensaver, up to 5 Wi-Fi networks

**Install: <https://meshsonar.com/firmware/>**
Chrome or Edge on a computer, a USB-C **data** cable, press **Install**. About a minute.
- **Heltec V4 + Expansion Kit (Touch)**: tested on hardware
- **Heltec V4-R8 + Expansion Kit V2**: new, **not yet tested on hardware**. Use Install the first time and tell us what works

**Install** erases the radio (new identity, contacts gone). **Update** keeps everything.

Bugs and ideas go in #bug-reports and #feature-requests. Tell us what your radio hears!
