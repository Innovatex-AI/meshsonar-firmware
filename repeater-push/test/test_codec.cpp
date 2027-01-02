// Build and run: repeater-push/test/run.sh. Also prints the shared test examples the server's decoder is tested against.
#include "../StatsPushCodec.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

using namespace statspush;

static void hex(const uint8_t* b, int n) { for (int i = 0; i < n; i++) printf("%02x", b[i]); }

static void dump(const char* name, Kind kind, const Report& r, const uint8_t* key, uint32_t t, bool last) {
  printf("  \"%s\": [", name);
  for (int i = 0; i < r.parts(); i++) {
    uint8_t f[MAX_DATA];
    int n = frame(f, kind, r, i, key, t);
    assert(n + SIG_LEN <= MAX_DATA);
    printf("%s\"", i ? ", " : "");
    hex(f, n);
    printf("\"");
  }
  printf("]%s\n", last ? "" : ",");
}

int main() {
  uint8_t key[32];
  for (int i = 0; i < 32; i++) key[i] = (uint8_t)(0xA0 + i);

  Basic b = {};
  b.batt_mv = 4220; b.batt_min_mv = 3900; b.batt_max_mv = 4240; b.temp_c = -6;
  b.uptime_h = 301; b.restarts = 4; b.reset_reason = 1;
  b.fw_major = 1; b.fw_minor = 19; b.fw_patch = 0; b.fw_build = 3;
  b.noise_dbm = -108; b.tx_air_s = 70000; b.rx_air_s = 123456; b.recv = 16777216 + 5; b.sent = 9999;
  b.rx_errors = 12; b.queue = 2; b.board = "Heltec V4 OLED and a long tail";

  Report basic;
  assert(basic.addBasic(b));
  assert(basic.parts() == 1);
  assert(basic.part(0).size() == 2 + 29 + 20);

  Neighbor nb[50];
  for (int i = 0; i < 50; i++) {
    nb[i] = { { (uint8_t)i, 1, 2, 3 }, (int8_t)(40 - i), (uint8_t)i };
  }
  Report full;
  assert(full.addBasic(b));
  Link l = { -101, 22, 10, 20, 30, 40, 5, 6 };
  assert(full.addLink(l));
  Radio rd = { 910525, 625, 7, 5, 22, 1, 64, 64, 8, 1, 47, 1, 10 };
  assert(full.addRadio(rd));
  assert(full.addRegions("us-oh,us-oh-cmh,us"));
  uint8_t lpp[] = { 1, 116, 1, 0xA6, 1, 103, 0, 210 };
  assert(full.add(SEC_SENSORS, lpp, sizeof(lpp)));
  assert(full.addGps(true, false, 3));
  assert(full.addMemory(182, 900));
  assert(full.addWifi(-61, true));
  int sent = full.addNeighbors(nb, 50, 0);
  assert(sent > 0 && sent < 50);               // capped at three parts; the rest go next time
  assert(full.parts() == MAX_PARTS);
  assert(full.addNeighbors(nb, 50, 0) == 0);   // full

  // a section too big for what is left is refused whole
  Part p;
  uint8_t big[100] = {};
  assert(!p.add(SEC_REGIONS, big, MAX_BODY - 1));
  assert(p.add(SEC_REGIONS, big, MAX_BODY - 2) && p.room() == 0);

  // a full packet on the air: header, path length, channel hash, MAC, then type, length and data in 16-byte blocks
  int air = 2 + 1 + 2 + (3 + MAX_DATA + 15) / 16 * 16;
  assert(air + 8 <= 173);   // what a companion radio hands on, with 8 bytes of path

  Report alert;
  assert(alert.addAlert(ALERT_BATTERY_LOW, 3420));

  printf("{\n  \"pubkeyPrefix\": \""); hex(key, 6); printf("\",\n  \"time\": 1798830000,\n");
  printf("  \"neighborsSent\": %d,\n", sent);
  dump("basic", KIND_REPORT, basic, key, 1798830000u, false);
  dump("full", KIND_REPORT, full, key, 1798830000u, false);
  dump("alert", KIND_ALERT, alert, key, 1798830000u, true);
  printf("}\n");
  fprintf(stderr, "codec tests passed: %d neighbors in a full report\n", sent);
  return 0;
}
