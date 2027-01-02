#!/usr/bin/env python3
"""Add stats push to a MeshCore source tree (stock or a fork): copy the module into examples/simple_repeater
and make six small additions to MyMesh. Safe to run twice. Nothing changes in a build without -D WITH_STATS_PUSH.

    python3 apply.py <meshcore-dir>
"""
import pathlib
import shutil
import sys

HERE = pathlib.Path(__file__).resolve().parent
FILES = ["StatsPush.h", "StatsPush.cpp", "StatsPushCodec.h", "StatsPushCodec.cpp", "StatsPushMyMesh.cpp"]
MARK = "WITH_STATS_PUSH"


def block(body):
    return "#ifdef %s\n%s\n#endif\n" % (MARK, body)


def insert(text, anchor, addition, after):
    if text.count(anchor) != 1:
        sys.exit("apply.py: expected exactly one %r, found %d. This MeshCore version needs a look." % (anchor, text.count(anchor)))
    return text.replace(anchor, anchor + addition if after else addition + anchor)


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    target = pathlib.Path(sys.argv[1]) / "examples" / "simple_repeater"
    header, source = target / "MyMesh.h", target / "MyMesh.cpp"
    if not header.is_file() or not source.is_file():
        sys.exit("apply.py: %s is not a MeshCore source tree" % sys.argv[1])
    # every change is worked out before the first file is written, so a version that does not fit is left as it was
    writes = []
    h = header.read_text()
    if MARK not in h:
        h = insert(h, "#define PACKET_LOG_FILE", block('#include "StatsPush.h"') + "\n", after=False)
        # stock MeshCore has the brace on the class line, the observer fork on the next
        base = "class MyMesh : public mesh::Mesh, public CommonCLICallbacks"
        h = h.replace(base + " {\n", base + "\n{\n")
        h = insert(h, base + "\n", block("    , public StatsPushHost"), after=True)
        h = insert(h, "  FILESYSTEM* _fs;\n", block(
            "  StatsPush stats_push{*this, *this};\n"
            "  uint16_t spBattMv() override;\n"
            "  void spBasic(statspush::Basic& b) override;\n"
            "  void spLink(statspush::Link& l) override;\n"
            "  int spNeighbours(statspush::Neighbor* out, int max) override;\n"
            "  void spRadio(statspush::Radio& r) override;\n"
            "  void spRegions(char* out, int len) override;\n"
            "  int spSensors(uint8_t* out, int max) override;\n"
            "  bool spGps(bool& present, bool& fix, uint8_t& sats) override;\n"
            "  bool spMemory(uint16_t& heap_kb, uint16_t& fs_free_kb) override;\n"
            "  bool spWifi(int8_t& rssi, bool& connected) override;\n"
            "  void spFlood(mesh::Packet* pkt) override;"), after=True)
        writes.append((header, h))

    c = source.read_text()
    if MARK not in c:
        # start after the stored settings, identity and regions are loaded
        c = insert(c, "  region_map.load(_fs);\n", block("  stats_push.begin(_fs);"), after=True)
        c = insert(c, "  } else{\n    _cli.handleCommand(sender_timestamp, command, reply);  // common CLI commands\n",
                   block("  } else if (stats_push.handleCommand(command, reply)) {"), after=False)
        c = insert(c, "  mesh::Mesh::loop();\n", block("  stats_push.loop();"), after=True)
        writes.append((source, c))
    # observer forks have a web settings page: give it a panel for these settings
    web = pathlib.Path(sys.argv[1]) / "webui" / "index.html"
    if web.is_file():
        w = web.read_text()
        if MARK not in w:
            w = insert(w, "</body>", (HERE / "webui-panel.html").read_text(), after=False)
            writes.append((web, w))
            print("settings panel added to the web page")
    for name in FILES:
        shutil.copy(HERE / name, target / name)
    for path, text in writes:
        path.write_text(text)
    print("stats push added to %s" % target)


if __name__ == "__main__":
    main()
