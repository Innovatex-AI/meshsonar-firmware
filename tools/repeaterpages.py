#!/usr/bin/env python3
"""The repeater pages under /firmware/repeater/: the list of boards, and one page with an installer for each.

    repeaterpages.py catalog <folder> [<folder to upload>]

<folder> is the unzipped repeaters-<version>.zip of the "repeaters" workflow (all/<flavor>/<env>/build.json and files). Writes
web/flasher/repeater/builds.json, which release.py turns into the pages, and the folder that meshsonar-infra
scripts/deploy/repeaters-sync.sh puts on the server as /firmware/maps/repeaters/<version>/<env>/<file>.
Board names are in web/flasher/repeater/boards.txt: a board that builds but has no line there stops the run."""
import hashlib
import html
import json
import shutil
import sys
from pathlib import Path

import fwpages

HERE = fwpages.WEB / "repeater"
CHIPS = {"nrf52": "nRF52840", "rp2040": "RP2040", "stm32": "STM32WL"}


def lines() -> list[dict]:
    rows = [[x.strip() for x in l.split("|")] for l in (HERE / "boards.txt").read_text().splitlines() if l.strip() and not l.startswith("#")]
    return [dict(zip(("slug", "maker", "name", "repeater", "observer", "words"), r)) for r in rows]


def catalog(src: Path, up: Path | None) -> None:
    builds, known = {}, {e for l in lines() for e in (l["repeater"], l["observer"]) if e}
    for f in sorted(src.glob("*/*/build.json")):
        b = json.loads(f.read_text())
        if b["env"] not in known:
            raise SystemExit(f"{b['env']}: no line in boards.txt")
        for x in b["files"]:
            d = (f.parent / x["name"]).read_bytes()
            if len(d) != x["size"] or hashlib.sha256(d).hexdigest() != x["sha256"]:
                raise SystemExit(f"{x['name']}: differs from build.json")
            if x["kind"] == "partitions":      # the page asks the chip for the MD5 of this much of its flash
                b["table"] = {"size": len(d), "md5": hashlib.md5(d).hexdigest(), "blank": hashlib.md5(b"\xff" * len(d)).hexdigest()}
            if up:
                (up / b["version"] / b["env"]).mkdir(parents=True, exist_ok=True)
                shutil.copyfile(f.parent / x["name"], up / b["version"] / b["env"] / x["name"])
        if "partitions" in b:
            b["need"] = max(o + s for o, s in b.pop("partitions").values())
        builds[b["env"]] = {k: b[k] for k in ("flavor", "platform", "version", "chip", "need", "table", "files") if k in b}
    (HERE / "builds.json").write_text(json.dumps(builds, indent=1, sort_keys=True) + "\n")
    print(f"{len(builds)} builds, {sum(x['size'] for b in builds.values() for x in b['files']) // 1048576} MB; without a build: {', '.join(sorted(known - set(builds))) or 'none'}")


def boards() -> list[dict]:
    builds, out = json.loads((HERE / "builds.json").read_text()), []
    for l in lines():
        # full address: a region host (cmh.meshsonar.com) has no file server, and crawlers that followed a relative link there hung the site (Jan 2 2027)
        l["builds"] = {f: {**builds[l[f]], "dir": f"https://meshsonar.com/firmware/maps/repeaters/{builds[l[f]]['version']}/{l[f]}/"} for f in ("repeater", "observer") if l[f] in builds}
        if l["builds"]:
            out.append(l)
    return out


