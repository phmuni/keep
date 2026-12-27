#include "scripting/debugger/luaInspector.h"

#include <sol/sol.hpp>

#include <algorithm>
#include <cstring>
#include <map>
#include <tuple>

using nlohmann::json;

namespace {
constexpr size_t kMaxEntries = 1000;         // shown of a table
constexpr size_t kMaxText = 4000;            // of a string
constexpr int kMaxInstructions = 20'000'000; // an expression may run: some tenths of a second

// (text, values, has, around): a function that is the expression, or the statements, with the names in `has` standing
// for the variables of `values` and the others for those of `around`
constexpr const char *kCompile = R"lua(
local load, setmetatable = ...
return function(text, values, has, around)
  local seen = setmetatable({}, {
    __index = function(_, key)
      if has[key] then return values[key] end
      return around[key]
    end,
    __newindex = function(_, key, value)
      if has[key] then values[key] = value else around[key] = value end
    end,
  })
  local compiled = load("return " .. text, "=console", "t", seen)
  if compiled then return compiled end
  return load(text, "=console", "t", seen)
end
)lua";

int toText(lua_State *lua) {
  luaL_tolstring(lua, 1, nullptr);
  return 1;
}
int index(lua_State *lua) {
  lua_gettable(lua, 1);
  return 1;
}
void tooLong(lua_State *lua, lua_Debug *) { luaL_error(lua, "stopped: it took too long"); }

// The names a type the engine gives Lua was bound with, read from what sol2 keeps of it
std::vector<std::string> boundNames(lua_State *lua, int index) {
  std::vector<std::string> names;
  if (luaL_getmetafield(lua, index, "__type") == LUA_TNIL)
    return names;
  if (lua_istable(lua, -1)) {
    lua_getfield(lua, -1, "name");
    const char *type = lua_tostring(lua, -1);
    const std::string key = "sol." + std::string(type ? type : "") + ".\xE2\x99\xBB"; // usertype_traits::gc_table
    lua_pop(lua, 1);
    lua_getglobal(lua, key.c_str());
    const bool found = lua_type(lua, -1) == LUA_TUSERDATA;
    lua_pop(lua, 1);
    if (found)
      for (const auto &entry : sol::u_detail::get_usertype_storage_base(lua, key.c_str()).string_keys)
        if (entry.first.substr(0, 2) != "__")
          names.emplace_back(entry.first);
  }
  lua_pop(lua, 1);
  std::sort(names.begin(), names.end());
  return names;
}

bool hidden(const char *local) { return local[0] == '('; } // "(temporary)", "(for state)"...
} // namespace

LuaInspector::LuaInspector(lua_State *lua, PushFields pushFields, PushScript pushScript)
    : m_lua(lua), m_pushFields(std::move(pushFields)), m_pushScript(std::move(pushScript)) {
  m_work = lua_newthread(lua);
  m_workRef = luaL_ref(lua, LUA_REGISTRYINDEX);
  lua_sethook(m_work, nullptr, 0, 0); // (it was made with its maker's)

  lua_pushglobaltable(m_work);
  for (lua_pushnil(m_work); lua_next(m_work, -2); lua_pop(m_work, 1))
    if (lua_type(m_work, -2) == LUA_TSTRING)
      m_engineGlobals.insert(lua_tostring(m_work, -2));
  lua_pop(m_work, 1);

  luaL_loadbufferx(m_work, kCompile, std::strlen(kCompile), "=console", "t");
  lua_getglobal(m_work, "load");
  lua_getglobal(m_work, "setmetatable");
  lua_call(m_work, 2, 1);
  m_compileRef = luaL_ref(m_work, LUA_REGISTRYINDEX);
}

LuaInspector::~LuaInspector() {
  clear();
  luaL_unref(m_lua, LUA_REGISTRYINDEX, m_compileRef);
  luaL_unref(m_lua, LUA_REGISTRYINDEX, m_workRef);
}

void LuaInspector::clear() {
  for (const Handle &handle : m_handles)
    if (handle.kind == Handle::Kind::Value)
      luaL_unref(m_lua, LUA_REGISTRYINDEX, handle.registry);
  m_handles.clear();
}

