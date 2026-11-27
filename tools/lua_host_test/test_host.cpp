// native test of the real MSLuaHost.cpp + MSJson.cpp sandbox with stubbed firmware APIs
#include "MSLuaHost.h"
#include "MSApps.h"
#include <assert.h>
#include <string>
namespace MSApps {
  static Info fake;
  const Info* find(const char* id) { memset(&fake, 0, sizeof fake); strlcpy(fake.id, id, 11); strlcpy(fake.name, id, 24); strlcpy(fake.version, "1", 12); return &fake; }
  namespace Net { bool start(const char*, size_t, int, char* e, size_t n) { snprintf(e, n, "no net in test"); return false; } void cancel(int) {} }
}
namespace MSUI {
  static const char* MOCK = R"(
    local W = {} W.__index = W
    function W:set(...) return self end function W:color() return self end function W:visible() return self end function W:on_tap(f) self.fn = f return self end
    local function w(f) local o = setmetatable({fn = f}, W) __w[#__w + 1] = o return o end
    __w = {}
    return { title=function() end, clear=function() __w = {} end, label=function(t) return w() end, button=function(t, f) return w(f) end,
      bar=function() return w() end, chart=function() return w() end, list=function(o) return w(o and o.on_tap) end,
      prompt=function(t, i, f) f("cmh") end, confirm=function(t, x, f) f(true) end, toast=function() end, width=function() return 308 end, portrait=function() return false end })";
  void app_ui_open(lua_State* L) { if (luaL_loadstring(L, MOCK) || lua_pcall(L, 0, 1, 0)) lua_error(L); }
  void app_ui_reset() {} void app_ui_tick() {} void app_ui_state() {} void app_toast(const char*, const char*) {}
}
using namespace MSApps;
static int fails = 0;
static std::string run(const char* name, const char* src, size_t kb = 64) {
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
  expect("pattern", "local s = ('a'):rep(6000) print(s:find('.-b'))", "pattern too slow");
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
  // the real apps, memory after start and after 30 timer rounds
  for (int i = 1; i < argc; i++) {
    std::string src = file(argv[i]);
    const char* name = strrchr(argv[i], '/') ? argv[i] : argv[i];
    std::string r = run(name, src.c_str(), 96);
    if (r != "OK") fails++;
    for (int k = 0; k < 6; k++) { uint32_t t0 = millis(); while (millis() - t0 < 1100) { Host::tick(); } }
    size_t u1 = Host::used(); if (Host::state()) lua_gc(Host::state(), LUA_GCCOLLECT);
    printf("   after timers: used=%u (after a full collection %u) peak=%u failed=%d %s\n", (unsigned)u1, (unsigned)Host::used(), (unsigned)Host::peak(), Host::failed(), Host::error());
    if (Host::failed()) fails++;
    Host::unload();
  }
  printf(fails ? "\n%d FAILED\n" : "\nALL PASSED\n", fails);
  return fails != 0;
}
