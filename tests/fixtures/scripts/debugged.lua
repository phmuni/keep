-- The Lua debugger's tests stop in this file, at the lines whose end names them
local speed = 3 --@top
local Guard = setmetatable({ name = "Guard", tags = { "tall", "slow" } }, { __index = { legs = 2 } })

local calls = 0
local function bump()
  calls = calls + 1
  return calls
end

local function add(a, b)
  local sum = a + b --@add

  return sum --@return
end

function onStart(self)
  self.target = vec3(1, 2, 3)
  self.frames = 0
  self.waits = self:run(function()
    local patience = 1000
    wait(patience) --@waiting
  end)
end

function onUpdate(self, dt)
  local count = self.frames --@update
  local total = add(count, speed) --@call
  self.frames = count + 1 --@after
  self.total = total --@last
  if self.fails then
    local enemy = Guard
    pcall(error, "caught by the script")
    error("broken on purpose") --@error
  end
  if self.failsLater then
    self.failsLater = nil
    self:run(function()
      local inside = 5
      wait(0)
      error("broken in a coroutine " .. inside) --@routine
    end)
  end
  if self.failsTimer then
    self.failsTimer = nil
    time.after(0, function()
      error("broken in a timer") --@timer
    end)
  end
  if self.never then bump(calls) end
  while self.spins do
    self.turns = (self.turns or 0) + 1 --@spin
  end
end