int LuaInspector::hold(Handle handle) {
  m_handles.push_back(handle);
  return static_cast<int>(m_handles.size());
}

bool LuaInspector::protectedCall(int arguments, int results, std::string &error) {
  lua_sethook(m_work, &tooLong, LUA_MASKCOUNT, kMaxInstructions);
  const int status = lua_pcall(m_work, arguments, results, 0);
  lua_sethook(m_work, nullptr, 0, 0);
  if (status == LUA_OK)
    return true;
  const char *message = lua_tostring(m_work, -1);
  error = message ? message : "an error that is not a text";
  lua_pop(m_work, 1);
  return false;
}

// --- Frames ----------------------------------------------------------------------------------------------------------

bool LuaInspector::pushFunction(const Frame &frame, lua_Debug &ar) {
  if (!frame.thread || !lua_getstack(frame.thread, frame.level, &ar))
    return false;
  lua_getinfo(frame.thread, "f", &ar);
  lua_xmove(frame.thread, m_work, 1);
  return true;
}

void LuaInspector::pushEnvironment(const Frame *frame) {
  // A function that names no global has none of its own: then the one of who called it, in the same file, or that of
  // the script the engine called
  std::string file;
  lua_Debug ar;
  for (Frame at = frame ? *frame : Frame{}; pushFunction(at, ar); ++at.level) {
    lua_getinfo(at.thread, "S", &ar);
    if (at.level == frame->level)
      file = ar.source;
    if (file == ar.source)
      for (int i = 1; const char *name = lua_getupvalue(m_work, -1, i); ++i) {
        if (std::strcmp(name, "_ENV") == 0 && lua_istable(m_work, -1)) {
          lua_remove(m_work, -2);
          return;
        }
        lua_pop(m_work, 1);
      }
    lua_pop(m_work, 1);
  }
  if (file.empty() || !m_pushScript(m_work, frame->thread, file))
    lua_pushglobaltable(m_work);
}

std::string LuaInspector::functionName(const Frame &frame, lua_Debug &ar) {
  if (std::strcmp(ar.what, "main") == 0)
    return "(the file)";
  if (ar.name)
    return ar.name;
  std::string name = "function at line " + std::to_string(ar.linedefined);
  lua_Debug same;
  if (!pushFunction(frame, same))
    return name;
  pushEnvironment(&frame);
  for (lua_pushnil(m_work); lua_next(m_work, -2); lua_pop(m_work, 1))
    if (lua_type(m_work, -2) == LUA_TSTRING && lua_rawequal(m_work, -1, -4)) {
      name = lua_tostring(m_work, -2);
      lua_pop(m_work, 2);
      break;
    }
  lua_pop(m_work, 2);
  return name;
}

json LuaInspector::scopes(const Frame &frame) {
  json list = json::array();
  const auto add = [&](const char *name, int reference) {
    list.push_back({{"name", name}, {"variablesReference", reference}, {"expensive", false}});
  };
  Handle handle;
  handle.frame = frame;
  handle.kind = Handle::Kind::Locals;
  add("Locals", hold(handle));

  lua_Debug ar;
  if (pushFunction(frame, ar)) {
    bool captures = false;
    for (int i = 1; const char *name = lua_getupvalue(m_work, -1, i); ++i) {
      captures = captures || std::strcmp(name, "_ENV") != 0;
      lua_pop(m_work, 1);
    }
    lua_pop(m_work, 1);
    if (captures) {
      handle.kind = Handle::Kind::Captured;
      add("Captured", hold(handle));
    }
  }

  handle.kind = Handle::Kind::Value;
  handle.skipFunctions = true;
  pushEnvironment(&frame);
  lua_pushglobaltable(m_work);
  handle.skipEngine = lua_rawequal(m_work, -1, -2); // a module's variables are the globals
  lua_pop(m_work, 1);
  handle.registry = luaL_ref(m_work, LUA_REGISTRYINDEX);
  add(handle.skipEngine ? "Globals" : "Script", hold(handle));

  handle.skipFunctions = handle.skipEngine = false;
  if (lua_getglobal(m_work, "game") == LUA_TTABLE) {
    handle.registry = luaL_ref(m_work, LUA_REGISTRYINDEX);
    add("game", hold(handle));
  } else {
    lua_pop(m_work, 1);
  }
  return list;
}

