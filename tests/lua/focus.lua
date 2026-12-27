-- camera.setFocus and camera.focus: a distance, an entity and false, and what they refuse (the pixels are checked by
-- cpp/focus_*). The same words in a cutscene's table.

test.run(function()
  wait()
  test.near(camera.focus().blur, 0, 1e-6, "all sharp by default")
  camera.lookAt(vec3(0, 0, 10), vec3(0, 0, 0))
  camera.setFocus { distance = 6, blur = 0.5 }
  test.near(camera.focus().distance, 6, 1e-6)
  test.near(camera.focus().blur, 0.5, 1e-6)
  camera.setFocus { distance = -5, blur = 9 }
  test.near(camera.focus().blur, 1, 1e-6, "clamped")
  test.near(camera.focus().distance, 0.01, 1e-6, "clamped")

  local boss = engine.create("Boss", { position = vec3(0, 0, 2) })
  camera.setFocus { on = boss, blur = 0.8, time = 0.2 }
  test.near(camera.focus().blur, 1, 0.01, "it goes over")
  wait(0.4)
  test.near(camera.focus().distance, 8, 1e-3)
  test.near(camera.focus().blur, 0.8, 1e-6)
  boss.position = vec3(0, 0, 5)
  wait(0.1)
  test.near(camera.focus().distance, 5, 1e-3, "it follows")
  camera.setFocus { time = 0.2 }
  wait(0.4)
  test.near(camera.focus().blur, 0, 1e-6, "without a blur, sharp again")
  camera.setFocus { distance = 6, blur = 0.5 }
  camera.setFocus(false)
  test.near(camera.focus().blur, 0, 1e-6)

  test.ok(not pcall(camera.setFocus, { blur = 0.5 }), "of what?")
  test.ok(not pcall(camera.setFocus, { on = "Boss", blur = 0.5 }), "an entity, not a name")
  test.ok(not pcall(camera.setFocus, { distance = "far", blur = 0.5 }))
  test.ok(not pcall(camera.setFocus, 3))
  test.ok(not pcall(camera.setFocus))
  test.ok(not pcall(camera.setFocus, true))
  test.near(camera.focus().blur, 0, 1e-6)

  engine.setDepthOfField(false)
  test.eq(engine.depthOfField(), false)
  engine.setDepthOfField(true)

  test.eq(cutscene.play({ shots = {
    { seconds = 0.3, position = vec3(0, 0, 9), look = vec3(0, 0, 0), blur = 1, focus = "Boss" },
    { seconds = 0.3, position = vec3(0, 0, 9), look = vec3(0, 0, 0), blur = 1, focus = 3 },
  } }), true)
  wait(0.1)
  test.near(camera.focus().blur, 0, 1e-6, "the game's camera is the game's")
  cutscene.stop()
  test.ok(not pcall(cutscene.play, { shots = { { position = vec3(0, 0, 9), look = vec3(0, 0, 0), blur = 3 } } }))
end)
