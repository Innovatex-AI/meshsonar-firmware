// native test of the real MSLuaHost.cpp + MSJson.cpp sandbox with stubbed firmware APIs
#include "MSLuaHost.h"
#include "MSApps.h"
#include <assert.h>
#include <string>
namespace MSApps {
  static Info fake;
  const Info* find(const char* id) { memset(&fake, 0, sizeof fake); strlcpy(fake.id, id, 11); strlcpy(fake.name, id, 24); strlcpy(fake.version, "1", 12); return &fake; }
  // web stand-in: requests succeed and are answered from fixtures/ on the next round (a real request is asynchronous too)
  std::string g_url; bool g_pending = false, g_net_ok = false;
  namespace Net {
    bool start(const char* url, size_t, int, char* e, size_t n) {
      if (!g_net_ok) { snprintf(e, n, "no net in test"); return false; }
      if (g_pending) { snprintf(e, n, "Another web request is running"); return false; }
      g_url = url; g_pending = true; return true;
    }
    void cancel(int) { g_pending = false; }
  }
}
namespace MSUI {
  // stand-in for the ui library with the real argument rules, so wrong calls fail here as they would on the radio
  static const char* MOCK = R"(
    local W = {} W.__index = W
    local function str(v) assert(type(v) == "string" or type(v) == "number", "text expected, got " .. type(v)) end
    local COL = { text=1, muted=1, accent=1, warn=1, danger=1 }
    local function opts(o) if o == nil then return end assert(type(o) == "table")
      if o.color then assert(COL[o.color], "bad color " .. tostring(o.color)) end
      if o.width then assert(o.width == "full" or o.width == "half" or o.width == "third") end
      if o.size then assert(o.size == "small" or o.size == "normal" or o.size == "big" or o.size == "huge") end end
    function W:set(a, b, c)
      if self.kind == "bar" then assert(type(a) == "number") if b ~= nil then assert(type(b) == "number") end if c ~= nil then str(c) end
      elseif self.kind == "chart" then assert(type(a) == "table") for _, v in ipairs(a) do assert(type(v) == "number") end
      elseif self.kind == "list" then assert(type(a) == "table") for _, it in ipairs(a) do
          if type(it) == "table" then for _, k in ipairs({"title", "sub", "right", "tag"}) do if it[k] ~= nil then str(it[k]) end end opts({color = it.color}) else str(it) end end
        self.n = #a
      else str(a) end
      self.v = a return self end
    function W:color(c) assert(COL[c], "bad color " .. tostring(c)) return self end
    function W:visible() return self end
    function W:on_tap(f) assert(type(f) == "function") self.fn = f return self end
    local function w(kind, f) local o = setmetatable({kind = kind, fn = f, n = 0}, W) __w[#__w + 1] = o return o end
    __w = {}
    function __tapall() for _, o in ipairs(__w) do if o.fn then if o.kind == "list" then for i = 1, math.max(o.n, 1) do o.fn(i) end else o.fn() end end end end
    return { title=function(t) str(t) end, clear=function() __w = {} end,
      label=function(t, o) str(t) opts(o) return w("label") end,
      button=function(t, f, o) str(t) assert(type(f) == "function") opts(o) return w("button", f) end,
      bar=function(c, v, m, o) str(c) assert(v == nil or type(v) == "number") opts(o) return w("bar") end,
      chart=function(v, o) assert(type(v) == "table") opts(o) return w("chart") end,
      list=function(o) opts(o) return w("list", o and o.on_tap) end,
      prompt=function(t, i, f) str(t) str(i) f("CMH!") end, confirm=function(t, x, f) f(true) end,
      toast=function(t, ti) str(t) end, width=function() return 308 end, portrait=function() return false end })";
  void app_ui_open(lua_State* L) { if (luaL_loadstring(L, MOCK) || lua_pcall(L, 0, 1, 0)) lua_error(L); }
  void app_ui_reset() {} void app_ui_tick() {} void app_ui_state() {} void app_toast(const char*, const char*) {}
}
using namespace MSApps;
static int fails = 0;
static std::string run(const char* name, const char* src, size_t kb = 96) {
  char err[200] = "";
  bool ok = Host::start(name, src, strlen(src), kb * 1024, true, err, sizeof err);
  std::string r = ok && !Host::failed() ? "OK" : std::string("ERR ") + (err[0] ? err : Host::error());
  printf("%-14s used=%5u peak=%5u cap=%5u -> %s\n", name, (unsigned)Host::used(), (unsigned)Host::peak(), (unsigned)Host::cap(), r.c_str());
  return r;
}
static void expect(const char* name, const char* src, const char* want) {
  uint32_t t0 = millis();
  std::string r = run(name, src);
  if (r.find(want) == std::string::npos) { printf("   FAIL: wanted \"%s\"\n", want); fails++; }
  printf("   (%u ms)\n", (unsigned)(millis() - t0));
  Host::unload();
}
static std::string file(const char* p) { FILE* f = fopen(p, "rb"); std::string s; if (!f) return s; char b[4096]; size_t n; while ((n = fread(b, 1, sizeof b, f)) > 0) s.append(b, n); fclose(f); return s; }

