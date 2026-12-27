-- Walks in circles through the grass of meadow.json, which bends away from the character (Grass, "Bends under
-- characters")
properties = { speed = 1.3, radius = 2.2 }

function onStart(self)
  self.turned = 0
end

function onUpdate(self, dt)
  self.turned = self.turned + self.speed / self.radius * dt
  local way = vec3(math.cos(self.turned), 0, -math.sin(self.turned))
  self:move(way * self.speed)
  self.rotation = vec3(0, math.deg(math.atan(way.x, way.z)), 0)
end
