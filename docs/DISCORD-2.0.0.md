# MeshSonar firmware 2.0.0: Discord announcement

Channel: `#announcements` on the MeshSonar Discord, after the app post. Two messages, each with screenshots from
`web/flasher/shots/`. Every message stays under 2000 characters.

```
~/.venvs/inx/bin/python tools/post_discord.py --file docs/DISCORD-2.0.0.md --shots web/flasher/shots --dry-run
MESHSONAR_DISCORD_WEBHOOK_URL='<webhook URL>' ~/.venvs/inx/bin/python tools/post_discord.py --file docs/DISCORD-2.0.0.md --shots web/flasher/shots
```

<!-- message 1 -->
<!-- attach: chats.png, contacts.png, map.png, quick.png -->
# MeshSonar firmware 2.0.0 is out
**Version 2 for the Heltec V4 touch kit: it now works like the phone app.**

- **Opens on Chats**, with five tabs like the app: Chats, Contacts, Map, Tools, Settings
- **Quick panel:** tap the status bar for adverts (nearby or flood), brightness, sleep, Wi-Fi, Bluetooth and rotation lock
- **Contacts** is one compact list: People and Nodes, favourites, filters and sort
- **Map:** big orange zoom and locate buttons, and locate follows you until you tap it again
- **New look:** orange and green on a dark background, bigger and clearer text, no cut-off labels, and every button easy to hit
- **Settings** is one list with a section per area, plus a 12- or 24-hour clock

Built on unmodified MeshCore v1.19.0. The MeshCore and MeshSonar phone apps still pair over Bluetooth whenever you want them.

<!-- message 2 -->
<!-- attach: wifi.png, tools.png, settings.png, home.png -->
**Under the hood**
- **Touch** is read every 10 ms on its own, so taps don't get lost when the radio is busy, and scrolling feels steadier
- **Wi-Fi** works like a phone's: saved and other networks, hidden networks, Disconnect and Forget. It also reconnects properly after a drop now
- **Region follows you:** it uses your last GPS fix, or your map pack's area, so the radio no longer gets stuck on the last city
- **Offline log:** everything the radio hears is kept with the region it was heard in, and only cleared once MeshSonar or your phone confirms it. A drive across two regions uploads each part to the right place
- **Smoother:** freezes of up to 0.7 s are gone

**How to get it:** open https://meshsonar.com/firmware/ in Chrome or Edge, plug the radio in by USB and press **Update**. Your identity, contacts, channels and settings are kept. 2.0.0 uses a new flash layout, so radios on 0.3.1 or 0.4 need this one USB update; after that, updates come over Wi-Fi again.

Heltec V4: tested. V4-R8: built from the same code, not yet tested. Tell us how it goes.
