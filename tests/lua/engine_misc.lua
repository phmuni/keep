-- engine: the current scene's path, model preloading and fonts

test.run(function()
  test.eq(engine.activeScene(), "", "no scene loaded yet")
  test.eq(engine.isLoadingScene(), false)
  test.eq(engine.developerTools(), true, "on while a game is made")

  -- A model read ahead of time is then created as usual
  engine.preload("models/box/box.obj")
  wait(0.2)
  local crate = engine.create("Crate", { model = "models/box/box.obj" })
  test.ok(crate:has("Model"), "a preloaded model creates an entity with it")

  test.eq(engine.preloadProgress(), 1, "nothing to wait for")
  engine.preload({ "models/sphere/sphere.obj", "nothing.png" }, { loadingScreen = true })
  test.eq(engine.preloadProgress(), 0)
  wait()
  test.eq(engine.preloadProgress(), 1)
  test.eq(pcall(engine.preload, { 3 }), false, "a path is a string")
  test.eq(pcall(engine.preload), false)

  engine.loadScene("scenes/physics.json")
  wait()
  wait(0.5)
  test.eq(engine.isLoadingScene(), false, "the switch is done")
  test.eq(engine.activeScene(), "scenes/physics.json", "the file that was loaded")

  test.eq(ui.loadFont("ui/fonts/LatoLatin-Bold.ttf"), true, "a font that exists")
  test.eq(ui.loadFont("ui/fonts/not_there.ttf", true), false, "a font that cannot be read")
end)
