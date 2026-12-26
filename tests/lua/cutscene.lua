-- The cutscene table from Lua: a table in place of a file, its callbacks, the functions of an entity's script, and what
-- it refuses. What the camera shows and skipping are checked in C++ (tests/cpp/cutsceneTests.cpp).

test.run(function()
  local boss = engine.create("Boss", { model = "box", script = "../tests/fixtures/cutscene_boss.lua" })
  camera.lookAt(vec3(0, 0, 10), vec3(0, 0, 0))
  wait(0.1)
  test.eq(cutscene.isPlaying(), false)
  test.near(cutscene.time(), 0)

  local heard = {}
  local options = {
    onEnd = function(skipped) table.insert(heard, "end " .. tostring(skipped)) end,
    onEvent = function(name, with, skipped)
      table.insert(heard, name .. " " .. tostring(with and with[2]) .. " " .. tostring(skipped))
    end,
  }
  local scene = {
    blendOut = 0,
    shots = { { seconds = 0.5, position = vec3(5, 1, 0), look = vec3(0, 1, 0) } },
    events = {
      { at = 0.1, type = "call", name = "opened", with = { 1, "two" } },
      { at = 0.2, type = "call", name = "wake", entity = "Boss", with = { mood = "angry", at = vec3(0, 3, 0) } },
      { at = 0.3, type = "move", entity = "Boss", position = { 0, 2, 0 }, ease = "easeOutQuad" },
      { at = 0.4, type = "effect", saturation = 0.2, shadows = vec3(0.5, 0.5, 1) },
    },
  }
  test.eq(cutscene.play(scene, options), true)
  test.eq(cutscene.isPlaying(), true)
  test.near(cutscene.length(), 0.5)
  wait(0.3)
  test.near(camera.position(), vec3(0, 0, 10), 1e-3, "the game's camera is the game's")
  while cutscene.isPlaying() do
    wait()
  end
  test.near(boss.position, vec3(0, 2, 0))
  test.eq(heard, { "opened two false", "end false" })
  test.eq(game.called, { "Boss:angry:3.0:false" })

  heard = {}
  cutscene.play(scene, options)
  cutscene.skip()
  test.eq(heard, { "opened two true", "end true" })
  test.eq(game.called[2], "Boss:angry:3.0:true")
  heard = {}
  cutscene.play(scene, options)
  cutscene.stop()
  test.eq(heard, {}, "stopped: nobody is told")

  -- A callback of an entity that is gone does not run, and the cutscene goes on
  cutscene.play({ events = { { type = "call", entity = "Boss", name = "plays" } } })
  wait(0.1)
  test.eq(cutscene.isPlaying(), true)
  boss:destroy()
  wait(0.5)
  test.eq(cutscene.isPlaying(), false)
  test.eq(game.called.owner, nil)

  test.eq(cutscene.play("cutscenes/none.json"), false)
  test.ok(not pcall(cutscene.play, {}), "nothing in it")
  local _, message = pcall(cutscene.play, { shots = { { look = vec3(0, 0, 0) } } })
  test.ok(message:find('shot 1 needs a "position"', 1, true), message)
  test.ok(not pcall(cutscene.play, { events = { { type = "call", name = "x", with = print } } }), "no functions in it")
  test.ok(not pcall(cutscene.play, 3))
  test.ok(not pcall(cutscene.play, scene, { onEnd = 3 }))
  test.eq(cutscene.isPlaying(), false)

  -- An error in a callback is reported, and the cutscene goes on to its end
  test.expectError("on purpose")
  local over = false
  cutscene.play({ length = 0.2, events = { { type = "call", name = "x" } } }, {
    onEvent = function() error("on purpose") end,
    onEnd = function() over = true end,
  })
  wait(0.5)
  test.eq(over, true)
end)
