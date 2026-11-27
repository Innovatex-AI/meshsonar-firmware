#include "MSJson.h"
#include "MSLuaHost.h"
#include <stdio.h>
#include <string.h>
#include <string>
using namespace MSJson;
namespace MSApps { namespace Host { void budget_step(lua_State*) {} } }
uint32_t g_ms_offset = 0;
extern "C" void ms_lua_match_step(lua_State*) {}
int main(int argc, char** argv) {
  FILE* f = fopen(argv[1], "rb"); std::string s; char b[4096]; size_t n; while ((n = fread(b, 1, sizeof b, f)) > 0) s.append(b, n); fclose(f);
  const char* js = s.c_str(); const char* e = js + s.size();
  const char* arr = get(js, e, "apps");
  int k = 0;
  for (const char* it = arr ? first(arr, e) : nullptr; it; it = next(it, e)) {
    char id[11], name[24], sha[65], url[160], ver[12];
    getStr(it, e, "id", id, sizeof id); getStr(it, e, "name", name, sizeof name); getStr(it, e, "sha256", sha, sizeof sha); getStr(it, e, "url", url, sizeof url); getStr(it, e, "version", ver, sizeof ver);
    const char* perm = get(it, e, "permissions");
    printf("%s|%s|%s|%s|%s|size=%g|mem=%g|http=%d\n", id, name, ver, url, sha, getNum(it, e, "size", -1), getNum(it, e, "memory_kb", -1), perm ? getBool(perm, e, "http", false) : -1);
    k++;
  }
  char t[32]; const char* x = "{\"a\":\"\\u00e9\\n\\\"q\",\"b\":{\"c\":[1,{\"d\":2}]},\"z\":true}";
  str(get(x, x + strlen(x), "a"), x + strlen(x), t, sizeof t);
  printf("apps=%d esc=[%s] z=%d skipnested=%d\n", k, t, getBool(x, x + strlen(x), "z", false), get(x, x + strlen(x), "z") != nullptr);
  return k == 5 ? 0 : 1;
}
