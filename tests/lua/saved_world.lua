-- The world a save slot keeps by itself, from Lua: entity.saved, homePosition, engine.spawn's { saved = true } and
-- save.respawn; the fields of `saved = {...}` and onRespawn are in tests/cpp/savedWorldTests.cpp.

local scene = "../tests/fixtures/save_slot_scene.json"
local prefab = "../tests/fixtures/prefabs/lamp.json"

local function load()
  engine.loadScene(scene)
  while engine.isLoadingScene() do wait() end
  wait()
end

test.run(function()
  save.useSlot(1)
  load()
  local chest = engine.find("Chest")
  test.eq(chest.saved, false)
  chest.saved = true
  test.eq(chest.saved, true)
  chest.position = vec3(9, 0, 0)

  local lamp = engine.spawn(prefab, vec3(1, 2, 3), vec3(0, 90, 0), { saved = true })
  local name = lamp.name
  test.eq(lamp.saved, true)
  test.ok(lamp.saveId ~= "", "the slot gives it an id")
  test.eq(engine.spawn(prefab, vec3(5, 0, 0)).saved, false)

  load()
  chest = engine.find("Chest")
  test.near(chest.position.x, 9)
  test.near(chest.homePosition.x, 1)
  test.near(chest.homeRotation.y, 0)
  test.eq(#engine.findAll(name), 1)
  test.near(engine.find(name).position.y, 2)
  test.near(engine.find(name).rotation.y, 90)

  save.respawn() -- a rest leaves alone what does not respawn
  load()
  test.near(engine.find("Chest").position.x, 9)
  test.eq(#engine.findAll(name), 1)
end)
