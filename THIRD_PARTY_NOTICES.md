# Third-party notices

## Map

| Item | Version | Licence | Where | Used for |
|---|---|---|---|---|
| OpenStreetMap data, via the MeshSonar basemap (Protomaps basemap layers) | archive `na-20261108` | ODbL 1.0 (data), attribution "© OpenStreetMap" shown on the map | https://www.openstreetmap.org/copyright, https://api.meshsonar.com/basemap/t/na-20261108.json | Offline pack tiles (tools/mappack.py) and online tiles rendered on the device (src/ui/MSMvt.cpp) |
| Mapbox Vector Tile specification | 2.1 | CC BY 3.0 (specification text; no code used) | https://github.com/mapbox/vector-tile-spec | Format of the basemap tiles; the decoder in src/ui/MSMvt.cpp is our own |
| miniz `tinfl` (in the ESP32-S3 ROM) | ROM | Public domain (Unlicense) for the miniz 1.x the ROM carries; later miniz versions are MIT | https://github.com/richgel999/miniz | Inflating gzip answers from the MeshSonar API (no code copied, ROM functions called) |
| ESP-IDF `esp_http_client` and certificate bundle | from arduino-esp32 2.0.17 (IDF 4.4) | Apache-2.0 | https://github.com/espressif/esp-idf | HTTPS requests for tiles and MeshSonar overlays |
| MeshSonar coverage and repeater data | live | MeshSonar's own data, public read API | https://meshsonar.com/docs/api | Coverage and repeater overlays |
