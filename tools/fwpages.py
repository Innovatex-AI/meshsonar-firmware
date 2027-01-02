"""The pages under /firmware/: the words of each radio's page and the code that puts them into the templates of web/flasher/.

    index.html            the jump-off page: every radio and the repeaters, nothing else
    radio.html            one radio: install, first start, pictures, features, memory card, later
    frame.html, area.html, steps-keep.html, steps-safe.html, back.html, card.html      parts of them
    repeater/             tools/repeaterpages.py

release.py calls landing() and radio(). A radio without an entry in PAGES stops the release. "safe" in BOARDS picks the
install that copies the whole radio first (safe/flash.js); the others use ESP Web Tools (install.js)."""
import html
import json
import struct
from pathlib import Path

WEB = Path(__file__).resolve().parent.parent / "web" / "flasher"
CARD_URL = "https://github.com/Innovatex-AI/meshsonar-firmware/releases/download/card-pack-2027-01-01/meshsonar-card-pack-2027-01-01.zip"
MAP_FOOT = 'Map data &copy; <a href="https://www.openstreetmap.org/copyright">OpenStreetMap</a> contributors (ODbL).'
BUILT = 'Built on <a href="https://github.com/meshcore-dev/MeshCore">MeshCore</a> 1.19.0 (MIT).'

PAIR = "<b>Pair your phone</b> over Bluetooth if you want to use one. The PIN is <code>000000</code> until you change it. If the phone knew this radio before, forget it in the phone's Bluetooth settings first."
FIRST = ["<b>Answer four questions.</b> A new radio asks for your country (MeshCore's preset), your name, path bytes, and basics like the time zone. After an update it asks nothing. <b>Settings &gt; My radio &gt; Set up</b> opens them again.", PAIR]
ANTENNA = "<b>Screw the antenna on</b> before the radio has power."

HELTEC_PICTURES = [["direct.png", "Every message shows if it arrived"], ["map.png", "Streets, repeaters and coverage, offline"], ["drive.png", "A drive maps who hears you, light or dark"], ["paths.png", "Every path a message took"],
                   ["chats.png", "People and channels"], ["contact.png", "Nickname, color and note for anyone"], ["contacts.png", "Everyone heard, with hops"], ["tools.png", "Find, ping and trace"]]
MESSAGES = ["Messages", "Direct messages, channels and rooms. Each shows if it was delivered, and everything stays when the power goes off."]
REPEATERS = ["Repeaters", "Log in for status, neighbors and every MeshCore command. Trace a path, or discover who is near."]
CONTACTS = ["Contacts", "Everyone heard, with nicknames, colors, favorites and notes. Add people straight from a channel."]
ANALYZE = ["Analyze", "Charts of what the radio hears, and every packet with its path and signal. Link test and noise floor are in Tools."]
LOCK = ["Pocket lock", "{how} The screen stays dark and nothing in your pocket presses it."]
SHARE = ["MeshSonar", "Shares what it hears with the live maps over Wi-Fi. Without Wi-Fi it keeps packets and sends them later."]
UPDATE = ["Updates", "Over Wi-Fi from the radio. If a new version does not start, the old one comes back by itself."]
TO_MESHCORE = ("Going back to MeshCore's own firmware", "<p>Install the companion firmware for your board from <a href=\"https://flasher.meshcore.io\">flasher.meshcore.io</a> without erasing. Your key, contacts, channels and radio settings stay.</p>")
OTA = ("Updating", "<p>On Wi-Fi: <b>Settings &gt; Device &gt; Updates &gt; Check now</b>. Or connect it here again and install: your data stays.</p>")
NOT_LISTED = ("The radio is not in the browser's list", "<p>{missing}</p>")

def lock(how: str) -> list:
    return [LOCK[0], LOCK[1].format(how=how)]