// --- Values ----------------------------------------------------------------------------------------------------------

std::string LuaInspector::text(int index) {
  index = lua_absindex(m_work, index);
  const int type = lua_type(m_work, index);
  if (type == LUA_TFUNCTION) {
    lua_Debug ar;
    lua_pushvalue(m_work, index);
    lua_getinfo(m_work, ">S", &ar);
    return ar.what[0] == 'C' ? "function of the engine"
                             : "function " + std::string(ar.short_src) + ":" + std::to_string(ar.linedefined);
  }
  if (type == LUA_TTABLE && luaL_getmetafield(m_work, index, "__tostring") == LUA_TNIL) {
    size_t count = 0;
    for (lua_pushnil(m_work); lua_next(m_work, index); lua_pop(m_work, 1))
      if (++count > kMaxEntries) {
        lua_pop(m_work, 2);
        break;
      }
    return count == 0 ? "{}"
                      : "{" + (count > kMaxEntries ? "over " + std::to_string(kMaxEntries) : std::to_string(count)) +
                            (count == 1 ? " value}" : " values}");
  }
  if (type == LUA_TTABLE)
    lua_pop(m_work, 1);
  lua_pushcfunction(m_work, &toText);
  lua_pushvalue(m_work, index);
  std::string error;
  if (!protectedCall(1, 1, error))
    return "<" + error + ">";
  size_t size = 0;
  const char *characters = lua_tolstring(m_work, -1, &size);
  std::string result(characters, std::min(size, kMaxText));
  lua_pop(m_work, 1);
  if (size > kMaxText)
    result += "...";
  return type == LUA_TSTRING ? "\"" + result + "\"" : result;
}

json LuaInspector::describe(const std::string &name) {
  const int type = lua_type(m_work, -1);
  json out{{"name", name}, {"value", text(-1)}, {"type", lua_typename(m_work, type)}, {"variablesReference", 0}};
  bool opens = false;
  if (type == LUA_TTABLE) {
    lua_pushnil(m_work);
    opens = lua_next(m_work, -2) != 0;
    if (opens)
      lua_pop(m_work, 2);
    else if (lua_getmetatable(m_work, -1)) {
      opens = true;
      lua_pop(m_work, 1);
    }
  } else if (type == LUA_TUSERDATA) {
    opens = !boundNames(m_work, lua_absindex(m_work, -1)).empty();
  }
  if (opens) {
    Handle handle;
    handle.registry = luaL_ref(m_work, LUA_REGISTRYINDEX);
    out["variablesReference"] = hold(handle);
  } else {
    lua_pop(m_work, 1);
  }
  return out;
}

json LuaInspector::locals(const Frame &frame) {
  json list = json::array();
  lua_Debug ar;
  if (!lua_getstack(frame.thread, frame.level, &ar))
    return list;
  for (int i = 1; const char *name = lua_getlocal(frame.thread, &ar, i); ++i) {
    lua_xmove(frame.thread, m_work, 1);
    if (hidden(name)) {
      lua_pop(m_work, 1);
      continue;
    }
    // One of the same name further in hides this one, from the script too
    list.erase(std::remove_if(list.begin(), list.end(), [&](const json &one) { return one["name"] == name; }),
               list.end());
    list.push_back(describe(name));
  }
  for (int i = 1; lua_getlocal(frame.thread, &ar, -i); ++i) {
    lua_xmove(frame.thread, m_work, 1);
    list.push_back(describe("...[" + std::to_string(i) + "]"));
  }
  return list;
}

json LuaInspector::captured(const Frame &frame) {
  json list = json::array();
  lua_Debug ar;
  if (!pushFunction(frame, ar))
    return list;
  for (int i = 1; const char *name = lua_getupvalue(m_work, -1, i); ++i)
    if (std::strcmp(name, "_ENV") == 0)
      lua_pop(m_work, 1);
    else
      list.push_back(describe(name));
  lua_pop(m_work, 1);
  return list;
}

