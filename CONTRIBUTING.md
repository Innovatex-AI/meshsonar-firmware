# Contributing

Thanks for helping. A few rules keep this firmware healthy:

1. **MeshCore stays unmodified.** `core/MeshCore` is the official repo pinned at a release tag. Talk to it through
   the companion command frames (`src/ui/MSCmd.*`), the `UITask` listener hooks, or public `the_mesh` methods.
   `scripts/check-core-pin.sh` fails if the core is changed.
2. **Licences:** this firmware is GPL-3.0. New code must be GPL-3.0 compatible: GPL-3.0, LGPL, MIT, BSD, Apache-2.0,
   zlib or similar. Code taken from another project keeps its notice and is credited in `THIRD_PARTY_NOTICES.md`
   (project, URL, licence, files). Never copy code from a project with no licence: ideas only.
3. **Memory is tight** on the V4 (about 10 to 20 KB internal RAM free with Wi-Fi, TLS and Bluetooth running).
   Put any buffer over 256 bytes in PSRAM, allocated on first use (not in a static initializer).
4. **Screens** must work in landscape 320x240 and portrait 240x320, with finger-sized targets and plain English.
5. **Before a pull request:** `pio run` (every env you touched), `pio test -e native`, and
   `scripts/check-licences.sh`. If you have the hardware, run `tools/smoketest.py <port> <outdir>`.

Bug reports: say which board and build (More > Device info), what you did, what happened, and a screenshot
(`tools/devconsole.py <port> shot out.png`) if the screen is involved.
