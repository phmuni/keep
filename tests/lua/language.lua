-- language: the game's texts in the player's language, from the files of a folder of assets/. How documents follow it is
-- in the C++ tests language_*.

local told = {}
function onLanguageChanged(id)
  told[#told + 1] = id
end

test.run(function()
  wait()
  test.eq(language.folder(), "languages")
  test.eq(#language.list(), 0, "the engine's own assets have none")
  test.eq(language.current(), "")
  test.eq(language.text("Paused"), "Paused")
  test.eq(settings.enabled("language"), false)

  language.setFolder("games/duel/languages")
  language.setDefault("en")
  test.eq(language.defaultLanguage(), "en")
  test.eq(#language.list(), 2)
  test.eq(language.list()[1].id, "en")
  test.eq(language.list()[1].name, "English")
  test.eq(language.current(), "en", "the default one, whatever the system's is")
  wait()
  wait()

  told = {}
  test.eq(language.set("pt-BR"), true)
  test.eq(language.text("Paused"), "Pausado")
  test.eq(language.text("{n} of {all}, {yes}", { n = 2, all = 3.5, yes = true }), "2 of 3.5, true")
  test.eq(language.text("{1} and {2}", { "a", "b" }), "a and b", "a list's by their number")
  test.eq(language.set("de"), false)
  test.eq(language.current(), "pt-BR")
  wait()
  wait()
  test.eq(#told, 1, "told once")
  test.eq(told[1], "pt-BR")

  -- The player's choice
  test.eq(settings.set("language", "English"), true, "by its name too")
  test.eq(language.current(), "en")
  test.eq(save.get("engine.language"), "en")
  settings.reset("language")
  test.eq(save.has("engine.language"), false)
end)