// Of the table on top of m_work
json LuaInspector::tableEntries(const Handle &handle) {
  // Taken out before any is shown: showing one may run a __tostring, which may change the table
  struct Entry {
    int group; // numbers, then names, then other keys
    double number;
    std::string name;
    int value; // a reference to it
  };
  std::vector<Entry> entries;
  size_t left = 0;
  for (lua_pushnil(m_work); lua_next(m_work, -2);) {
    const int key = lua_type(m_work, -2);
    const std::string name = key == LUA_TSTRING ? lua_tostring(m_work, -2) : "";
    if ((handle.skipFunctions && lua_isfunction(m_work, -1)) || (handle.skipEngine && m_engineGlobals.count(name))) {
      lua_pop(m_work, 1);
      continue;
    }
    if (entries.size() == kMaxEntries) {
      ++left;
      lua_pop(m_work, 1);
      continue;
    }
    Entry entry{key == LUA_TNUMBER ? 0 : key == LUA_TSTRING ? 1 : 2, 0.0, name, luaL_ref(m_work, LUA_REGISTRYINDEX)};
    if (key == LUA_TNUMBER)
      entry.number = static_cast<double>(lua_tonumber(m_work, -1));
    if (key != LUA_TSTRING) {
      lua_pushvalue(m_work, -1); // (a copy: turning a key into text in place would confuse lua_next)
      size_t size = 0;
      // Its address or its number, with no __tostring
      if (key == LUA_TNUMBER || key == LUA_TBOOLEAN) {
        const char *characters = luaL_tolstring(m_work, -1, &size);
        entry.name = "[" + std::string(characters, size) + "]";
        lua_pop(m_work, 1);
      } else {
        entry.name = "[" + std::string(lua_typename(m_work, key)) + "]";
      }
      lua_pop(m_work, 1);
    }
    entries.push_back(std::move(entry));
  }
  std::stable_sort(entries.begin(), entries.end(), [](const Entry &a, const Entry &b) {
    return std::tie(a.group, a.number, a.name) < std::tie(b.group, b.number, b.name);
  });

  json list = json::array();
  for (const Entry &entry : entries) {
    lua_rawgeti(m_work, LUA_REGISTRYINDEX, entry.value);
    luaL_unref(m_work, LUA_REGISTRYINDEX, entry.value);
    list.push_back(describe(entry.name));
  }
  if (left > 0)
    list.push_back({{"name", "..."}, {"value", std::to_string(left) + " more"}, {"variablesReference", 0}});
  return list;
}

// Of the engine's object on top of m_work: the fields scripts gave it, then the properties it was bound with
json LuaInspector::members() {
  json list = json::array();
  const int object = lua_gettop(m_work);
  if (m_pushFields(m_work, object)) {
    list = tableEntries({});
    lua_pop(m_work, 1);
  }
  for (const std::string &name : boundNames(m_work, object)) {
    lua_pushcfunction(m_work, &index);
    lua_pushvalue(m_work, object);
    lua_pushlstring(m_work, name.data(), name.size());
    std::string error;
    if (!protectedCall(2, 1, error))
      list.push_back({{"name", name}, {"value", "<" + error + ">"}, {"variablesReference", 0}});
    else if (lua_isfunction(m_work, -1))
      lua_pop(m_work, 1);
    else
      list.push_back(describe(name));
  }
  return list;
}

json LuaInspector::variables(int reference) {
  if (reference < 1 || reference > static_cast<int>(m_handles.size()))
    return json::array();
  const Handle handle = m_handles[static_cast<size_t>(reference - 1)]; // a copy: more are held on the way
  if (handle.kind == Handle::Kind::Locals)
    return locals(handle.frame);
  if (handle.kind == Handle::Kind::Captured)
    return captured(handle.frame);
  lua_rawgeti(m_work, LUA_REGISTRYINDEX, handle.registry);
  json list;
  if (lua_istable(m_work, -1)) {
    list = tableEntries(handle);
    if (!handle.skipFunctions && lua_getmetatable(m_work, -1))
      list.push_back(describe("(metatable)"));
  } else {
    list = members();
  }
  lua_pop(m_work, 1);
  return list;
}

// --- Expressions -----------------------------------------------------------------------------------------------------

