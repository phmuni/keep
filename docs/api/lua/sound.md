<!-- Written by tools/generate_api_docs.py from templates/common/lua/types/engine.lua: edit the comments there, not this file. -->

# sound

Sound effects and music. Paths are relative to assets/.

### `sound.play(path, volume, pitch)`

Plays a sound.

| Argument | Type | |
| --- | --- | --- |
| `path` | `string` |  |
| `volume` | `number` (optional) | Defaults to 1 |
| `pitch` | `number` (optional) | Defaults to 1 |

Returns `integer` handle For sound.stop, sound.setVolume and sound.isPlaying (0: nothing played).

### SoundPlayAtOptions

| Field | Type | |
| --- | --- | --- |
| `occlusion` | `boolean` (optional) | Whether walls muffle this sound (defaults to true) |

### `sound.playAt(path, position, volume, pitch, options)`

Plays a sound from a position in the world.

| Argument | Type | |
| --- | --- | --- |
| `path` | `string` |  |
| `position` | `vec3` |  |
| `volume` | `number` (optional) | Defaults to 1 |
| `pitch` | `number` (optional) | Defaults to 1 (the sound as recorded) |
| `options` | `SoundPlayAtOptions` (optional) |  |

Returns `integer` handle As sound.play returns.

### `sound.playVoice(path, volume, pitch)`

Plays what someone says: as sound.play, but on the player's volume for voices (settings' voiceVolume).

| Argument | Type | |
| --- | --- | --- |
| `path` | `string` |  |
| `volume` | `number` (optional) | Defaults to 1 |
| `pitch` | `number` (optional) | Defaults to 1 |

Returns `integer` handle As sound.play returns.

### `sound.playVoiceAt(path, position, volume, pitch, options)`

Plays what someone says from a position in the world: as sound.playAt, but on the player's volume for voices.

| Argument | Type | |
| --- | --- | --- |
| `path` | `string` |  |
| `position` | `vec3` |  |
| `volume` | `number` (optional) | Defaults to 1 |
| `pitch` | `number` (optional) | Defaults to 1 |
| `options` | `SoundPlayAtOptions` (optional) |  |

Returns `integer` handle As sound.play returns.

### `sound.stop(handle)`

Stops a sound that is playing (nothing for one that ended).

| Argument | Type | |
| --- | --- | --- |
| `handle` | `integer` |  |

### `sound.setVolume(handle, volume)`

Changes the volume of a sound that is playing.

| Argument | Type | |
| --- | --- | --- |
| `handle` | `integer` |  |
| `volume` | `number` |  |

### `sound.isPlaying(handle)`

Whether a sound is still playing.

| Argument | Type | |
| --- | --- | --- |
| `handle` | `integer` |  |

Returns `boolean`.

### `sound.preload(path)`

Reads a sound in the background, so its first play does not wait for the file.

| Argument | Type | |
| --- | --- | --- |
| `path` | `string` |  |

### `sound.music(path, volume, loop)`

Plays music as the base track of the music stack, replacing the base track there (it is audible at once unless a pushed track is over it, and then it waits under it). Started by an entity script, it stops when the entity goes (if it still plays). See sound.pushMusic for tracks over it. With a table instead of the volume it takes the options of sound.pushMusic (but the priority): layers, a tempo, and `at` to wait for the beat or bar of the base it replaces.

| Argument | Type | |
| --- | --- | --- |
| `path` | `string` |  |
| `volume` | `number\|MusicPushOptions` (optional) | Defaults to 1 |
| `loop` | `boolean` (optional) | Defaults to true |

Returns `integer` handle For the music calls below, so a handle of replaced music leaves the newer alone (0: nothing played).

### `sound.stopMusic(handle)`

Stops (cuts, no fade) a track of the music stack: the audible one, or the one of the handle if it is still in the stack. The track below the audible one then fades in.

| Argument | Type | |
| --- | --- | --- |
| `handle` | `integer` (optional) |  |

### `sound.setMusicVolume(volume, handle)`

Changes the volume of the music playing now (or of the music of the handle, if it still plays).

| Argument | Type | |
| --- | --- | --- |
| `volume` | `number` |  |
| `handle` | `integer` (optional) |  |

### `sound.isMusicPlaying(handle)`

Whether the track plays: false once music that does not loop has ended, or for a handle that is no longer in the stack. A track held paused under a higher one still counts. Without a handle, the audible track.

| Argument | Type | |
| --- | --- | --- |
| `handle` | `integer` (optional) |  |

Returns `boolean`.

### MusicPushOptions

| Field | Type | |
| --- | --- | --- |
| `volume` | `number` (optional) | Defaults to 1 |
| `loop` | `boolean` (optional) | Defaults to true |
| `priority` | `integer` (optional) | The highest priority plays; ties go to the newest. Defaults to 0; the base track (sound.music) is below any |
| `fade` | `number` (optional) | Seconds of the crossfade this push starts, and of the one back when it is popped. Defaults to 1; set, it also fades the track in over silence |
| `layers` | `table<string, string\|MusicLayerOptions>` (optional) | Files that play along with it, by the name sound.setMusicLayer takes: as long as the track, from the same start |
| `bpm` | `number` (optional) | Its tempo, in beats a minute: what says "beat" or "bar" waits for it |
| `beats` | `integer` (optional) | Beats of a bar. Defaults to 4 |
| `offset` | `number` (optional) | Seconds into the file where the first bar begins. Defaults to 0 |
| `at` | `"now"\|"beat"\|"bar"` (optional) | When it takes over from the track that is heard: on that one's next beat or bar (if its bpm is known) it comes in whole while the other fades out. Defaults to "now" |

