# First start
`src/ui/MSUISetup.cpp`, every radio. Order as in MeshCore's own app: country, name, path bytes, then basics. Each step is saved by Next.
- **When:** `DataStore::loadPrefs` found neither `/prefs.json` nor `/new_prefs` (`ms_no_prefs`). NVS `msui/fresh` keeps it open over a restart
  until the end or Skip. An update, a "keep my data" install and a radio that ran other MeshCore firmware have that file, so they are not asked.
- **Presets:** `src/ui/MSPresets.h`, MeshCore's list (`https://api.meshcore.nz/api/v1/config`), with the path bytes it names. Compare it with
  that address before a release. `test/test_band` checks every entry.
- **Console:** `setup`, `setup start | next | back | skip | pick <n> | bytes <1-3> | name <text>`.
