-- Wet places and water with a soft edge from a script: entity:setWetArea and entity:setSoftEdge

test.run(function()
  local leak = engine.create("Leak", { position = vec3(0, 0, 0) })
  leak:setWetArea{ size = vec3(2, 1, 2), amount = 0.8, softness = 0.4 }
  test.ok(leak:has("WetArea"), "the area is on the entity")
  leak:setWetArea()
  test.ok(leak:has("WetArea"), "without options, the default one")
  test.ok(not pcall(function() leak:setWetArea{ amount = 0 / 0 } end), "NaN is refused")
  leak:removeWetArea()
  test.ok(not leak:has("WetArea"), "taken off")

  local pool = engine.create("Pool", { model = "box", position = vec3(3, 0, 0) })
  test.ok(pcall(function() pool:setSoftEdge(0.3) end), "a soft edge")
  test.ok(pcall(function() pool:setSoftEdge(0, 1) end), "and of one part")
end)