PAGES = {
    "heltec-v4-touch": {
        "card": "Heltec V4", "line": "Expansion Kit with touch screen", "short": "Heltec V4", "guide": "radio-heltec-v4",
        "h1": "MeshSonar for the Heltec V4", "title": "MeshSonar firmware for the Heltec V4 touch screen",
        "lead": "Messages, maps and radio tools on the touch screen, with or without a phone.",
        "facts": ["Heltec V4 in the Expansion Kit", "2 MB memory, not the R8", "MeshCore 1.19.0"],
        "connect": "Plug a USB-C data cable into the radio and your computer.",
        "missing": "Not in the list later on? Hold <b>BOOT</b> (also marked PRG or USER), tap <b>RST</b>, let go of BOOT. Still missing: try another cable, some only charge.",
        "start": "When it says \"Installation complete\", tap <b>RST</b> on the radio.",
        "first": [ANTENNA] + FIRST,
        "keys": ["Tap to open. Hold for more, like the menu of a message.", "Pull down from the top for adverts, brightness, Wi-Fi and Bluetooth.", "Tap <b>BOOT</b> to go back.", "Tap the padlock at the top to lock it for your pocket. Press <b>BOOT</b> twice to open."],
        "pictures": HELTEC_PICTURES,
        "features": [MESSAGES, ["Maps and drives", "Street map of your area without internet. Drive has its own tab and maps which repeaters hear you."], CONTACTS, REPEATERS, ANALYZE,
                     ["Writing", "Letters or T9, upright and sideways, with words suggested as you type. Works with a CardKB keyboard."], lock("Tap the padlock at the top."), SHARE, UPDATE],
    },
    "heltec-v4-r8-touch": {
        "card": "Heltec V4-R8", "line": "Expansion Kit V2 with touch screen", "short": "Heltec V4-R8", "guide": "radio-heltec-v4-r8",
        "h1": "MeshSonar for the Heltec V4-R8", "title": "MeshSonar firmware for the Heltec V4-R8 touch screen",
        "lead": "Messages, maps and radio tools on the 2.8 inch touch screen, with or without a phone.",
        "facts": ["Heltec V4-R8 in the Expansion Kit V2", "8 MB memory", "MeshCore 1.19.0"],
        "connect": "Plug a USB-C data cable into the radio and your computer.",
        "missing": "Not in the list later on? Hold <b>BOOT</b>, tap <b>RST</b>, let go of BOOT. Still missing: try another cable, some only charge.",
        "start": "When it says \"Installation complete\", tap <b>RST</b> on the radio.",
        "first": [ANTENNA, "<b>Turn the picture</b> if it stands wrong: pull down from the top and tap <b>Rotate</b>."] + FIRST,
        "keys": ["Tap to open. Hold for more, like the menu of a message.", "Pull down from the top for adverts, brightness, Wi-Fi and rotation.", "Tap <b>BOOT</b> to go back, hold it for Chats.", "Tap the padlock at the top to lock it for your pocket. Press <b>BOOT</b> twice to open."],
        "pictures": HELTEC_PICTURES,
        "features": [MESSAGES, ["Maps and drives", "Street map of your area without internet, and the kit's GPS. Drive has its own tab and maps which repeaters hear you."], CONTACTS, REPEATERS, ANALYZE,
                     ["Writing", "Letters or T9, upright and sideways, with words suggested as you type."], ["Sound", "The kit's buzzer for messages, with quiet hours. Mute any chat."], ["Memory card", "Keeps every map, your drives, messages, packets and backups."], lock("Tap the padlock at the top."), SHARE, UPDATE],
        "card_part": True,
    },
    "lilygo-tdeck": {
        "card": "T-Deck", "line": "LilyGo T&#8209;Deck and T&#8209;Deck&nbsp;Plus", "short": "T-Deck", "guide": "radio-t-deck",
        "h1": "MeshSonar for the T&#8209;Deck and T&#8209;Deck&nbsp;Plus", "title": "MeshSonar firmware for the LilyGo T-Deck and T-Deck Plus",
        "lead": "Messages, maps, drives and radio tools with the keyboard, the ball or a finger.",
        "facts": ["T-Deck and T-Deck Plus", "Not for the Pro, Max or V2", "MeshCore 1.19.0"],
        "moving": "<p class=\"say\" style=\"margin:0 0 14px\" data-since=\"2.5.0\"><b>Coming from MeshSonar 2.4.31 or older?</b> Install it here once. Your key, contacts and messages stay. Pick your map again. From then on it updates over Wi-Fi.</p>",
        "connect": "Slide the power switch on and plug in a USB-C data cable. Hold the ball down, press and let go of the reset button on the side, then let go of the ball. The screen stays dark. "
                   "Press Connect and choose <code>USB JTAG/serial debug unit</code>.",
        "first": [ANTENNA] + FIRST,
        "keys": ["Roll the ball to move, click to open, hold for more. Or use your finger.", "In a chat just start typing.", "Hold <b>Alt</b> for the shortcuts: <b>M</b> map, <b>C</b> chats, <b>D</b> drive.", "<b>Alt + L</b> locks it for your pocket."],
        "pictures": [["chats.png", "Channels and direct messages"], ["map.png", "The map fills the screen"], ["drive.png", "Map coverage without a phone"],
                     ["home.png", "New messages on the lock screen"], ["contacts.png", "Everyone heard, with hops"], ["tools.png", "Find, ping and trace"]],
        "features": [MESSAGES, ["Maps and drives", "Street map of your area without internet, no card needed. Drive to map which repeaters hear you, no phone needed."], CONTACTS,
                     REPEATERS, ANALYZE, ["Memory card", "Keeps maps, drives, messages, packets, backups and voice notes."], SHARE, UPDATE],
        "card_part": True,
    },
    "thinknode-m9": {
        "card": "ThinkNode M9", "line": "Elecrow, with a keyboard", "short": "ThinkNode M9", "guide": "radio-thinknode-m9",
        "h1": "MeshSonar for the ThinkNode M9", "title": "MeshSonar firmware for the Elecrow ThinkNode M9",
        "lead": "Messages, maps and radio tools, all from the keyboard.",
        "facts": ["Both hardware versions", "MeshCore 1.19.0"],
        "connect": "Slide the power switch on and plug in a USB-C data cable. Press Connect and choose <code>USB Serial</code> or <code>CH340</code>. The memory card can stay in.",
        "first": [ANTENNA] + FIRST,
        "keys": ["The arrows move the orange outline, <b>OK</b> opens, <b>Back</b> goes back.", "<b>@</b> shows more, like the menu of a message.", "The chat, home, map and position keys open what they show. Press chat again for the next unread, map again for Drive and Analyze.", "<b>Ctrl</b> lists the shortcuts, the next letter runs one.", "Hold <b>OK</b> to lock it for your pocket. Any key twice opens it.", "In a chat just start typing. <b>OK</b> sends."],
        "pictures": [["direct.png", "Every message shows if it arrived"], ["map.png", "Streets, repeaters and coverage, offline"], ["drive.png", "A drive maps who hears you"],
                     ["paths.png", "Every path a message took"], ["contacts.png", "Everyone heard, with hops"], ["contact.png", "Nickname, color and note for anyone"]],
        "features": [MESSAGES, ["Maps and drives", "Street map of your area without internet, and GPS. Drive has its own tab and maps which repeaters hear you."], CONTACTS, REPEATERS, ANALYZE,
                     ["Keys", "Each key with a picture opens what it shows. <b>Ctrl</b> and a letter jumps anywhere. Words suggested as you type."], ["Memory card", "Keeps every map, your drives, messages, packets and backups."], lock("Hold OK."), SHARE, UPDATE],
        "card_part": True,
    },
}


