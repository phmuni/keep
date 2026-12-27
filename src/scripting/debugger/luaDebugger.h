#pragma once
// A debugger for the game's Lua scripts, that VS Code drives with the Debug Adapter Protocol
// (https://microsoft.github.io/debug-adapter-protocol): breakpoints, with conditions and messages; steps; a pause at
// any time; a stop where an error is raised; the variables, and expressions, of the paused function. The extension
// that connects to it goes with every project (templates/common/lua/.vscode/extensions/keep-lua-debugger).
//
// It costs nothing until an editor connects. From then on Lua calls it at every line, on the engine's thread, and a
// script that has to stop stays inside that call, with the whole engine, until the editor lets it go on. Only with the
// developer's tools (see foundation/developerTools.h): a game exported for players never listens.

#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

struct lua_State;

class LuaDebugger {
public:
  // What it asks of the script system
  struct Host {
    // Pushes the fields scripts gave the entity at `index` of the stack, if that is one
    std::function<bool(lua_State *lua, int index)> pushFields;
    // Pushes the variables of the script that `thread` runs for, if its file is the chunk `source`
    std::function<bool(lua_State *lua, lua_State *thread, const std::string &source)> pushScript;
    // The coroutines that wait for their time, by an id that stays theirs
    std::function<std::vector<std::pair<int, lua_State *>>()> waiting;
    // A chunk's name as a file on the disk ("scripts/coin.lua")
    std::function<std::string(const std::string &name)> pathOf;
    // The scripts stopped, or go on: the mouse is the developer's meanwhile
    std::function<void(bool paused)> paused;
    // Closes the game an editor started: it was stopped there, or the editor is gone. False when it asks first, about
    // what was edited and not saved, and so may stay.
    std::function<bool()> close;
  };

  LuaDebugger(lua_State *lua, Host host);
  ~LuaDebugger();
  LuaDebugger(const LuaDebugger &) = delete;
  LuaDebugger &operator=(const LuaDebugger &) = delete;

  bool listen(int port); // 0: any free port; true when it listens already
  int port() const;      // 0 when it does not listen
  bool connected() const;

  // Holds the engine until the editor said where to stop, so that not even a script's first lines are missed; at most
  // `seconds`
  void waitForEditor(double seconds);
  void poll(); // once a frame, whether scripts run or not

  void resuming(lua_State *thread); // a coroutine is about to run: one made before an editor came has no hook
  // An error nobody caught, where it was raised: called with the stack still there
  void onError(lua_State *lua, const std::string &message);

private:
  struct Impl;
  std::unique_ptr<Impl> m_impl;
};
