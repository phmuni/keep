-- entity.grass and engine.setGrassDensity (how it looks is checked by cpp/grass_*)

test.run(function()
  local plain = engine.create("Plain", {})
  test.eq(plain.grass, nil, "none without the component")
  engine.loadScene("../examples/assets/scenes/meadow.json")
  wait()
  while engine.isLoadingScene() do wait() end
  local meadow = engine.find("Meadow")
  test.ok(meadow:has("Grass"))
  test.near(meadow.grass.range, 60, 1e-6)
  test.near(meadow.grass.windDirection, 70, 1e-6)
  test.eq(meadow.grass.bends, true)
  meadow.grass.range = 25
  meadow.grass.wind = 1
  meadow.grass.bladeWidth = 0.02
  meadow.grass.bends = false
  test.near(meadow.grass.range, 25, 1e-6)
  test.near(meadow.grass.wind, 1, 1e-6)
  test.near(meadow.grass.bladeWidth, 0.02, 1e-6)
  test.eq(meadow.grass.bends, false)
  test.ok(not pcall(function() meadow.grass.range = "far" end))
  local kept = meadow.grass
  meadow:destroy()
  wait()
  test.ok(not pcall(function() return kept.range end), "gone with its entity")

  engine.setGrassDensity(0.25)
  test.near(engine.grassDensity(), 0.25, 1e-6)
  engine.setGrassDensity(-3)
  test.eq(engine.grassDensity(), 0)
  test.eq(settings.label("grassDensity"), "Off")
  settings.set("grassDensity", 0.5)
  test.near(engine.grassDensity(), 0.5, 1e-6)
  test.eq(settings.label("grassDensity"), "50%")
  settings.set("grassDensity", 1)
end)
