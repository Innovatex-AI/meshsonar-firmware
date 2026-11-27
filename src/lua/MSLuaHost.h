// Internals shared by the app host (MSApps.cpp, MSLuaHost.cpp) and the app screens (MSUIApps.cpp). Not for other modules.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <climits>   // before lua.hpp: this toolchain's C++ <limits.h> lacks LLONG_MAX, which luaconf.h needs for 64-bit integers
#include "lua.hpp"

namespace MSApps {
namespace Host {
  lua_State* state();                  // null when no app is loaded
  bool loaded();
  // the app's memory arena (counts against its memory cap; everything in it is freed when the app closes)
  void* alloc(size_t n);
  void  dealloc(void* p);
  char* dup(const char* s, size_t n);  // copy of s[0..n) + NUL in the arena, or null when full
  // Calls into the app, protected and time-limited. Inside the protected call the registry function `ref` is pushed
  // (unless ref is LUA_NOREF), then push(L, ctx) pushes the arguments (and the function itself when ref is LUA_NOREF)
  // and returns how many arguments it pushed. Everything that can allocate happens inside the protection, so a full
  // arena never panics Lua. On an error the app is marked failed and unloaded at the next tick; returns false.
  typedef int (*Pusher)(lua_State* L, void* ctx);
  bool callRef(int ref, Pusher push, void* ctx);
  int  ref(lua_State* L, int idx);     // luaL_ref of the value at idx; L is the running thread (inside the app's own calls)
  void unref(lua_State* L, int r);
  bool busy();                         // inside a call into the app right now
  void requestStop();                  // the app asked to close (app.exit), done at the next tick
  void log(const char* line);          // print() output
  void budget_step(lua_State* L);      // C-side loops (patterns, JSON) call this per step: raises when over budget

  // set by MSApps.cpp for the host
  bool start(const char* id, const char* src, size_t n, size_t arena_bytes, bool http_allowed, char* err, size_t errcap);
  void unload();
  void tick();
  size_t used(); size_t peak(); size_t cap();
  uint32_t calls(); uint32_t slowestMs();
  size_t stackMin();                   // least free UI-task stack seen while the app ran
  bool failed(); const char* error();
  const char* homeLine();
  void httpDone(int status, char* body, size_t len, const char* err);   // takes ownership of body
  int  logCount();
  const char* logAt(int i);            // oldest first
}
}

// web requests: one at a time, in a short-lived task created only while a request runs
namespace MSApps {
namespace Net {
  enum Tag { NONE = 0, APP = 1, CATALOG = 2, INSTALL = 3 };
  bool start(const char* url, size_t max_bytes, int tag, char* err, size_t errcap);
  bool busy();
  // the finished request, once: body is a PSRAM buffer (NUL-terminated) the caller frees with heap_caps_free
  bool take(int& tag, int& status, char*& body, size_t& len, char* err, size_t errcap);
  void cancel(int tag);                // the result of a request with this tag will be thrown away
}
}

// implemented by the app screens (MSUIApps.cpp)
namespace MSUI {
  void app_ui_open(lua_State* L);      // registers the ui library
  void app_ui_reset();                 // drops the widget model and the app's objects (before the arena is freed)
  void app_ui_tick();                  // applies widget changes to the screen
  void app_ui_state();                 // the app started, stopped or failed
  void app_toast(const char* title, const char* text);
}
