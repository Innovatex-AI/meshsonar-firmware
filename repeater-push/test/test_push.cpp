// StatsPush behaviour on a pretend repeater: schedule, parts, owner commands, alerts.
#include "../StatsPush.h"
#include <assert.h>
#include <string>

using namespace statspush;
unsigned long g_millis = 1000;
uint32_t g_clock = 1798830000u;

struct Host : StatsPushHost {
  mesh::Mesh* m;
  uint16_t mv = 4100;
  int neighbours = 40;
  uint16_t spBattMv() override { return mv; }
  void spBasic(Basic& b) override { b.temp_c = 20; b.noise_dbm = -110; b.board = "Test"; }
  void spLink(Link&) override {}
  int spNeighbours(Neighbor* out, int max) override {
    int n = neighbours < max ? neighbours : max;
    for (int i = 0; i < n; i++) out[i] = { { (uint8_t)i, 0, 0, 0 }, 0, 0 };
    return n;
  }
  void spRadio(Radio&) override {}
  void spRegions(char* o, int) override { strcpy(o, "us-oh"); }
  int spSensors(uint8_t*, int) override { return 0; }
  bool spGps(bool&, bool&, uint8_t&) override { return false; }
  bool spMemory(uint16_t&, uint16_t&) override { return false; }
  bool spWifi(int8_t&, bool&) override { return false; }
  void spFlood(mesh::Packet* p) override { m->sent.push_back({ millis(), 'f', p->plain }); }
};

static void run(StatsPush& s, unsigned long seconds) {
  for (unsigned long i = 0; i < seconds; i++) { g_millis += 1000; s.loop(); }
}
static std::string cmd(StatsPush& s, const char* c) {
  char reply[160] = "";
  bool ours = s.handleCommand(c, reply);
  return ours ? reply : "(not ours)";
}
static int kind(const mesh::Sent& s) { return s.plain[3] & 0x0F; }

int main() {
  mesh::Mesh m;
  Host h;
  h.m = &m;
  FakeFS fs;
  StatsPush s(m, h);
  s.begin(&fs);
  assert(cmd(s, "get push") == "on 360m slow 24h alerts on path zero: basic");
  assert(cmd(s, "ver") == "(not ours)");
  assert(cmd(s, "set radio 910") == "(not ours)");

  run(s, 180);   // restart notice after a minute, first report after two
  assert(m.sent.size() == 2);
  assert(kind(m.sent[0]) == KIND_ALERT && kind(m.sent[1]) == KIND_REPORT);
  assert(m.sent[1].how == 'z' && m.sent[1].plain[0] == 0x53 && m.sent[1].plain[1] == 0xFF);
  assert(m.sent[1].plain[2] == m.sent[1].plain.size() - 3);

  m.sent.clear();
  run(s, 6 * 3600);
  assert(m.sent.size() == 1);   // one every six hours, basic only

  assert(cmd(s, "set push.interval 1") == "Err - 180 minutes to 168 hours");
  assert(cmd(s, "set push.interval ") != "(not ours)");
  assert(cmd(s, "set push.fields basic,nothing") == "Err - unknown field");
  assert(cmd(s, "set push.fields all").find("neighbors") != std::string::npos);
  assert(cmd(s, "set push.path a1b2,c3d4").find("path path") != std::string::npos);
  assert(cmd(s, "set push.path a1,c3d4").find("Err") == 0);
  assert(cmd(s, "set push.path zz").find("Err") == 0);

  m.sent.clear();
  assert(cmd(s, "push now") == "OK - sending");
  assert(cmd(s, "push now") == "Err - once in 10 minutes");
  run(s, 200);
  assert(m.sent.size() == MAX_PARTS && m.sent[0].how == 'p');
  assert(m.sent[1].at - m.sent[0].at >= 20000 && m.sent[1].at - m.sent[0].at <= 41000);

  // settings survive a restart
  StatsPush again(m, h);
  again.begin(&fs);
  assert(cmd(again, "get push").find("path path: basic,link,neighbors") != std::string::npos);

  // flood: all parts of one report, then not again the same day
  assert(cmd(again, "set push.path flood").find("path flood") != std::string::npos);
  assert(cmd(again, "set push.alerts off").find("alerts off") != std::string::npos);
  m.sent.clear();
  run(again, 400);
  assert(m.sent.size() == MAX_PARTS);
  for (auto& x : m.sent) assert(x.how == 'f');
  m.sent.clear();
  run(again, 7 * 3600);
  assert(!m.sent.empty());
  for (auto& x : m.sent) assert(x.how == 'z');

  // low battery is told at once, at most three alerts an hour
  assert(cmd(again, "set push.alerts on").find("alerts on") != std::string::npos);
  m.sent.clear();
  for (int i = 0; i < 6; i++) { h.mv = 3400; run(again, 90); h.mv = 4000; run(again, 90); }
  int alerts = 0;
  for (auto& x : m.sent) alerts += kind(x) == KIND_ALERT;
  assert(alerts == 3);

  assert(cmd(again, "push off").find("off") == 0);
  m.sent.clear();
  run(again, 30 * 3600);
  assert(m.sent.empty());
  assert(cmd(again, "push now") == "Err - push is off");

  // nothing goes out before the clock is set
  g_clock = 1000;
  FakeFS fs2;
  StatsPush noclock(m, h);
  noclock.begin(&fs2);
  run(noclock, 3600);
  assert(m.sent.empty());
  puts("push tests passed");
  return 0;
}