### MusicLayerOptions

| Field | Type | |
| --- | --- | --- |
| `path` | `string` |  |
| `volume` | `number` (optional) | At first. Defaults to 0 |

### `sound.pushMusic(path, options)`

Pushes a music track over the stack and returns a handle. The audible track is the one with the highest priority (the newest of equals); the others stay paused where they were (their position is kept), and the switch crossfades. When the audible track is popped (sound.popMusic, or the entity script that pushed it goes away) the next one fades back in from where it paused; the base track (sound.music) is the bottom of the stack. The music still pauses with the pause menu and the editor's freeze, and the crossfades stand still then. A track with a bpm goes on from the start of the bar it was held in.

```
local fight = sound.pushMusic("music/boss.flac", { bpm = 90, layers = { choir = "music/boss_choir.flac" } })
sound.setMusicLayer("choir", 1, { time = 2, at = "bar" })   -- its second phase
```

| Argument | Type | |
| --- | --- | --- |
| `path` | `string` |  |
| `options` | `MusicPushOptions` (optional) |  |

Returns `integer` handle (0: nothing played).

### `sound.popMusic(handle, fade, at)`

Takes a track off the stack (the base track too) with a crossfade to the one below, which resumes where it paused. A handle that is not in the stack does nothing. sound.stopMusic(handle) removes it without the fade.

| Argument | Type | |
| --- | --- | --- |
| `handle` | `integer` |  |
| `fade` | `number` (optional) | Seconds; defaults to the track's own fade |
| `at` | `"now"\|"beat"\|"bar"` (optional) | Heard until its next beat or bar (if its bpm is known). Defaults to "now" |

### MusicLayerChange

| Field | Type | |
| --- | --- | --- |
| `time` | `number` (optional) | Seconds it takes. Defaults to 1 |
| `at` | `"now"\|"beat"\|"bar"` (optional) | When it begins: on the next beat or bar of the track. Defaults to "now" |
| `music` | `integer` (optional) | The track, by its handle. Defaults to the audible one |

### `sound.setMusicLayer(layer, volume, options)`

Brings a layer of a track in or out (see MusicPushOptions.layers). The layers play in step all the time, the silent ones too, so one comes in where the music is. On a track that is held it happens once it plays.

| Argument | Type | |
| --- | --- | --- |
| `layer` | `string` |  |
| `volume` | `number` |  |
| `options` | `MusicLayerChange` (optional) |  |

Returns `boolean` found False (and a warning) when the track has no layer of that name.

### StingerOptions

| Field | Type | |
| --- | --- | --- |
| `volume` | `number` (optional) | Defaults to 1 |
| `duck` | `number` (optional) | The share of its volume the music keeps meanwhile, 0 to 1. Defaults to 0.35 |
| `at` | `"now"\|"beat"\|"bar"` (optional) | On the next beat or bar of the music that is heard (if its bpm is known). Defaults to "now" |

### `sound.playStinger(path, options)`

Plays a short piece over the music, as when a boss falls; the music goes down until it ends. It plays to its end even if the entity whose script plays it goes away.

| Argument | Type | |
| --- | --- | --- |
| `path` | `string` |  |
| `options` | `StingerOptions` (optional) |  |

Returns `integer` handle For sound.stopMusic and sound.isMusicPlaying (0: nothing played).

### `sound.currentMusic()`

The handle of the audible track (0: none).

Returns `integer`.

### MusicTrack

| Field | Type | |
| --- | --- | --- |
| `handle` | `integer` |  |
| `priority` | `integer` |  |
| `base` | `boolean` | The track of sound.music |
| `gain` | `number` | 0 to 1: how far its crossfade is (1 is the audible track) |
| `playing` | `boolean` | Its stream runs; a track held under another is paused |
| `leaving` | `boolean` | Popped and fading out |
| `waiting` | `boolean` | It waits for a beat or a bar to take over |
| `cursor` | `number` | How far into its file it is, in PCM frames |
| `beats` | `number` | How far it is in beats, from its first bar (0 without a bpm) |
| `layers` | `table<string, number>` | The volume each of its layers has now |
| `volume` | `number` | Its own volume |

### `sound.musicStack()`

The music stack, bottom first, then the tracks fading out.

Returns `MusicTrack[]`.

### `sound.setMusicPausesWithGame(enabled)`

Whether music pauses together with the game's pause menu and resumes where it was. On by default; false lets music play through the pause menu (effects always pause). The editor's Pause always pauses music. The time scale never pauses or bends music.

| Argument | Type | |
| --- | --- | --- |
| `enabled` | `boolean` |  |

### `sound.musicPausesWithGame()`

Whether music pauses together with the game (see setMusicPausesWithGame).

Returns `boolean`.

### `sound.setOcclusion(enabled)`

Enables or disables wall occlusion for spatial sounds globally (on by default). Off skips all occlusion raycasts.

| Argument | Type | |
| --- | --- | --- |
| `enabled` | `boolean` |  |

### `sound.occlusion()`

Whether global audio occlusion is enabled.

Returns `boolean`.

### `sound.setOcclusionLayers(layers)`

Sets which collision layers block spatial sounds (by default every layer). Only static and kinematic non-sensor bodies on these layers muffle sound.

| Argument | Type | |
| --- | --- | --- |
| `layers` | `string[]` |  |

### `sound.occlusionLayers()`

The collision layers currently used for audio occlusion.

Returns `string[]`.

### `sound.reverb()`

The reverb sound effects go through now: the reverb zones around the listener, mixed and smoothed (wet 0 = none).

Returns `{wet: number, roomSize: number, damping: number, width: number}`.
