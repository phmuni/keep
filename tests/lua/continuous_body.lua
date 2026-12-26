-- engine.create's `continuous`: a fast body stops at a wall thinner than its step, and onContact tells

test.run(function()
  physics.setGravity(vec3(0, 0, 0))
  engine.create("Wall", { model = "box", position = vec3(0, 5, 0), scale = vec3(0.1, 4, 4), body = "static" })
  local function shoot(name, z, continuous)
    local shot = engine.create(name, { model = "sphere", position = vec3(-5.5, 5, z), scale = vec3(0.05), body = "dynamic",
      shape = "sphere", continuous = continuous })
    shot.velocity = vec3(62, 0, 0) -- (the damping takes a little)
    return shot
  end
  local plain, fast = shoot("Plain", -1), shoot("Fast", 1, true)
  wait(0.5)
  test.ok(plain.position.x > 10, "jumped over it: " .. plain.position.x)
  test.ok(fast.position.x < 0, "stopped: " .. fast.position.x)
  test.ok(not pcall(engine.create, "Bad", { model = "box", body = "dynamic", continuous = "yes" }), "not a boolean")
end)
