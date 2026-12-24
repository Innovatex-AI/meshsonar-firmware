// Native tests: drive export rows (CSV / GPX / KML), the home zone rule and Smart pinging's cell lookup
// (src/drive/MSDriveExport.*).
#include <string.h>
#include "MSJsonRows.h"
#include "MSDriveRules.h"
#include <unity.h>
#include <string.h>
#include "MSDriveExport.h"

using namespace MSDriveExport;

static Ping P;
static char out[4096];

static void base_ping() {
  memset(&P, 0, sizeof(P));
  P.ts = 1764770709;   // 2025-12-03T14:05:09Z
  P.lat_e6 = 39961234; P.lon_e6 = -83000567;
  strcpy(P.hash, "0123456789abcdef");
}
static void add_echo(const char* rep, const char* name, int8_t snr4, int8_t rssi) {
  Echo& e = P.e[P.n++];
  strcpy(e.rep, rep); strcpy(e.name, name); e.snr4 = snr4; e.rssi = rssi; e.hops = 1;
}

void setUp() { base_ping(); }
void tearDown() {}

void test_iso_time() {
  char t[24]; isoTime(t, 1764770709);
  TEST_ASSERT_EQUAL_STRING("2025-12-03T14:05:09Z", t);
}

void test_csv_header() {
  TEST_ASSERT_TRUE(csvHeader(out, sizeof(out)) > 0);
  TEST_ASSERT_EQUAL_STRING("Time,Latitude,Longitude,Status,Repeater,Name,SNR,RSSI,RemoteSNR,Packet,Accuracy,RptLat,RptLon\r\n", out);
}

void test_csv_heard_nothing() {
  int n = csvRows(out, sizeof(out), P);
  TEST_ASSERT_EQUAL_STRING("2025-12-03T14:05:09Z,39.961234,-83.000567,0,,,,,,0123456789abcdef,,,\r\n", out);
  TEST_ASSERT_EQUAL((int)strlen(out), n);
}

void test_csv_echoes_and_two_way() {
  add_echo("a1", "Hill, top", -29, -97);          // -7.25 dB, name with a comma is quoted
  add_echo("b2c3", "", 10, RSSI_NONE);            // 2.50 dB, no RSSI
  P.e[0].rlat_e6 = 40000000; P.e[0].rlon_e6 = -83100000;
  P.has_nb = true; strcpy(P.nb_rep, "a1b2c3d4e5f60708"); strcpy(P.nb_name, "Say \"hi\""); P.nb_in4 = 6; P.nb_out4 = -2;
  csvRows(out, sizeof(out), P);
  TEST_ASSERT_EQUAL_STRING(
    "2025-12-03T14:05:09Z,39.961234,-83.000567,5,a1,\"Hill, top\",-7.25,-97,,0123456789abcdef,,40.000000,-83.100000\r\n"
    "2025-12-03T14:05:09Z,39.961234,-83.000567,5,b2c3,,2.50,,,0123456789abcdef,,,\r\n"
    "2025-12-03T14:05:09Z,39.961234,-83.000567,6,a1b2c3d4e5f60708,\"Say \"\"hi\"\"\",1.50,,-0.50,0123456789abcdef,,,\r\n", out);
}

void test_csv_every_row_has_13_columns() {
  add_echo("a1", "x,y", -5, -80);
  P.has_nb = true; strcpy(P.nb_rep, "00"); P.nb_in4 = 1; P.nb_out4 = 1;
  csvRows(out, sizeof(out), P);
  // count separators outside quotes per line
  int cols = 1; bool q = false;
  for (const char* c = out; *c; c++) {
    if (*c == '"') q = !q;
    else if (*c == ',' && !q) cols++;
    else if (*c == '\n') { TEST_ASSERT_EQUAL(13, cols); cols = 1; }
  }
}

void test_too_small_buffer() {
  add_echo("a1", "name", 0, -90);
  TEST_ASSERT_EQUAL(-1, csvRows(out, 20, P));
  TEST_ASSERT_EQUAL(-1, kmlPlacemark(out, 30, P));
  TEST_ASSERT_EQUAL(-1, gpxPoint(out, 10, P));
}

void test_negative_coordinates_and_small_values() {
  P.lat_e6 = -500; P.lon_e6 = 5;
  csvRows(out, sizeof(out), P);
  TEST_ASSERT_NOT_NULL(strstr(out, ",-0.000500,0.000005,0,"));
}