def one(b: dict, stamp: str) -> str:
    first = next(iter(b["builds"].values()))
    plat, name = first["platform"], html.escape(f"{b['maker']} {b['name']}" if b["maker"] not in ("Do it yourself", "More makers") else b["name"])
    choice = ""
    if len(b["builds"]) == 2:
        choice = ('<li class="step"><h3>Choose the firmware</h3><p class="muted" style="margin:0">Not sure? Take Repeater.</p><fieldset class="choice" aria-label="Firmware">'
                  '<label><input type="radio" name="kind" value="repeater" checked><span><b>Repeater</b><span>For a repeater on its own, on a roof or a hill.</span></span></label>'
                  '<label><input type="radio" name="kind" value="observer"><span><b>Repeater and observer</b><span>Also sends what it hears to MeshSonar. Needs Wi-Fi and steady power.</span></span></label></fieldset></li>')
    elif "observer" in b["builds"]:
        choice = '<li class="step"><h3>Have Wi-Fi ready</h3><p>For this board there is one firmware: repeater and observer. It repeats without Wi-Fi too. With Wi-Fi it also sends what it hears to MeshSonar.</p></li>'
    url = lambda x, v: v["dir"] + x["name"]
    main = next((x for x in first["files"] if x["kind"] in ("uf2", "hex", "bin")), first["files"][0])
    more = ""
    if plat == "esp32":
        missing = "Hold the BOOT button (also marked PRG or USER), tap reset, let go of BOOT, and press the button again. If the board is not in the list, use another cable: some only charge."
        more = f"<details><summary>The board is not in the browser's list</summary><div><p>{missing}</p><p>Windows may need the driver of the board's USB chip: CP210x from Silicon Labs, or CH340 from WCH.</p></div></details>"
    elif plat == "nrf52":
        missing = "Press its reset button twice, quickly, and press the button again. If the board is not in the list, use another cable: some only charge."
        more = (f"<details><summary>Install without this page</summary><div><ol><li>Press the reset button twice, quickly. The board opens as a drive on your computer.</li>"
                f"<li>Copy <a href=\"{url(main, first)}\">{main['name']}</a> onto it.</li><li>The drive goes away by itself. That is how it should be.</li></ol></div></details>")
    else:
        missing = ""
    files = "".join("<p>" + ("<b>" + {"repeater": "Repeater", "observer": "Repeater and observer"}[f] + "</b><br>" if len(b["builds"]) == 2 else "")
                    + "<br>".join(f'<a href="{url(x, v)}">{x["name"]}</a>' + (f' at <code>{hex(x["offset"])}</code>' if "offset" in x else "") + f'<br><span class="hash mono">{x["sha256"]}</span>' for x in v["files"]) + "</p>"
                    for f, v in b["builds"].items())
    steps = fwpages.fill(f"repeater/steps-{plat}.html", choice=choice, main=url(main, first), ext="." + main["name"].rsplit(".", 1)[-1])
    body = fwpages.fill("repeater/board.html", name=name, version=first["version"], chip=first.get("chip") or CHIPS[plat], steps=steps, art=fwpages.art("repeater", "../../"), more=more, files=files,
                        fork=' and <a href="https://github.com/agessaman/MeshCore">its observer build</a>' if "observer" in b["builds"] else "")
    scripts = ""
    if plat in ("esp32", "nrf52"):
        ms = {"name": html.unescape(name), "platform": plat, "version": first["version"], "missing": missing, "builds": b["builds"]}
        scripts = f'<script>window.MS = {json.dumps(ms)};</script>\n<script type="module" src="../flash.js?{stamp}"></script>'
    usb = {"esp32": ' USB: <a href="https://github.com/espressif/esptool-js">esptool-js</a> 0.8.0 (Apache-2.0).', "nrf52": ' USB: <a href="https://github.com/meshcore-dev/flasher.meshcore.io">MeshCore flasher</a> (MIT).'}.get(plat, "")
    return fwpages.frame(f"repeater/{b['slug']}/", f"MeshCore repeater firmware for the {name} | MeshSonar", f"Install MeshCore repeater firmware with stats push on the {html.unescape(name)} from the browser over USB, then set it up.",
                         body, scripts, fwpages.BUILT + usb, here="repeaters", version=stamp)


def write(out: Path, stamp: str) -> int:
    """All repeater pages. Returns how many boards there are."""
    if out.exists():
        shutil.rmtree(out)
    shutil.copytree(HERE / "dfu", out / "dfu")
    shutil.copyfile(HERE / "flash.js", out / "flash.js")
    all_, makers = boards(), {}
    for b in all_:
        (out / b["slug"]).mkdir()
        (out / b["slug"] / "index.html").write_text(one(b, stamp))
        makers.setdefault(b["maker"], []).append(b)
    part = "\n".join(
        f'<details class="maker"><summary>{html.escape(m)}<small>{len(bs)}</small></summary><div class="boards">' + "".join(
            f'<a href="{b["slug"]}/" data-find="{html.escape(" ".join((m, b["name"], b["repeater"], b["observer"], b["words"])).lower())}"><span>{html.escape(b["name"])}</span>'
            + ("<small>Wi-Fi observer</small>" if "observer" in b["builds"] else "") + "</a>" for b in bs) + "</div></details>" for m, bs in makers.items())
    script = """<script>
(function () {
  var box = document.getElementById('find');
  var wide = matchMedia('(min-width:641px)').matches;
  function look() {
    var words = box.value.toLowerCase().replace(/[-_]/g, ' ').split(/\\s+/).filter(Boolean), any = false;
    document.querySelectorAll('.maker').forEach(function (m) {
      var some = false;
      m.querySelectorAll('a').forEach(function (a) { var t = a.dataset.find.replace(/[-_]/g, ' '), hit = words.every(function (w) { return t.includes(w) || t.replace(/ /g, '').includes(w); }); a.hidden = !hit; some = some || hit; });
      m.hidden = !some; m.open = wide || words.length > 0; any = any || some;
    });
    document.getElementById('none').hidden = any;
  }
  box.oninput = look; look();
})();
</script>"""
    (out / "index.html").write_text(fwpages.frame("repeater/", "MeshCore repeater firmware, installed from the browser | MeshSonar",
        f"MeshCore repeater firmware for {len(all_)} boards, with battery, noise and neighbors reported over LoRa. Install from the browser over USB.",
        fwpages.fill("repeater/index.html", count=len(all_), makers=part, art=fwpages.art("repeater", "../")), script, here="repeaters", version=stamp))
    return len(all_)


if __name__ == "__main__":
    if len(sys.argv) < 3 or sys.argv[1] != "catalog":
        raise SystemExit(__doc__)
    catalog(Path(sys.argv[2]), Path(sys.argv[3]) if len(sys.argv) > 3 else None)
