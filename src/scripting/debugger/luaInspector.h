#pragma once
// What the Lua debugger shows of a paused script: its variables, what is inside them, and what an expression typed in
// the editor is worth there. Everything that may run Lua (a __tostring, a property of an entity, the expression) runs
// on a Lua thread of the inspector's own, protected and for a limited time: the paused one is only read, and an error
// is an answer and never the script's.

#include <functional>
#include <nlohmann/json.hpp>
#include <string>
#include <unordered_set>
#include <vector>

struct lua_State;
struct lua_Debug;

class LuaInspector {
public:
  struct Frame {
    lua_State *thread = nullptr;
    int level = 0; // lua_getstack's
  };
  // Pushes the table with the fields scripts gave the entity at `index` (self.speed = 5), if that is an entity
  using PushFields = std::function<bool(lua_State *lua, int index)>;

  // Pushes the variables of the script that `thread` runs for, if that script is the file `source`
  using PushScript = std::function<bool(lua_State *lua, lua_State *thread, const std::string &source)>;

  // To be made once the engine's globals are in place: what comes after them is the game's
  LuaInspector(lua_State *lua, PushFields pushFields, PushScript pushScript);
  ~LuaInspector();
  LuaInspector(const LuaInspector &) = delete;
  LuaInspector &operator=(const LuaInspector &) = delete;

  // The protocol's Scope and Variable objects. Their references are good until clear().
  nlohmann::json scopes(const Frame &frame);
  nlohmann::json variables(int reference);
  void clear();

  // The value of an expression, or what statements return, seen from `frame` (none: from the globals). An assignment
  // to one of the function's variables changes it. False with the error in `error`.
  bool evaluate(const Frame *frame, const std::string &text, nlohmann::json &result, std::string &error);
  // The same, as a condition
  bool isTrue(const Frame &frame, const std::string &text, bool &result, std::string &error);

  // A name for the function: what it was called as, or what its file calls it ("onUpdate", which the engine calls)
  std::string functionName(const Frame &frame, lua_Debug &ar);

private:
  struct Handle {
    enum class Kind { Locals, Captured, Value } kind = Kind::Value;
    Frame frame;
    int registry = 0; // Value: a reference to it
    bool skipFunctions = false;
    bool skipEngine = false; // leaves the engine's own globals out
  };
  lua_State *m_lua;
  lua_State *m_work;    // where everything runs
  int m_workRef = 0;    // keeps it
  int m_compileRef = 0; // a Lua function that compiles an expression to see a function's variables
  PushFields m_pushFields;
  PushScript m_pushScript;
  std::unordered_set<std::string> m_engineGlobals;
  std::vector<Handle> m_handles; // a reference is the place here, from 1

  int hold(Handle handle);
  bool pushFunction(const Frame &frame, lua_Debug &ar); // on m_work
  void pushEnvironment(const Frame *frame);             // on m_work: the frame's _ENV, or the globals
  nlohmann::json describe(const std::string &name);     // of the value on top of m_work, which it pops
  std::string text(int index);
  bool protectedCall(int arguments, int results, std::string &error);
  bool run(const Frame *frame, const std::string &text, int &results, std::string &error);

  nlohmann::json locals(const Frame &frame);
  nlohmann::json captured(const Frame &frame);
  nlohmann::json tableEntries(const Handle &handle);
  nlohmann::json members();
};