def fill(name: str, /, **words) -> str:
    out = (WEB / name).read_text()
    for k, v in words.items():
        out = out.replace("{{" + k + "}}", str(v))
    return out


def frame(path: str, title: str, description: str, body: str, scripts: str = "", foot: str = BUILT, here: str = "radios", version: str = "") -> str:
    base = "../" * path.count("/") or "./"
    out = fill("frame.html", title=title, description=html.escape(description), path=path, base=base, v=version, scripts=scripts, foot=foot,
               at_radios=' aria-current="page"' if here == "radios" else "", at_repeaters=' aria-current="page"' if here == "repeaters" else "", body=body)
    left = out.find("{{")
    if left >= 0:
        raise SystemExit(f"fwpages.py: {path or 'index'}: nothing for {out[left:left + 40]!r}")
    return out


def sizes(f: Path) -> str:
    d = f.read_bytes()[:30]
    if f.suffix == ".png":
        w, h = struct.unpack(">II", d[16:24])
    else:      # webp with transparency (VP8X)
        w, h = 1 + int.from_bytes(d[24:27], "little"), 1 + int.from_bytes(d[27:30], "little")
    return f'width="{w}" height="{h}"'


def screen(b: dict, name: str, alt: str) -> str:
    return f'<img class="screen" src="shots/{name}" {sizes(WEB / "shots" / b["slug"] / name)} loading="lazy" alt="{alt}">'


def drawn(b: dict, base: str, alt: str = "") -> str:      # tools/radio_pictures.js
    return f'<img src="{base}radios/{b["slug"]}.webp" {sizes(WEB / "radios" / (b["slug"] + ".webp"))} alt="{alt}">'


