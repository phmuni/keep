// Lua's public API tells the lines of a function, and not of the ones defined inside it, which do not exist until the
// file runs. So this reads the compiled file as luac does: with Lua's own headers, whose version is pinned in
// CMakeLists.txt.

#include "scripting/debugger/luaLines.h"

#include <sol/sol.hpp> // first: it includes lua.h with the right linkage

#include <lobject.h>

#if LUA_VERSION_NUM != 504
#error "Proto's line information is read here as Lua 5.4 lays it out: check it against the new version's ldebug.c"
#endif

namespace {
constexpr int kAbsoluteLine = -0x80; // ldebug.h's ABSLINEINFO: the line is in abslineinfo, not a difference

void add(const Proto &function, std::set<int> &lines) {
  int line = function.linedefined, absolute = 0;
  for (int i = 0; i < function.sizelineinfo; ++i) {
    if (function.lineinfo[i] != kAbsoluteLine)
      line += function.lineinfo[i];
    else if (absolute < function.sizeabslineinfo)
      line = function.abslineinfo[absolute++].line;
    if (i > 0 || !function.is_vararg) // the first instruction of a function with `...` only sets them up
      lines.insert(line);
  }
  for (int i = 0; i < function.sizep; ++i)
    add(*function.p[i], lines);
}
} // namespace

std::set<int> luaLinesWithCode(lua_State *lua, const std::string &source) {
  std::set<int> lines;
  if (luaL_loadbufferx(lua, source.data(), source.size(), "=lines", "t") == LUA_OK)
    add(*static_cast<const LClosure *>(lua_topointer(lua, -1))->p, lines);
  lua_pop(lua, 1);
  return lines;
}