// Leaves the results on m_work
bool LuaInspector::run(const Frame *frame, const std::string &text, int &results, std::string &error) {
  // The function's variables, by name: the last one of a name is the one the script sees, and a local before one it
  // took from outside
  struct Variable {
    int local = 0, captured = 0;
  };
  std::map<std::string, Variable> variables;
  lua_Debug ar;
  const int base = lua_gettop(m_work);
  lua_rawgeti(m_work, LUA_REGISTRYINDEX, m_compileRef);
  lua_pushlstring(m_work, text.data(), text.size());
  lua_newtable(m_work); // values
  lua_newtable(m_work); // has
  const int values = base + 3, has = base + 4;
  const auto take = [&](const std::string &name) { // the value on top
    lua_setfield(m_work, values, name.c_str());
    lua_pushboolean(m_work, 1);
    lua_setfield(m_work, has, name.c_str());
  };
  if (frame && pushFunction(*frame, ar)) {
    const int function = lua_gettop(m_work);
    for (int i = 1; const char *name = lua_getupvalue(m_work, function, i); ++i) {
      if (std::strcmp(name, "_ENV") == 0 || name[0] == '\0') {
        lua_pop(m_work, 1);
        continue;
      }
      variables[name].captured = i;
      take(name);
    }
    lua_settop(m_work, function - 1);
    for (int i = 1; const char *name = lua_getlocal(frame->thread, &ar, i); ++i) {
      lua_xmove(frame->thread, m_work, 1);
      if (hidden(name)) {
        lua_pop(m_work, 1);
        continue;
      }
      variables[name].local = i;
      take(name);
    }
  }
  lua_newtable(m_work); // the same as they were before
  for (const auto &entry : variables) {
    lua_getfield(m_work, values, entry.first.c_str());
    lua_setfield(m_work, -2, entry.first.c_str());
  }
  lua_insert(m_work, base + 1);
  lua_pushvalue(m_work, values + 1); // to read what is in them afterwards
  lua_insert(m_work, base + 1);
  pushEnvironment(frame);
  if (!protectedCall(4, 2, error)) {
    lua_settop(m_work, base);
    return false;
  }
  if (lua_isnil(m_work, -2)) {
    const char *message = lua_tostring(m_work, -1);
    error = message ? message : "it does not compile";
    lua_settop(m_work, base);
    return false;
  }
  lua_pop(m_work, 1);
  const bool ran = protectedCall(0, LUA_MULTRET, error);
  results = ran ? lua_gettop(m_work) - base - 2 : 0;

  // What it assigned goes back to the function; and nothing else, which functions it called may have changed there
  for (const auto &[name, variable] : variables) {
    lua_checkstack(m_work, 4);
    lua_getfield(m_work, base + 1, name.c_str());
    lua_getfield(m_work, base + 2, name.c_str());
    const bool same = lua_rawequal(m_work, -1, -2) != 0;
    lua_pop(m_work, 1);
    if (same) {
      lua_pop(m_work, 1);
    } else if (variable.local > 0) {
      lua_xmove(m_work, frame->thread, 1);
      lua_setlocal(frame->thread, &ar, variable.local);
    } else {
      pushFunction(*frame, ar);
      lua_insert(m_work, -2);
      lua_setupvalue(m_work, -2, variable.captured);
      lua_pop(m_work, 1);
    }
  }
  lua_remove(m_work, base + 1);
  lua_remove(m_work, base + 1);
  return ran;
}

bool LuaInspector::evaluate(const Frame *frame, const std::string &text, json &result, std::string &error) {
  const int base = lua_gettop(m_work);
  int results = 0;
  if (!run(frame, text, results, error))
    return false;
  if (results == 0)
    result = {{"value", ""}, {"variablesReference", 0}};
  std::string others;
  for (int i = 2; i <= results; ++i)
    others += ", " + this->text(base + i);
  if (results > 0) {
    lua_settop(m_work, base + 1);
    result = describe("");
    result["value"] = result["value"].get<std::string>() + others;
  }
  return true;
}

bool LuaInspector::isTrue(const Frame &frame, const std::string &text, bool &result, std::string &error) {
  const int base = lua_gettop(m_work);
  int results = 0;
  if (!run(&frame, text, results, error))
    return false;
  result = results > 0 && lua_toboolean(m_work, base + 1) != 0;
  lua_settop(m_work, base);
  return true;
}
