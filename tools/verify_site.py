"""Verify /firmware/ on a site: every page, feed, manifest and bin (sha256), then the pages in headless Chromium.

    ~/.venvs/inx/bin/python -I tools/verify_site.py https://meshsonar.com [screenshot.png]
"""
import hashlib, json, sys, httpx
from pathlib import Path
from playwright.sync_api import sync_playwright
sys.path.insert(0, str(Path(__file__).resolve().parent))
from release import BOARDS
base = sys.argv[1].rstrip("/") + "/firmware/"
c = httpx.Client(timeout=60, follow_redirects=True)
bad = 0
def get(u, want_type=None):
    global bad
    r = c.get(u)
    ok = r.status_code == 200 and (want_type is None or want_type in r.headers.get("content-type", ""))
    print(("OK  " if ok else "BAD ") + f"{r.status_code} {r.headers.get('content-type','')[:24]:24} {len(r.content):8} {u}")
    bad += 0 if ok else 1
    return r
get(base, "text/html"); get(base + "ewt/install-button.js", "javascript")
TESTS = [b for b in BOARDS if b.get("test")]
def check(ok, what):
    global bad
    print(("OK  " if ok else "BAD ") + what)
    bad += 0 if ok else 1
for b in ["heltec-v4-touch", "heltec-v4-r8-touch"] + [t["slug"] for t in TESTS]:
    d = base + b + "/"
    t = get(d, "text/html").text
    if b in [x["slug"] for x in TESTS]:
        check("noindex" not in t and "Test build: testers wanted" in t and next(x["ran"] for x in TESTS if x["slug"] == b) in t, f"{b} is open to all and says it is a test build")
        get(base + "safe/flash.js", "javascript"); get(base + "esptool/esptool.js", "javascript")
    get(d, "text/html"); get(base + b, "text/html")
    for ch in ("stable", "beta"):
        f = get(d + ch + ".json", "json").json()
        for kind in ("update", "install"):
            m = get(d + f"{ch}-{kind}.json", "json").json()
            for p in m["builds"][0]["parts"]:
                r = get(d + p["path"])
                if p["path"].endswith(f"{f['version']}.bin"):
                    h = hashlib.sha256(r.content).hexdigest()
                    same = h == f["sha256"] and len(r.content) == f["size"]
                    print(("OK  " if same else "BAD ") + f"sha256 {h} == feed {f['sha256']}")
                    bad += 0 if same else 1
        sums = get(d + f["version"] + "/SHA256SUMS").text
        for line in sums.splitlines():
            h, n = line.split()
            hh = hashlib.sha256(c.get(d + f["version"] + "/" + n).content).hexdigest()
            print(("OK  " if hh == h else "BAD ") + f"SHA256SUMS {n}")
            bad += 0 if hh == h else 1
areas = [r["name"].lower() for r in c.get(base + "maps/index.json").json()["regions"]]
check(len(areas) == len(set(areas)), f"offline maps: {len(areas)} areas, each with its own name")
with sync_playwright() as p:
    br = p.chromium.launch()
    for url in (base, base + "heltec-v4-touch/", base + "heltec-v4-r8-touch/"):
        pg = br.new_page(); errs = []
        pg.on("console", lambda m: errs.append(m.text) if m.type == "error" else None)
        pg.on("pageerror", lambda e: errs.append(str(e)))
        pg.goto(url, wait_until="networkidle")
        pg.wait_for_function("customElements.get('esp-web-install-button') !== undefined")
        info = pg.evaluate("""() => ({
          defined: !!customElements.get('esp-web-install-button'),
          installs: [...document.querySelectorAll('esp-web-install-button')].map(e => e.getAttribute('manifest')),
          buttons: [...document.querySelectorAll('button.btn')].map(b => b.textContent.trim().split('\\n')[0]),
          versions: [...document.querySelectorAll('.card p.muted')].map(p => p.textContent).filter(t => t.includes('MeshSonar ')) })""")
        # "Erase and install" gets its manifest once an area is picked; before that it is a plain button
        n_install = sum(1 for t in info["buttons"] if t.startswith("Erase and install"))
        print(("OK  " if not errs and info["defined"] and n_install >= 1 else "BAD ") + url, json.dumps(info), "console errors:", errs)
        bad += 0 if (not errs and info["defined"] and n_install >= 1) else 1
    # boards nobody has tried yet: named on the landing page as test builds, never with an install button there
    pg = br.new_page(); pg.goto(base, wait_until="networkidle")
    names = pg.eval_on_selector_all("#testlist h3", "a => a.map(e => e.textContent)")
    links = pg.eval_on_selector_all("#testlist a", "a => a.map(e => e.href)")
    boards = pg.eval_on_selector_all("#boards .card", "a => a.map(e => e.id)")
    check(names == [t["name"] for t in TESTS] and links == [base + t["slug"] + "/" for t in TESTS], f"test builds on the landing page: {names}")
    check(not set(boards) & {t["slug"] for t in TESTS}, f"install buttons on the landing page only for {boards}")
    for b in [t["slug"] for t in TESTS]:
        pg = br.new_page(); errs = []
        pg.on("console", lambda m: errs.append(m.text) if m.type == "error" else None)
        pg.on("pageerror", lambda e: errs.append(str(e)))
        pg.goto(base + b + "/", wait_until="networkidle")
        pg.check("#own")
        ver = pg.inner_text("#ver")
        ready = pg.is_enabled("#go-connect") and not pg.is_enabled("#go-copy") and not pg.is_enabled("#go-install")
        check(not errs and ready and ver.startswith("MeshSonar "), f"{base}{b}/ {ver}; connect first: {ready}; console errors: {errs}")
    pg = br.new_page(viewport={"width": 1100, "height": 1800}); pg.goto(base, wait_until="networkidle"); pg.wait_for_timeout(500)
    pg.screenshot(path=sys.argv[2] if len(sys.argv) > 2 else "landing.png", full_page=True)
    br.close()
print("FAILURES:", bad); sys.exit(1 if bad else 0)
