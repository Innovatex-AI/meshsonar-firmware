# Offline map packs for every US MeshSonar region

In every release since 2.0.0. The radio downloads a pack itself (Settings > Device > Updates > Offline map), or the install page writes it.

## What a pack is

One MSMP file (format 1, unchanged: `tools/mappack.py`, read by `src/ui/MSMapIndex.*` / `MSMapPack.*`): 256x256 tiles,
16-colour palette at 4 bits per pixel, raw deflate, sorted index. It lives in the radio's `maps` flash partition
(`partitions_meshsonar_16MB.csv`: offset 0x590000, size 0x580000 = 5.5 MB) and is the same file for the V4 and the V4-R8.
On the R8 + Expansion Kit V2 a pack can also be read from `/maps/map.msmp` on the microSD card when the partition is empty.

## Slim style (Dec 5 2026)

Andy picked "slim, whole region" for every region (comparison: https://claude.ai/artifact/9hHytDxmY99XcWVtjaRuNA). A
slim pack draws roads (highways from zoom 8, every street from 13), lakes and rivers and state/county lines; no text
(the radio draws town names itself; names baked into tiles were blown up 4x at offline zoom 15 on the V4), no land use, parks, buildings, rail, paths or neighbourhood names. It covers the whole region (box plus 15 km) at zoom
8-13 (`mappack.plan_region_whole`); a region too big for the 5.45 MB budget (maps partition 5.5 MB in the Dec 6 2026 V4 layout, 0x590000 +0x580000) gets zoom 8-12 whole and zoom 13 from the
centre out. There are no zoom 14 tiles: the radio enlarges zoom 13 for zoom 14 and 15 offline, and with Wi-Fi it still
draws online zoom 14 tiles. Columbus: 4.57 MB, against 6.41 MB for the full-style pack that had street level only
about 30 km round downtown. Same MSMP format 1, no firmware change. Its palette keeps the index meaning of `src/ui/MSMvt.cpp`, because the radio draws online
tiles with the open pack's palette: the indices slim does not draw (park, building, path, rail, built-up) are set to the
land colour, so online tiles look slim too. (`render_slim(..., labels=True)` can still bake town names, drawn from each
tile and its 8 neighbours so they are not cut at tile edges; packs are built without.)

Slim packs are named `<slug>-20261108-slim.msmp`. They need a new name because packs are cached for a year by name; the
old `<slug>-20261108.msmp` files stay on the server (the website's static Install manifests still point at
`cmh-20261108.msmp`).

    regionpacks.py build --out dist/maps-slim --jobs 6
    regionpacks.py trim --out dist/maps-slim --budget-mb 5.45     # cut built packs to a smaller budget, same result as a rebuild

## Every pack fits every radio (Jan 2027)

The T-Deck's `maps` partition is 4,980,736 bytes, smaller than the V4's. Andy: every pack has to fit it without a card. `tools/mapsqueeze.py IN OUT
--limit 4980736` stores a pack smaller: each tile is deflated again with libdeflate level 12 (about 13 percent less, the same pixels, checked by
unpacking both), and only if that is not enough the outermost tiles of zoom 13 are left out (20 to 40 of about 5,700). The 90 packs that were
over the limit are named `<slug>-20261108-slim2.msmp`. The date is the same on purpose: `MSMapCat::sameMap` sees the same map and a radio does not
fetch it again. A new pack must stay under this limit.

## Regions

The list is MeshSonar's own: `https://meshsonar.com/v1/regions` (the website's region directory, 559 regions), filtered
to `status: active` and names ending in `, US`. That gives **211 regions** (snapshot in `tools/maps/us-regions.json`,
refreshed with `tools/regionpacks.py regions`). Puerto Rico (`sju`, "Lajas, PR") is not listed as US by the site and is
left out, as the brief says USA only. Each region gives a slug (`cmh`), code (`CMH`), name, centre (`default_view`) and
bounding box. The firmware's `MSMapNet::setRegion` stores the same slug, so a radio's MeshSonar region names its pack.

The catalog with every pack's size, tiles and checksum is `https://meshsonar.com/firmware/maps/index.json`: 211 packs, about 770 MB
together, 0.2 to 4.75 MB each (median 4.1 MB). `regionpacks.py catalog` refuses a pack the radio could not read (largest tile
40 KB, index in PSRAM).

## Where packs are hosted

Next to the flasher files, on the site's `/firmware/` tree, shared by both boards:

    /firmware/maps/<slug>-20261108-slim.msmp  one pack per region (20261108 = the basemap build, na-20261108)
    /firmware/maps/index.json               catalog for the web flasher (name, code, centre, bbox, file, size, sha256, zooms)
    /firmware/maps/index.txt                the same for the radio, one line per region:
                                            slug|name|lat|lon|west|south|east|north|size|sha256|file
    /firmware/<board>/partitions.json       the maps partition's offset and size (for the flasher's area picker)

`tools/release.py --map-dir dist/maps` (the default when it exists) checks the packs against the catalog and uses the
default region's pack in the Install manifests; the upload to the server is `fwmaps-sync.sh` (below). The board's static Install manifest still
writes the Columbus pack (`--default-region cmh`, now from `../maps/` instead of a per-board copy); the static Update
manifest no longer writes any map, so Update keeps the map the radio has.

**Hosting (Andy, Nov 29 2026: "server").** The packs are not in the website repo: they live in `/mnt/msdata/fwmaps/` on
meshsonar-1 and a small Caddy container (meshsonar-infra `stack/fwmaps`) serves them at the same URL through a Cloudflare
tunnel path rule for `^/firmware/maps/`; the rest of `/firmware/` still comes from the website. Packs are cached for a
year (the name carries the basemap date), the index files for 5 minutes. Upload and outside check:
meshsonar-infra `scripts/deploy/fwmaps-sync.sh dist/maps` (packs first, index last). `release.py --site` no longer
copies `maps/` into the site; the Install manifests still point at `../maps/<default pack>`, which that route serves.
Setup steps (one `sudo` and one Cloudflare dashboard rule) are in the meshsonar-infra README, "Firmware map packs".

