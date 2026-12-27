-- For the Lua debugger's tests: onUpdate names no global, so nothing in it leads to `factor`
factor = 4
properties = { other = 1 }

function onUpdate(self, dt)
  self.turns = (self.turns or 0) + dt
end