def art(name: str, base: str) -> str:
    return f'<img class="art" src="{base}radios/{name}.svg" width="150" height="120" alt="">'


def landing(boards: list[dict], repeaters: int, version: str) -> str:
    cards = []
    for b in boards:
        p = PAGES[b["slug"]]
        cards.append(f'<a class="radio" href="{b["slug"]}/"><span class="stand">{drawn(b, "")}</span><h2>{p["card"]}</h2>'
                     f'<p class="muted">{p["line"]}</p><span class="go"><b>Install</b><i data-slug="{b["slug"]}"></i></span></a>')
    script = """<script>
document.querySelectorAll('i[data-slug]').forEach(function (e) {
  fetch(e.dataset.slug + '/stable.json').then(function (r) { return r.json(); }).then(function (f) { e.textContent = f.version; }).catch(function () {});
});
</script>"""
    return frame("", "MeshCore firmware for Heltec V4, T-Deck, ThinkNode M9 and repeaters | MeshSonar",
                 "MeshSonar firmware for the Heltec V4, V4-R8, LilyGo T-Deck, ThinkNode M9 and MeshCore repeaters. Install from the browser over USB.",
                 fill("index.html", radios="\n".join(cards), repeaters=repeaters, repeater_art=art("repeater", ""), admin_art=art("repeater-admin", "")), script, version=version)


def radio(b: dict, version: str) -> str:
    p, safe = PAGES[b["slug"]], b.get("safe")
    area = fill("area.html")
    missing = b.get("missing") or p["missing"]
    details = [OTA] + ([(NOT_LISTED[0], NOT_LISTED[1].format(missing=html.escape(missing, quote=False)))] if safe else [TO_MESHCORE])
    later = (fill("back.html") if safe else "") + "".join(f"<details><summary>{t}</summary><div>{w}</div></details>\n" for t, w in details)
    card = fill("card.html", card_url=CARD_URL, card_facts="211 maps, 809 MB", card_file="cmh-20261108-slim.msmp") if p.get("card_part") else ""
    body = fill("radio.html", h1=p["h1"], lead=p["lead"], short=p["short"], guide=p["guide"], hero=drawn(b, "../", f"The {p['short']} with MeshSonar on its screen"), setup=screen(b, "setup.png", "First start: Where are you?"),
                facts="".join(f"<li>{f}</li>" for f in p["facts"]), moving=p.get("moving", ""),
                steps=fill("steps-safe.html" if safe else "steps-keep.html", connect=p["connect"], missing=missing, start=p.get("start", ""), area=area),
                first="".join(f"<li>{f}</li>" for f in p["first"]), keys_title="Getting around", keys="".join(f"<li>{k}</li>" for k in p["keys"]),
                pictures="".join(f'<figure>{screen(b, f, t)}<figcaption>{t}</figcaption></figure>' for f, t in p["pictures"]), tall="" if safe else " tall",
                features="".join(f"<div><h3>{t}</h3><p>{w}</p></div>" for t, w in p["features"]), card=card, later=later,
                log='<details><summary>Technical log</summary><div><pre id="log" class="mono"></pre></div></details>' if safe else "")
    ms = {"base": "../", "slug": b["slug"]}
    if safe:
        ms["board"] = {"slug": b["slug"], "short": p["short"], "usb": b["usb"], "names": b["names"], "missing": b["missing"], "start": b["start"]}
    js = lambda *names: "".join(f'<script src="../{n}?{version}"></script>\n' for n in names)
    scripts = f"<script>window.MS = {json.dumps(ms)};</script>\n".replace("</s", "</s") + js("release.js", "areas.js") + \
        ('<script type="module" src="../safe/flash.js?' + version + '"></script>\n' if safe else '<script type="module" src="../ewt/install-button.js"></script>\n' + js("install.js")) + \
        (js("card.js") if p.get("card_part") else "")
    usb = '<a href="https://github.com/espressif/esptool-js">esptool-js</a> 0.8.0' if safe else '<a href="https://github.com/esphome/esp-web-tools">ESP Web Tools</a> 10.4.0'
    return frame(b["slug"] + "/", p["title"] + " | MeshSonar", f"{p['lead']} Install from the browser over USB, with an offline map of your area.", body, scripts,
                 f"{BUILT} USB: {usb} (Apache-2.0). {MAP_FOOT}", version=version)
