-- entity:reachWith(hand, target, options), hasReached, setHandGrip, removeHandGrip, fitHandGrip and engine.create's
-- `handGrip` from Lua, on the knight.

test.run(function()
  local model = engine.create("Knight", { model = "models/knight/knight.glb" })
  model:play("Idle")
  local lever = engine.create("Lever", { model = "box", position = vec3(0.3, 0.9, 0.4), scale = vec3(0.1, 0.2, 0.1),
                                         handGrip = { offset = vec3(0, 0.5, 0) } })
  test.eq(lever:has("HandGrip"), true)
  wait(0.1)

  -- an entity (where its grip is), a point, nil
  test.eq(model:hasReached("left"), false)
  model:reachWith("left", lever, { time = 0.2 })
  test.eq(model:hasReached("left"), false, "it takes its time")
  wait(0.4)
  test.eq(model:hasReached("left"), true)
  test.eq(model:hasReached("right"), false)
  model:reachWith("right", vec3(-0.3, 1.0, 0.4), { weight = 1, offset = vec3(0, 0.1, 0), rotation = vec3(0, 45, 0) })
  wait(0.4)
  test.eq(model:hasReached("right"), true)
  model:reachWith("left", nil, { time = 0.1 })
  test.eq(model:hasReached("left"), false)
  model:reachWith("right", vec3(0, 1, 30))
  wait(0.4)
  test.eq(model:hasReached("right"), false, "too far for the arm")

  -- a weapon's grip: what setHandGrip leaves out stays
  local staff = engine.create("Staff", { model = "box", scale = vec3(0.05, 1.5, 0.05), handGrip = true,
                                         socket = { target = model, bone = "handslot.r" } })
  staff:setHandGrip({ offset = vec3(0, 0.2, 0), time = 0.1, freeWindow = "drink" })
  staff:setHandGrip({ hand = "left", weight = 0.8 })
  wait(0.2)
  test.eq(staff:fitHandGrip(), true)
  test.eq(lever:fitHandGrip(), false, "it is on no bone")
  staff:removeHandGrip()
  test.eq(staff:has("HandGrip"), false)
  test.eq(staff:fitHandGrip(), false)
  staff:removeHandGrip()

  -- wrong arguments are errors that say what is wrong
  local function fails(fn, words)
    local ok, message = pcall(fn)
    test.eq(ok, false, words)
    test.ok(tostring(message):find(words, 1, true), tostring(message))
  end
  fails(function() model:reachWith("both", lever) end, "\"left\" or \"right\"")
  fails(function() model:hasReached("") end, "\"left\" or \"right\"")
  fails(function() model:reachWith("left", "the lever") end, "reachWith: the target is")
  fails(function() model:reachWith("left", lever, { time = "soon" }) end, "time")
  fails(function() staff:setHandGrip({ hand = "Left" }) end, "\"left\" or \"right\"")
  fails(function() staff:setHandGrip({ offset = 3 }) end, "offset")
end)