void test_gpx_point() {
  add_echo("a1", "", -29, -97); add_echo("b2", "", 22, -60);
  P.has_nb = true; strcpy(P.nb_rep, "a1b2c3d4e5f60708"); P.nb_in4 = 6; P.nb_out4 = -2;
  gpxPoint(out, sizeof(out), P);
  TEST_ASSERT_EQUAL_STRING("<trkpt lat=\"39.961234\" lon=\"-83.000567\"><time>2025-12-03T14:05:09Z</time><extensions><ms:heard>2</ms:heard>"
                           "<ms:snr>5.50</ms:snr><ms:repeaters>a1 b2</ms:repeaters>"
                           "<ms:twoway repeater=\"a1b2c3d4e5f60708\" in=\"1.50\" out=\"-0.50\"/></extensions></trkpt>\n", out);
}

void test_gpx_header_escapes_label() {
  DriveMeta m = {}; m.id = 0x1a2b3c4d; m.start = 1764770709; strcpy(m.label, "A&B <test>"); strcpy(m.node, "Car");
  gpxHeader(out, sizeof(out), m);
  TEST_ASSERT_NOT_NULL(strstr(out, "<name>A&amp;B &lt;test&gt;</name>"));
  TEST_ASSERT_NOT_NULL(strstr(out, "<trkseg>"));
  gpxFooter(out, sizeof(out));
  TEST_ASSERT_EQUAL_STRING("</trkseg></trk>\n</gpx>\n", out);
}

void test_kml_bands() {
  kmlPlacemark(out, sizeof(out), P);
  TEST_ASSERT_NOT_NULL(strstr(out, "<styleUrl>#none</styleUrl>"));
  TEST_ASSERT_NOT_NULL(strstr(out, "Heard nothing"));
  TEST_ASSERT_NOT_NULL(strstr(out, "<coordinates>-83.000567,39.961234</coordinates>"));
  add_echo("a1", "", -21, -90);   // -5.25 dB: red
  TEST_ASSERT_EQUAL(B_RED, band(P));
  P.e[0].snr4 = -20;              // -5 dB: yellow
  TEST_ASSERT_EQUAL(B_YELLOW, band(P));
  add_echo("b2", "R<2>", 20, -90); // +5 dB best: green
  TEST_ASSERT_EQUAL(B_GREEN, band(P));
  kmlPlacemark(out, sizeof(out), P);
  TEST_ASSERT_NOT_NULL(strstr(out, "<styleUrl>#green</styleUrl>"));
  TEST_ASSERT_NOT_NULL(strstr(out, "Heard by 2, best SNR 5.00 dB: a1 (-5.00), R&lt;2&gt; (5.00)"));
  DriveMeta m = {}; m.start = 1764770709;
  kmlHeader(out, sizeof(out), m);
  TEST_ASSERT_NOT_NULL(strstr(out, "<name>Drive 2025-12-03T14:05:09Z</name>"));
  TEST_ASSERT_NOT_NULL(strstr(out, "<Style id=\"green\">"));
}

void test_file_name() {
  DriveMeta m = {}; m.id = 0x1a2b3c4d; m.start = 1764770709;
  char f[64]; fileName(f, sizeof(f), m, "kml");
  TEST_ASSERT_EQUAL_STRING("drive-20251203-1405-1a2b3c4d.kml", f);
}

void test_home_zone() {
  // home at 39.96, -83.00, radius 200 m; 0.001 deg latitude is ~111 m
  TEST_ASSERT_TRUE(inHomeZone(200, 39960000, -83000000, 39961000, -83000000));
  TEST_ASSERT_FALSE(inHomeZone(200, 39960000, -83000000, 39962000, -83000000));   // ~222 m
  TEST_ASSERT_FALSE(inHomeZone(0, 39960000, -83000000, 39960000, -83000000));     // off
  TEST_ASSERT_FALSE(inHomeZone(200, 0, 0, 0, 0));                                 // never set
}

