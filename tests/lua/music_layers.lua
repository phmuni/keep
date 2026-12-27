-- Music in layers and in time from Lua, with the duel's own music. How it sounds is checked from C++
-- (musicLayersTests.cpp); this is the Lua surface.

local MUSIC = "games/duel/music/"

local function refused(text, call, ...)
  local ok, message = pcall(call, ...)
  test.ok(not ok, "an error is due: " .. text)
  test.ok(tostring(message):find(text, 1, true), tostring(message))
end

test.run(function()
  local layers = { drums = { path = MUSIC .. "boss_drums.flac", volume = 0.5 }, choir = MUSIC .. "boss_choir.flac" }
  local fight = sound.pushMusic(MUSIC .. "boss.flac", { bpm = 90, beats = 4, layers = layers })
  test.ok(fight ~= 0)
  local state = sound.musicStack()[1]
  test.near(state.layers.drums, 0.5, 0.001)
  test.eq(state.layers.choir, 0)
  test.eq(state.waiting, false)

  test.eq(sound.setMusicLayer("choir", 1, { time = 0.05 }), true)
  test.eq(sound.setMusicLayer("drums", 0, { time = 0.05, at = "beat", music = fight }), true)
  test.eq(sound.setMusicLayer("flute", 1), false)
  local limit = os.clock() + 20
  repeat
    wait(0)
    state = sound.musicStack()[1]
  until (state.layers.choir == 1 and state.layers.drums == 0) or os.clock() > limit
  test.eq(state.layers.choir, 1)
  test.eq(state.layers.drums, 0)
  test.ok(state.beats > 0)

  local calm = sound.pushMusic(MUSIC .. "boss.flac", { at = "bar", bpm = 90 })
  test.eq(sound.currentMusic(), fight)
  test.eq(sound.musicStack()[2].waiting, true)
  sound.popMusic(calm)
  sound.popMusic(fight, 0.1, "bar")
  test.eq(sound.currentMusic(), fight, "until its bar")
  local victory = sound.playStinger(MUSIC .. "victory.flac", { volume = 0.5, duck = 0.2, at = "now" })
  test.eq(sound.isMusicPlaying(victory), true)
  sound.stopMusic(victory)
  test.eq(sound.isMusicPlaying(victory), false)
  sound.stopMusic(fight)
  test.eq(sound.currentMusic(), 0)

  -- sound.music with the options, and as it was
  local base = sound.music(MUSIC .. "boss.flac", { volume = 0.3, bpm = 90, layers = layers })
  test.near(sound.musicStack()[1].volume, 0.3, 0.001)
  test.eq(sound.musicStack()[1].base, true)
  sound.stopMusic(base)
  sound.music("sounds/music.wav", nil, false)
  test.near(sound.musicStack()[1].volume, 1, 0.001)
  sound.stopMusic()

  test.ok(sound.playVoice("sounds/laser.wav", 0.5) ~= 0)
  test.ok(sound.playVoiceAt("sounds/laser.wav", vec3(0, 0, 0), 1, 1, { occlusion = false }) ~= 0)

  refused("at must be", sound.pushMusic, MUSIC .. "boss.flac", { at = "someday" })
  refused("bpm must be", sound.pushMusic, MUSIC .. "boss.flac", { bpm = "fast" })
  refused("must have names", sound.pushMusic, MUSIC .. "boss.flac", { layers = { MUSIC .. "boss_choir.flac" } })
  refused("choir", sound.pushMusic, MUSIC .. "boss.flac", { layers = { choir = 3 } })
  refused("volume or a table", sound.music, MUSIC .. "boss.flac", "loud")
  refused("occlusion must be", sound.playVoiceAt, "sounds/laser.wav", vec3(0, 0, 0), 1, 1, { occlusion = 1 })
  test.eq(sound.currentMusic(), 0, "nothing of what was refused plays")
end)
