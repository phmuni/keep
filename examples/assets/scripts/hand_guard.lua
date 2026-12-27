-- The guard of hands.json: he walks to the lever, pulls it with his left hand and walks back to his post.
-- The spear stays in his right hand, and whenever his left has nothing else to do it goes back to the spear by itself
-- (the spear's Hand Grip component). The clips are the knight's own, made for one hand.

local SPEED = 1.1

local function walkTo(self, x)
  local distance = math.abs(x - self.position.x)
  self.model:play("Walking_A", { fade = 0.2 })
  self.rotation = vec3(0, x > self.position.x and 90 or -90, 0)
  tween.to(self, "position", vec3(x, self.position.y, self.position.z), distance / SPEED)
  wait(distance / SPEED)
  self.rotation = vec3(0, 0, 0)
  self.model:play("Idle", { fade = 0.25 })
end

function onStart(self)
  self.model = engine.find("Guard Model")
  self.lever = engine.find("Lever")
  self.lamp = engine.find("Lamp")
  -- Both hands on the spear: the right one brings it in front of him, the left one follows it there
  self.model:reachWith("right", engine.find("Spear Stance"), { time = 0 })
  self.post = self.position.x
  self:run(function()
    local on = false
    while true do
      wait(1.6)
      walkTo(self, self.lever.position.x - 0.3)
      self.model:reachWith("left", self.lever, { time = 0.35 })
      while not self.model:hasReached("left") do wait() end
      on = not on
      tween.to(self.lever, "rotation", vec3(on and 30 or -30, 0, 0), 0.6, "easeInOutQuad") -- the hand goes with it
      wait(0.6)
      self.lamp:setEmission(vec3(1.0, 0.75, 0.35), on and 3 or 0)
      wait(0.3)
      self.model:reachWith("left", nil, { time = 0.35 })
      wait(0.4)
      walkTo(self, self.post)
    end
  end)
end
