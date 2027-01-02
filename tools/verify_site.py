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
def check(ok, what):
    global bad
    print(("OK  " if ok else "BAD ") + what)
    bad += 0 if ok else 1
for b in [x["slug"] for x in BOARDS]:
    d = base + b + "/"
    t = get(d, "text/html").text; get(base + b, "text/html")
    check("noindex" not in t and "test build" not in t.lower(), f"{b} is open to all")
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
# repeater files live on the server, not in the site: one of each kind is downloaded and compared
builds = json.loads((Path(__file__).resolve().parent.parent / "web/flasher/repeater/builds.json").read_text())
for kind in ("app", "dfu", "uf2"):
    env, x, f = next((e, x, f) for e, x in builds.items() for f in x["files"] if f["kind"] == kind)
    r = get(f"{base}maps/repeaters/{x['version']}/{env}/{f['name']}")
    check(len(r.content) == f["size"] and hashlib.sha256(r.content).hexdigest() == f["sha256"], f"repeater file {f['name']}")
with sync_playwright() as p:
    br = p.chromium.launch()
    def page(url, **kw):
        pg = br.new_page(**kw); errs = []
        pg.on("console", lambda m: errs.append(m.text) if m.type == "error" else None)
        pg.on("pageerror", lambda e: errs.append(str(e)))
        pg.goto(url, wait_until="networkidle")
        return pg, errs
    pg, errs = page(base, viewport={"width": 1100, "height": 900})
    links = pg.eval_on_selector_all("main a", "a => a.map(e => e.href)")
    want = [base + x["slug"] + "/" for x in BOARDS] + [base + "repeater/"]
    check(not errs and all(w in links for w in want), f"the first page links every radio and the repeaters; console errors: {errs}")
    pg.screenshot(path=sys.argv[2] if len(sys.argv) > 2 else "landing.png", full_page=True)
    for x in BOARDS:
        pg, errs = page(base + x["slug"] + "/")
        text = pg.inner_text("main")
        check(not errs and "MeshSonar " in text and "/guide/" in pg.content(), f"{x['slug']}: page runs; console errors: {errs}")
    br.close()
print("FAILURES:", bad); sys.exit(1 if bad else 0)
