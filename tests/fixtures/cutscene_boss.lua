-- For tests/lua/cutscene.lua: a script whose functions a cutscene calls
function onStart(self)
  game.called = {}
end

function wake(self, with, skipped)
  table.insert(game.called, self.name .. ":" .. with.mood .. ":" .. tostring(with.at.y) .. ":" .. tostring(skipped))
end

function plays(self)
  cutscene.play({ length = 0.2, events = { { type = "shake" } } }, {
    onEnd = function() game.called.owner = true end,
  })
end
