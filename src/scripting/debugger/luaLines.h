#pragma once
// Which lines of a Lua file have code that runs, for the debugger's breakpoints: a line hook is never called for an
// empty line, a comment, an `else` or most `end`s.

#include <set>
#include <string>

struct lua_State;

// Every line of `source` where some function of it can stop; empty when it does not compile
std::set<int> luaLinesWithCode(lua_State *lua, const std::string &source);