Build: `~/.venvs/inx/bin/python tools/regionpacks.py build --out dist/maps` (3 at a time, about 2-3 hours for all,
network bound on `api.meshsonar.com/basemap`; packs already in `--out` are kept, so it resumes). Only zoom 8-10 source
tiles are cached on disk (shared by neighbouring regions); zoom 11-14 tiles are fetched, drawn and dropped.

## How an owner gets theirs

Three ways were weighed:

| Way | What the owner does | Typing on the radio |
| --- | --- | --- |
| Area picker on the web flasher, written during Install / Update | picks the area in a list on the computer (or "Use my location") | none, but needs a computer and USB |
| Download on the radio over Wi-Fi (Settings > Device > Updates > Offline map) | opens Updates, taps Download, taps Download again to confirm | none: the area is suggested |
| Copy to the microSD card (R8 + Kit V2 only) | downloads the file on a computer, renames it to `/maps/map.msmp`, moves the card | none on the radio, but a file rename and a card swap |

**Pick: the download on the radio.** It is the only way with nothing to type, no computer and no cable: the radio
already knows its MeshSonar region (if the owner set one) or where it is (GPS fix or the position set in Settings), so it
suggests the right pack and Download is two taps. The only typing ever needed is the Wi-Fi password, which the owner has
already entered for updates and the online map. The flasher picker covers new radios (they are at a computer anyway),
and the microSD route stays for the R8 kit (the card label on the Updates page says how).

### On the radio (implemented)

Settings > Device > Updates, "Offline map" card (`src/ui/MSUIUpdate.cpp`, `src/net/MSMapDl.*`):

- shows the pack on the radio ("On the radio: Columbus (CMH) · 4.4 MB") or "No offline map";
- the first time the page is open on Wi-Fi it loads `index.txt` (about 30 KB) by itself;
- the big button is the suggested region: the radio's MeshSonar region if it has a pack, else the region whose box
  holds the radio's position (smallest box wins where regions overlap), else the nearest one; the line under it says why;
- "Other areas" lists all regions six at a time, nearest first when the position is known, A-Z otherwise; tap one to
  download it;
- the download streams into the `maps` partition with 64 KB erase-ahead (like the browser upload); the first 4 KB (the
  header) is held in PSRAM and written only after the SHA-256 from the list matched and the header parsed, so a broken
  download leaves no pack that looks valid ("No offline map until a download works");
- while it writes, `MSWeb::busy()` is true, so the map closes the pack (the existing check in `MSUIMap.cpp`), and
  `MSWeb::takePackChanged()` makes it open the new one when it ends. No change to `MSMapPack.*` / `MSUIMap.cpp`;
- if the radio has no MeshSonar region yet, it takes the downloaded region's slug (the coverage overlays follow);
- one HTTPS job at a time (`MSNetGate`), task stack in internal RAM, task watchdog handling as MSOta (`MSTlsWdt`);
- serial console: `mapdl`, `mapdl list`, `mapdl get <slug>`.

### On the web flasher (implemented)

`web/flasher/areas.js`: a map of the areas to click, a list with a search, and "Use my location" (nearest area within 300 km). The
choice is remembered in the browser. With an area picked, the install writes that area's pack at the maps offset from
`<board>/partitions.json`; "No map" leaves it out. An area larger than the radio's map space cannot be picked (on the T-Deck 90 of 211).

### Memory card

- **Everything in one file:** the card pack on GitHub (release `card-pack-<date>`, made by `tools/cardpack.py`), linked on the T-Deck page.
- **Some areas:** tick them on the page; the browser makes the zip (`card.js`) with an `index.txt` of those areas.
- T-Deck: unzip, copy the folder `meshsonar` to the top level of a FAT32 card. A map is then `/meshsonar/maps/<area>-20261108-slim.msmp`.
- V4-R8 and ThinkNode M9: one map, as `/maps/map.msmp`. Used only when the radio holds none.

## Tested on a V4 (2.4.13, December 26, 2026)

- Settings > Device > Updates > Offline map: the list of 211 areas loads, the radio's own area is suggested, a 4.4 MB pack
  downloads in about a minute and the map opens it.
- Wi-Fi switched off at 35 percent: the page says that the connection dropped and that there is no offline map, the map shows
  no pack, and a second download works.

## What still needs a radio test

- The same on the R8.
- Free internal RAM during the download with the MeshSonar uplink connected (one TLS session each, MSNetGate keeps the
  map download and tile/overlay fetches apart).
- Both web flasher installs with an area picked (blob manifest), with "No offline map", and with "Keep".
- A browser upload to `/maps` while a download runs is refused, and the other way round.
- Packs for regions far from Columbus look right (spot check a big one, e.g. Greater Montana `fca`, and a coastal one).

## Memory card pack (T-Deck)
`python3 tools/cardpack.py meshsonar-card-pack-<date>.zip` makes one zip with every map in `meshsonar/maps/`, `index.txt` (the exact area of
each map, read at the start without Wi-Fi) and a `READ ME FIRST.txt`. It goes in a GitHub release of its own, not marked as latest. Only the
T-Deck reads this folder. The V4-R8 and ThinkNode M9 read one map from the card, `/maps/map.msmp`, and only when the radio holds no map.
Cards must be FAT32; the radio cannot read exFAT.
