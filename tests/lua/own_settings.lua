-- settings.add: the game's own options, which work like the engine's: values, saves, what is told of a change, titles.

local heard = {}
function onSettingChanged(name, value) heard[#heard + 1] = name .. "=" .. tostring(value) end

test.run(function()
  wait()
  local count = #settings.names()

  -- A list
  test.eq(settings.add("difficulty", { choices = { "Easy", "Normal", "Hard" }, default = "Normal" }), true)
  test.eq(#settings.names(), count + 1)
  test.eq(settings.kind("difficulty"), "choice")
  test.eq(settings.get("difficulty"), "Normal")
  test.eq(#heard, 0, "its first value is not a change")
  test.ok(not save.has("engine.settings.difficulty"), "nothing saved until it changes")
  settings.step("difficulty", 1)
  test.eq(settings.label("difficulty"), "Hard")
  test.eq(save.get("engine.settings.difficulty"), "Hard")
  test.eq(heard[1], "difficulty=Hard")
  test.eq(settings.set("difficulty", "Hard"), true)
  test.eq(#heard, 1, "the same value is not a change")
  test.eq(settings.set("difficulty", "Impossible"), false)

  -- A number: rounded, clamped
  test.eq(settings.add("cameraSpeed", { default = 1, min = 0.2, max = 3, step = 0.1 }), true)
  settings.set("cameraSpeed", 1.5000001)
  test.near(settings.get("cameraSpeed"), 1.5, 1e-9)
  test.eq(settings.label("cameraSpeed"), "1.5")
  settings.set("cameraSpeed", 99)
  test.eq(settings.get("cameraSpeed"), 3)
  test.eq(settings.add("shake", { default = 0.5 }), true)
  test.eq(settings.label("shake"), "50%", "from 0 to 1 it is a share")

  -- An on and off, and the engine's are heard too
  test.eq(settings.add("subtitles", { default = true, title = "Captions", group = "Reading", description = "Speech" }), true)
  settings.step("subtitles")
  test.eq(settings.get("subtitles"), false)
  test.eq(heard[#heard], "subtitles=false")
  settings.step("fxaa")
  -- The engine's options are told as well, first the one that was set, then what changed with it
  test.ok(heard[#heard - 1]:find("^fxaa="), "the one that was set")
  test.eq(heard[#heard], "quality=custom")

  -- What people read
  test.eq(settings.title("cameraSpeed"), "Camera speed")
  test.eq(settings.group("cameraSpeed"), "Game")
  test.eq(settings.title("subtitles"), "Captions")
  test.eq(settings.group("subtitles"), "Reading")
  test.eq(settings.description("subtitles"), "Speech")
  for _, name in ipairs(settings.names()) do
    test.ok(settings.title(name) ~= "", name .. " has a title")
    test.ok(settings.group(name) ~= "", name .. " has a group")
    if name ~= "cameraSpeed" and name ~= "difficulty" and name ~= "shake" then
      test.ok(settings.description(name) ~= "", name .. " says what it does")
    end
  end

  -- Again (the script is read again): the player's choice stays, and nothing is told
  local told = #heard
  test.eq(settings.add("difficulty", { choices = { "Easy", "Normal", "Hard", "Nightmare" }, default = "Easy" }), true)
  test.eq(#settings.names(), count + 4)
  test.eq(settings.get("difficulty"), "Hard")
  test.eq(#settings.choices("difficulty"), 4)
  test.eq(settings.add("difficulty", { choices = { "Calm", "Wild" } }), true)
  test.eq(settings.get("difficulty"), "Calm", "what was chosen is gone: the default")
  test.eq(#heard, told)

  -- Back to its default, and out of the save
  settings.set("difficulty", "Wild")
  settings.reset("difficulty")
  test.eq(settings.get("difficulty"), "Calm")
  test.ok(not save.has("engine.settings.difficulty"))
  test.eq(heard[#heard], "difficulty=Calm")

  -- One added by who hears of a change
  function onSettingChanged(name) if name == "shake" then settings.add("late", { default = false }) end end
  settings.set("shake", 0.75)
  test.ok(settings.has("late"))
  test.eq(settings.get("shake"), 0.75)

  -- What makes no sense
  test.eq(settings.add("msaa", { default = true }), false, "the engine's")
  test.eq(settings.add("two words", { default = true }), false)
  test.eq(settings.add("", { default = true }), false)
  test.eq(settings.add("9lives", { default = true }), false)
  test.eq(settings.add("bad", { default = "text" }), false)
  test.eq(settings.add("bad", { default = 1, min = 2, max = 1 }), false)
  test.eq(settings.add("bad", { default = 0 / 0 }), false)
  test.eq(settings.add("bad", { choices = { "a" }, default = "b" }), false)
  test.eq(settings.add("bad", { choices = { "a" }, default = 2 }), false)
  test.ok(not settings.has("bad"))
  test.eq(settings.add("_", { default = true }), false)
  test.ok(not pcall(settings.add, "bad", { choices = "Easy,Hard" }), "choices is a list")
  test.ok(not pcall(settings.add, "bad", { choices = {} }))
  test.ok(not pcall(settings.add, "bad", { choices = { easy = "Easy" } }))
  test.ok(not pcall(settings.add, "bad", { default = 1, max = "2" }))
  test.ok(not settings.has("bad"))

  -- Titles made from names
  for name, title in pairs({ camera_Speed = "Camera speed", FOVScale = "Fov scale", hud2 = "Hud2", tail_ = "Tail" }) do
    settings.add(name, { default = true })
    test.eq(settings.title(name), title)
  end

  -- A choice that is not on the list any more stays saved, and is back with the list
  settings.set("difficulty", "Wild")
  settings.add("difficulty", { choices = { "Calm" } })
  test.eq(settings.get("difficulty"), "Calm")
  settings.add("difficulty", { choices = { "Calm", "Wild" } })
  test.eq(settings.get("difficulty"), "Wild")
  -- Another kind of option than the one saved: its default
  settings.add("difficulty", { default = true })
  test.eq(settings.get("difficulty"), true)

  -- Who hears of a change may change it again: a floor
  function onSettingChanged(name, value) if name == "cameraSpeed" and value < 1 then settings.set(name, 1) end end
  settings.set("cameraSpeed", 0.5)
  test.eq(settings.get("cameraSpeed"), 1)
  settings.reset()
end)