uint8_t* g_stack_base = nullptr;
uint32_t g_ms_offset = 0;
int main(int argc, char** argv) {
  g_stack_base = (uint8_t*)__builtin_frame_address(0) - 24 * 1024;   // pretend this test has a 24 KB stack (computer frames are bigger than the radio's)
  expect("hello", "print('hi', 1+1) home.set('line') assert(app.id=='hello')", "OK");
  expect("noio", "assert(io==nil and os==nil and require==nil and package==nil and debug==nil and dofile==nil and loadfile==nil and string.dump==nil)", "OK");
  expect("bytecode", "local f, e = load('\\27Lua\\84\\0') assert(f == nil) assert(tostring(e):find('binary') or tostring(e):find('attempt to load'), e)", "OK");
  expect("loadtext", "local f = load('return 1+2') assert(f() == 3)", "OK");
  expect("syntax", "local x = = 1", "Line 1:");
  expect("runtime", "\n\nlocal t = nil\nprint(t.x)", "Line 4:");
  expect("loop", "while true do end", "ran too long");
  expect("pcallloop", "while true do pcall(function() while true do end end) end", "ran too long");
  expect("xpcallloop", "while true do xpcall(function() while true do end end, function(m) return m end) end", "ran too long");
  expect("wallclock", "while true do local s = ('x'):rep(8000):upper() end", "ran too long");   // few VM steps, much C time: the clock stops it
  expect("coloop", "local c = coroutine.create(function() while true do end end) while true do coroutine.resume(c) end", "ran too long");
  expect("memory", "local t = {} for i = 1, 1e7 do t[i] = ('x'):rep(100) .. i end", "all of its memory");
  expect("mempcall", "local ok = pcall(function() local t = {} for i = 1, 1e7 do t[i] = {i} end end) assert(not ok) print('survived')", "OK");
  expect("pattern", "local s = ('a'):rep(6000) print(s:find('.-.-.-b'))", "ran too long");   // catastrophic: stopped by the clock
  expect("patshort", "local y, mo, d, h, mi = ('2026-11-27T21:00:00.000Z'):match('^(%d+)-(%d+)-(%d+)T(%d+):(%d+)') assert(y == '2026' and mi == '00')", "OK");
  expect("patlong", "local s = ('key=value\\n'):rep(1500) local n = 0 for a, b in s:gmatch('(%w+)=(%w+)') do n = n + 1 end assert(n == 1500) assert(s:find('(.-)\\n') == 1) assert(select(2, s:gsub('value', 'v')) == 1500)", "OK");
  expect("bigjson", "local p = {} for i = 1, 150 do p[i] = '{\"n\":' .. i .. ',\"s\":\"abc\"}' end local t = json.decode('[' .. table.concat(p, ',') .. ']') assert(#t == 150 and t[150].n == 150) t = nil p = nil collectgarbage() local big = json.decode('{\"s\":\"' .. ('x'):rep(16000) .. '\"}') assert(#big.s == 16000)", "OK");
  expect("patternok", "local s = ('k=v\\n'):rep(500) local n = 0 for a, b in s:gmatch('(%w+)=(%w+)') do n = n + 1 end assert(n == 500)", "OK");
  expect("deeppcall", "local function f(n) pcall(f, n + 1) end f(1) error('survived')", "survived");
  expect("deepindex", "local t = setmetatable({}, {__index = function(t, k) return t[k] end}) print(t.x)", "too deeply");
  expect("deepgsub", "local function f(s) return (s:gsub('.', f)) end print(f('abcdef'))", "too deeply");
  expect("deepparse", ("return " + std::string(200, '(') + "1" + std::string(200, ')')).c_str(), "too deeply");
  expect("gcopt", "collectgarbage('stop')", "not available");
  expect("json", "local t = json.decode('{\"a\":[1,2.5,\"x\\\\u00e9\"],\"b\":true,\"c\":null}') assert(t.a[1]==1 and t.a[2]==2.5 and t.a[3]=='x\\195\\169' and t.b==true) local s = json.encode({a={1,2},b='q\"'}) assert(json.decode(s).b=='q\"', s)", "OK");
  expect("jsonbad", "json.decode('{\"a\":')", "bad JSON");
  expect("mesh", "local c = mesh.contacts(10) assert(#c==10 and c[1].heard >= c[2].heard) local p = mesh.packets(5) assert(#p==5 and p[1].kind and p[1].age) assert(mesh.stats().tx_air_s==12) assert(#mesh.hourly()==24) local la = gps.position() assert(la)", "OK");
  expect("timers", "local n=0 for i=1,8 do timer.every(100, function() n=n+1 end) end local ok = pcall(timer.every, 100, print) assert(not ok)", "OK");
  expect("nohttp", "assert(select(2, http.get('https://x.test/', print)) == 'no net in test')", "OK");
  // timer callback errors stop the app with the line
  { char e[200]; const char* src = "timer.after(100, function()\n error('boom')\nend)";
    Host::start("tcb", src, strlen(src), 65536, false, e, sizeof e);
    uint32_t t0 = millis(); while (millis() - t0 < 400) Host::tick();
    printf("tcb            -> failed=%d %s\n", Host::failed(), Host::error());
    if (!Host::failed() || !strstr(Host::error(), "Line 2: boom")) { puts("   FAIL"); fails++; }
    Host::tick(); Host::unload(); }
  // the real apps: start, then 4 minutes of simulated time (a round every 5 s), web replies from fixtures/, and every
  // button and list row tapped every 30 s (prompts answer "CMH!")
  std::string stats = file(FIXTURES "/public-stats.json");
  MSApps::g_net_ok = true;
  for (int i = 1; i < argc; i++) {
    std::string src = file(argv[i]);
    const char* name = strstr(argv[i], "apps/") ? strstr(argv[i], "apps/") + 5 : argv[i];
    std::string r = run(name, src.c_str(), 96);   // 96: the stand-in ui is Lua (~9 KB) and this computer is 64-bit
    if (r != "OK") fails++;
    int gets = 0; uint32_t slow = 0;
    for (int k = 0; k < 48 && Host::loaded() && !Host::failed(); k++) {
      g_ms_offset += 5000;
      uint32_t t0 = millis(); Host::tick(); if (millis() - t0 > slow) slow = millis() - t0;
      if (MSApps::g_pending) {
        MSApps::g_pending = false; gets++;
        if (k == 3) Host::httpDone(0, nullptr, 0, "Could not reach the server (ESP_ERR_HTTP_CONNECT)");   // one failure on the way
        else { char* b = (char*) malloc(stats.size() + 1); memcpy(b, stats.data(), stats.size()); b[stats.size()] = 0; Host::httpDone(200, b, stats.size(), ""); }
      }
      if (k % 6 == 5) Host::callRef(LUA_NOREF, [](lua_State* L, void*) { lua_getglobal(L, "__tapall"); return 0; }, nullptr);
    }
    size_t u1 = Host::used(); if (Host::state()) lua_gc(Host::state(), LUA_GCCOLLECT);
    printf("   4 min: used=%u (after a full collection %u) peak=%u web=%d slowest_round=%ums failed=%d %s %s\n", (unsigned)u1, (unsigned)Host::used(), (unsigned)Host::peak(), gets,
           (unsigned)slow, Host::failed(), Host::error(), MSApps::g_url.c_str());
    if (Host::failed() || !Host::loaded()) fails++;
    if (Host::logCount()) printf("   last print: %s\n", Host::logAt(Host::logCount() - 1));
    Host::unload(); MSApps::g_url.clear(); MSApps::g_pending = false;
  }
  printf(fails ? "\n%d FAILED\n" : "\nALL PASSED\n", fails);
  return fails != 0;
}
