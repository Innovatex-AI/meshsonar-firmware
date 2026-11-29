# Offline map packs for every US MeshSonar region

Status: built and wired up on branch `feat/region-map-packs` (off `feat/sections-round1`). Not yet tested on a radio.

## What a pack is

One MSMP file (format 1, unchanged: `tools/mappack.py`, read by `src/ui/MSMapIndex.*` / `MSMapPack.*`): 256x256 tiles,
16-colour palette at 4 bits per pixel, raw deflate, sorted index. It lives in the radio's `maps` flash partition
(`partitions_meshsonar_16MB.csv`: offset 0x610000, size 0x680000 = 6.5 MB) and is the same file for the V4 and the V4-R8.
On the R8 + Expansion Kit V2 a pack can also be read from `/maps/map.msmp` on the microSD card when the partition is empty.

## Regions

The list is MeshSonar's own: `https://meshsonar.com/v1/regions` (the website's region directory, 559 regions), filtered
to `status: active` and names ending in `, US`. That gives **211 regions** (snapshot in `tools/maps/us-regions.json`,
refreshed with `tools/regionpacks.py regions`). Puerto Rico (`sju`, "Lajas, PR") is not listed as US by the site and is
left out, as the brief says USA only. Each region gives a slug (`cmh`), code (`CMH`), name, centre (`default_view`) and
bounding box. The firmware's `MSMapNet::setRegion` stores the same slug, so a radio's MeshSonar region names its pack.

The per-region table (tiles, size, zooms) is in [map-packs-regions.md](map-packs-regions.md), generated from the
catalog by `tools/regionpacks.py report`.

## Zoom range and size

Every pack is built against the 6.45 MB budget (the 6.5 MB partition less room for the index), so it always fits.
Coverage is filled in this order until the budget is used (`mappack.plan_region`):

1. zoom 8-10 over the **whole region** (its bounding box plus 15 km), so the region and its towns are always on the map;
2. zoom 11, 12, 13, 14 outward from the region's centre with the radii the Columbus pack used (60, 40, 32, 40 km),
   kept inside the region;
3. zoom 11, 12, 13 out to the rest of the region.

Dense regions run out of budget in step 2 at zoom 14 (street level for about 25-50 km around the centre, like the
Columbus pack); small regions fit whole at zoom 14 and their pack is smaller than 6.5 MB. With Wi-Fi the radio still
draws online vector tiles from zoom 11 anywhere.

All 211 packs together are about 1.3 GB.

## Where packs are hosted

Next to the flasher files, on the site's `/firmware/` tree, shared by both boards:

    /firmware/maps/<slug>-20261108.msmp     one pack per region (20261108 = the basemap build, na-20261108)
    /firmware/maps/index.json               catalog for the web flasher (name, code, centre, bbox, file, size, sha256, zooms)
    /firmware/maps/index.txt                the same for the radio, one line per region:
                                            slug|name|lat|lon|west|south|east|north|size|sha256|file
    /firmware/<board>/partitions.json       the maps partition's offset and size (for the flasher's area picker)

`tools/release.py` publishes them: `--map-dir dist/maps` (the default when it exists) copies the packs and both catalog
files to `dist/firmware/maps/`, and `--site` copies only packs that changed. The board's static Install manifest still
writes the Columbus pack (`--default-region cmh`, now from `../maps/` instead of a per-board copy); the static Update
manifest no longer writes any map, so Update keeps the map the radio has.

**Hosting cost (decision for the site owner).** The site's `public/firmware/` is in the meshcore-insights git repo and
each deploy builds it into the app image, so 1.3 GB of packs there means 1.3 GB more in the repo, in every deploy
upload and in each kept image. The URL contract (`https://meshsonar.com/firmware/maps/...`, used by the radio and the
flasher) does not depend on where the files sit. Default taken here: publish them under `/firmware/maps/` as the brief
says (`release.py --site` copies them); the better home is a plain directory on the server served at the same path
(Caddy `handle /firmware/maps/*` + `file_server`, files synced with rsync, Cloudflare caching), which needs an infra
change and a deploy, so it is left to Andy. Until packs are published, More > Updates says it cannot load the list and
the flasher hides the area card.

Build: `~/.venvs/inx/bin/python tools/regionpacks.py build --out dist/maps` (3 at a time, about 2-3 hours for all,
network bound on `api.meshsonar.com/basemap`; packs already in `--out` are kept, so it resumes). Only zoom 8-10 source
tiles are cached on disk (shared by neighbouring regions); zoom 11-14 tiles are fetched, drawn and dropped.

## How an owner gets theirs

Three ways were weighed:

| Way | What the owner does | Typing on the radio |
| --- | --- | --- |
| Area picker on the web flasher, written during Install / Update | picks the area in a list on the computer (or "Use my location") | none, but needs a computer and USB |
| Download on the radio over Wi-Fi (More > Updates > Offline map) | opens Updates, taps Download, taps Download again to confirm | none: the area is suggested |
| Copy to the microSD card (R8 + Kit V2 only) | downloads the file on a computer, renames it to `/maps/map.msmp`, moves the card | none on the radio, but a file rename and a card swap |

**Pick: the download on the radio.** It is the only way with nothing to type, no computer and no cable: the radio
already knows its MeshSonar region (if the owner set one) or where it is (GPS fix or the position set in Settings), so it
suggests the right pack and Download is two taps. The only typing ever needed is the Wi-Fi password, which the owner has
already entered for updates and the online map. The flasher picker covers new radios (they are at a computer anyway),
and the microSD route stays for the R8 kit (the card label on the Updates page says how).

### On the radio (implemented)

More > Updates, "Offline map" card (`src/ui/MSUIUpdate.cpp`, `src/net/MSMapDl.*`):

- shows the pack on the radio ("On the radio: Columbus (CMH) · 6.4 MB") or "No offline map";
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

`web/flasher/index.html`: an "Offline map for your area" card with a list of all regions and "Use my location"
(browser geolocation, nearest region within 300 km; the list is then sorted by distance). The choice is remembered in
the browser. With an area picked, Install and Update get a manifest made in the page (blob: URL, absolute part URLs,
supported by ESP Web Tools 10.4) that writes that region's pack at the maps offset; "No offline map" leaves it out;
"Keep" uses the static manifests (Install writes Columbus, Update keeps the radio's map).

### microSD (R8 + Kit V2, existing)

Download `<slug>-20261108.msmp` from `/firmware/maps/` and copy it to the card as `/maps/map.msmp`. Used only when the
partition holds no pack (existing reader behaviour).

## What still needs a radio test

- More > Updates > Offline map on both boards: list loads, suggestion, download of a 6.4 MB pack, map reopens it, the
  Drive tab shows the new area; pull Wi-Fi mid-download and check the map shows no pack (not a broken one) and a second
  download works.
- Free internal RAM during the download with the MeshSonar uplink connected (one TLS session each, MSNetGate keeps the
  map download and tile/overlay fetches apart).
- Web flasher Install and Update with an area picked (blob manifest), with "No offline map", and with "Keep".
- A browser upload to `/maps` while a download runs is refused, and the other way round.
- Packs for regions far from Columbus look right (spot check a big one, e.g. Greater Montana `fca`, and a coastal one).