void test_cell_lookup_and_covered() {
  CovCell c[3] = {
    { 39.960f, -83.000f, 10, 80, 0 },
    { 39.970f, -83.000f, 10, 20, 0 },
    { 40.500f, -83.000f, 4, 100, 0 },
  };
  TEST_ASSERT_EQUAL(0, cellAt(c, 3, 8, 39.9612, -83.0005));   // ~140 m from cell 0
  TEST_ASSERT_TRUE(cellCovered(c[0]));
  TEST_ASSERT_EQUAL(1, cellAt(c, 3, 8, 39.9690, -83.0000));
  TEST_ASSERT_FALSE(cellCovered(c[1]));
  TEST_ASSERT_EQUAL(-1, cellAt(c, 3, 8, 40.2, -83.0));         // far from every cell
  TEST_ASSERT_EQUAL(-1, cellAt(c, 0, 8, 39.96, -83.0));        // no overlay data: never inside
  TEST_ASSERT_EQUAL(-1, cellAt(c, 3, 9, 39.9630, -83.0000));   // res 9 cells are smaller (edge ~200 m): 333 m is outside
  CovCell day2 = { 0, 0, 200, 1, 0, 1000000000u };             // heard once in 200 pings, two days ago
  TEST_ASSERT_TRUE(cellRecent(day2, 1000000000u + 2 * 86400, 3));
  TEST_ASSERT_FALSE(cellRecent(day2, 1000000000u + 4 * 86400, 3));
  TEST_ASSERT_TRUE(cellRecent(day2, 1000000000u + 4 * 86400, 14));   // a region with a longer window
  day2.heard_pct = 0;
  TEST_ASSERT_FALSE(cellRecent(day2, 1000000000u + 3600, 3));        // pinged, nobody heard it: not mapped
  TEST_ASSERT_FALSE(cellRecent(c[0], 1000000000u, 3));                // no date: never recent
  CovCell none = { 0, 0, 0, 0, 0 };
  TEST_ASSERT_FALSE(cellCovered(none));
}

static MSDriveRules::Reader rd;
static void rd_field(const char* k, const char* v, bool str) { rd.field(k, v, str); }
static void rd_end() { rd.rowEnd(); }
static MSDriveRules::Rules rules_for(const char* slug, const char* json, size_t step) {
  JRows j; j.target = "regions"; j.nested = true; j.field = rd_field; j.row_end = rd_end;
  rd.begin(slug);
  for (size_t i = 0, n = strlen(json); i < n; i += step) j.feed(json + i, n - i < step ? n - i : step);
  return rd.found;
}

void test_region_rules() {
  const char* J = "{\"regions\":[{\"slug\":\"aah\",\"rules\":{\"floodBudgetPerHour\":60,\"floodScope\":null,\"freshnessDays\":7,\"forcedMode\":null,\"pathHashBytes\":null}},"
                  "{\"slug\":\"cmh\",\"rules\":{\"floodBudgetPerHour\":0,\"floodScope\":\"us-oh\",\"freshnessDays\":14,\"forcedMode\":\"discovery\",\"pathHashBytes\":2}},"
                  "{\"slug\":\"yyc\",\"rules\":{\"floodBudgetPerHour\":900,\"floodScope\":\"Bad Scope\",\"freshnessDays\":0,\"forcedMode\":\"listen\"}}],"
                  "\"defaults\":{\"floodBudgetPerHour\":1},\"asOf\":\"2026-12-23\"}";
  static const size_t STEPS[] = { 1, 7, 4096 };
  for (size_t step : STEPS) {
    MSDriveRules::Rules a = rules_for("aah", J, step);
    TEST_ASSERT_EQUAL(60000, a.floodGapMs()); TEST_ASSERT_EQUAL(7, a.fresh_days); TEST_ASSERT_FALSE(a.floodsOff()); TEST_ASSERT_EQUAL_STRING("", a.scope);
    MSDriveRules::Rules c = rules_for("cmh", J, step);
    TEST_ASSERT_TRUE(c.floodsOff()); TEST_ASSERT_EQUAL(MSDriveRules::DISCOVERY, c.forced); TEST_ASSERT_EQUAL_STRING("us-oh", c.scope); TEST_ASSERT_EQUAL(14, c.fresh_days);
    MSDriveRules::Rules y = rules_for("yyc", J, step);   // values out of range keep the defaults or the limit
    TEST_ASSERT_EQUAL(120, y.floods_per_hour); TEST_ASSERT_EQUAL_STRING("", y.scope); TEST_ASSERT_EQUAL(3, y.fresh_days); TEST_ASSERT_EQUAL(MSDriveRules::LISTEN, y.forced);
    MSDriveRules::Rules none = rules_for("zzz", J, step);   // a region the server does not list
    TEST_ASSERT_EQUAL(30000, none.floodGapMs()); TEST_ASSERT_EQUAL(3, none.fresh_days);
  }
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_iso_time);
  RUN_TEST(test_csv_header);
  RUN_TEST(test_csv_heard_nothing);
  RUN_TEST(test_csv_echoes_and_two_way);
  RUN_TEST(test_csv_every_row_has_13_columns);
  RUN_TEST(test_too_small_buffer);
  RUN_TEST(test_negative_coordinates_and_small_values);
  RUN_TEST(test_gpx_point);
  RUN_TEST(test_gpx_header_escapes_label);
  RUN_TEST(test_kml_bands);
  RUN_TEST(test_file_name);
  RUN_TEST(test_home_zone);
  RUN_TEST(test_cell_lookup_and_covered);
  RUN_TEST(test_region_rules);
  return UNITY_END();
}
