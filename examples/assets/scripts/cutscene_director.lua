-- Plays the entrance of the guardian a second after the scene starts, and again with E. Enter, Space or the gamepad's
-- south button skip it: the gate is open and the guardian up either way.

local function enter(self)
  engine.setToggle("freeCamera", false) -- the scene viewer's: a cutscene leaves the view to it, as a game does
  engine.find("Gate").position = self.gate
  cutscene.play("cutscenes/guardian.json", {
    onEvent = function(name, _, skipped)
      print(name .. (skipped and " (skipped)" or ""))
    end,
    onEnd = function(skipped)
      print((skipped and "skipped" or "over") .. ": press E to see it again")
      self.flying = time.after(1.1, function() engine.setToggle("freeCamera", true) end) -- once the view is back
    end,
  })
end

function onStart(self)
  self.gate = engine.find("Gate").position
  time.after(1, function() enter(self) end)
end

function onUpdate(self)
  if input.keyPressed("E") and not cutscene.isPlaying() then
    time.cancel(self.flying or 0)
    enter(self)
  end
end
