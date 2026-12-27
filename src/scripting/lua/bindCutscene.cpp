// Lua bindings: the cutscene table (GameCutscene).
// A binding only converts types and calls the C++ game API: see the rule at the top of luaBindings.h.

#include <sol/sol.hpp> // SOL_ALL_SAFETIES_ON comes from the build, the same for every file that includes sol2

#include "scripting/lua/luaBindings.h"

#include "engine/engine.h"
#include "engine/gameCutscene.h"
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>

void LuaBindings::bindCutscene() {
  // A function of play's options as a C++ callback: kept through the main thread and run as the entity script that
  // made it, as callback() does
  const auto handler = [](const sol::table &options, const char *name) -> std::optional<sol::main_protected_function> {
    const sol::object found = options[name];
    if (!found.valid() || found == sol::lua_nil)
      return std::nullopt;
    if (!found.is<sol::protected_function>())
      throw std::runtime_error(std::string("cutscene.play: ") + name + " is a function");
    const sol::protected_function function = found.as<sol::protected_function>();
    return sol::main_protected_function(function); // (copied, see callback())
  };
  const auto told = [this](const char *where, const sol::protected_function_result &result) {
    if (!result.valid()) {
      const sol::error error = result;
      report(where, error.what());
    }
  };

  // cutscene.play("cutscenes/boss_intro.json", { onEnd = function(skipped) ... end, onEvent = function(name, with,
  // skipped) ... end }); a table of the same shape as the file does as well
  sol::table cutscene = lua.create_named_table("cutscene");
  cutscene.set_function("play", [this, handler, told](const sol::object &source, Optional<sol::table> given) {
    CutsceneOptions options;
    if (given) {
      if (const auto onEnd = handler(*given, "onEnd"))
        options.onEnd = [this, told, owner = ownership().current(), onEnd = *onEnd](bool skipped) {
          asOwner(owner, [&] { told("cutscene.play onEnd", onEnd(skipped)); });
        };
      if (const auto onEvent = handler(*given, "onEvent"))
        options.onEvent = [this, told, owner = ownership().current(),
                           onEvent = *onEvent](const std::string &name, const nlohmann::json &with, bool skipped) {
          asOwner(owner, [&] { told("cutscene.play onEvent", onEvent(name, jsonToLua(lua, with), skipped)); });
        };
    }
    if (source.is<std::string>())
      return engine.cutscene().play(source.as<std::string>(), options);
    nlohmann::json data;
    if (source.get_type() != sol::type::table || !luaToJson(source, data))
      throw std::runtime_error("cutscene.play: a file, or a table of shots and events (numbers, text, booleans and "
                               "vec3s)");
    std::string error;
    const std::optional<Cutscene> scene = Cutscene::parse(data, error);
    if (!scene)
      throw std::runtime_error("cutscene.play: " + error);
    return engine.cutscene().play(*scene, options);
  });
  cutscene.set_function("skip", &GameCutscene::skip, &engine.cutscene());
  cutscene.set_function("stop", &GameCutscene::stop, &engine.cutscene());
  cutscene.set_function("isPlaying", &GameCutscene::isPlaying, &engine.cutscene());
  cutscene.set_function("time", &GameCutscene::time, &engine.cutscene());
  cutscene.set_function("length", &GameCutscene::length, &engine.cutscene());
}
