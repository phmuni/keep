// Lua bindings: the language table (GameLanguage).
// A binding only converts types and calls the C++ game API: see the rule at the top of luaBindings.h.

#include <sol/sol.hpp> // SOL_ALL_SAFETIES_ON comes from the build, the same for every file that includes sol2

#include "scripting/lua/luaBindings.h"

#include "engine/engine.h"
#include "engine/gameLanguage.h"
#include <map>
#include <string>

void LuaBindings::bindLanguage() {
  sol::table language = lua.create_named_table("language");
  language.set_function("list", [this]() {
    sol::table list = lua.create_table();
    for (const GameLanguage::Language &one : engine.language().list())
      list.add(lua.create_table_with("id", one.id, "name", one.name));
    return list;
  });
  language.set_function("current", &GameLanguage::current, &engine.language());
  language.set_function("set", &GameLanguage::set, &engine.language());
  // language.text("{count} souls lost", { count = 120 }): the values as tostring gives them
  language.set_function("text", [this](const std::string &text, Optional<sol::table> given) {
    const sol::protected_function asText = lua["tostring"];
    std::map<std::string, std::string> values;
    if (given)
      for (const auto &[name, value] : *given)
        values[asText(name).get<std::string>()] = asText(value).get<std::string>();
    return engine.language().text(text, values);
  });
  language.set_function("setFolder", &GameLanguage::setFolder, &engine.language());
  language.set_function("folder", &GameLanguage::folder, &engine.language());
  language.set_function("setDefault", &GameLanguage::setDefault, &engine.language());
  language.set_function("defaultLanguage", &GameLanguage::defaultLanguage, &engine.language());
  // Changes are told to the scripts' onLanguageChanged(id)
}
