-- engine.setExposure and engine.setColorGrading: only the fields given change, false puts it all back, values are
-- clamped and wrong ones are errors (the pixels are checked by cpp/exposure_* and cpp/grading_*).

test.run(function()
  wait()
  test.eq(engine.exposure().automatic, false, "off by default")
  test.near(engine.exposure().maximum, 2, 1e-6)
  engine.setExposure { automatic = true, maximum = 3 }
  engine.setExposure { compensation = -0.5 }
  local e = engine.exposure()
  test.eq(e.automatic, true, "kept")
  test.near(e.maximum, 3, 1e-6, "kept")
  test.near(e.compensation, -0.5, 1e-6)
  test.near(e.toBright, 3, 1e-6)
  test.ok(engine.find("Sky") ~= nil, "kept in the scene's Skybox")
  engine.setExposure { compensation = 1000, toDark = 0 / 0 }
  test.near(engine.exposure().compensation, 10, 1e-6, "clamped")
  test.near(engine.exposure().toDark, 1, 1e-6, "not a number: the default")
  engine.setExposure(false)
  test.eq(engine.exposure().automatic, false)
  test.near(engine.exposure().compensation, 0, 1e-6)

  test.near(engine.colorGrading().saturation, 1, 1e-6)
  engine.setColorGrading { saturation = 0.5, shadows = vec3(0.8, 0.9, 1.2) }
  engine.setColorGrading { temperature = -0.25 }
  local g = engine.colorGrading()
  test.near(g.saturation, 0.5, 1e-6, "kept")
  test.near(g.shadows.z, 1.2, 1e-6, "kept")
  test.near(g.temperature, -0.25, 1e-6)
  test.near(g.midtones.x, 1, 1e-6)
  wait()
  engine.setColorGrading(false)
  test.near(engine.colorGrading().saturation, 1, 1e-6)
  test.near(engine.colorGrading().shadows.z, 1, 1e-6)

  test.ok(not pcall(engine.setExposure, true), "true says nothing")
  test.ok(not pcall(engine.setExposure, { compensation = "much" }))
  test.ok(not pcall(engine.setColorGrading, 3))
  test.ok(not pcall(engine.setColorGrading, { shadows = 1 }))
  test.near(engine.colorGrading().saturation, 1, 1e-6)
end)
