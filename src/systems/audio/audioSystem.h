#pragma once
// Audio system: plays AudioSource components, one-shot effects and streamed music through miniaudio.
//
// The listener follows the active camera. Effects (sources and one-shots) pause with the game (the pause menu, the
// editor's freeze) and follow the time scale. Music pauses with both too, except that setMusicPausesWithGame(false)
// lets it play through the game's pause menu (the editor's freeze always pauses it). A paused sound resumes where it
// was; the time scale never touches music. Stops, pauses, restarts and volume changes take a few milliseconds of fade,
// so they do not click. Without an audio device every call does nothing.
//
// Music is a stack. The base track (playMusic) is its bottom; pushMusic adds tracks over it, each with a priority. One
// track is audible at a time: the one with the highest priority (the newest of equals), and every other keeps its
// stream paused where it was. When the audible one is popped, or a higher one arrives, the two crossfade (a second by
// default), and a track that was held resumes from where it paused.
//
// A track may have layers: files as long as its own that play along with it, each as loud as it is asked to be
// (setMusicLayer). One whose tempo is given (MusicBeat) can be waited for: a layer, a push, a pop or a stinger comes on
// its next beat or bar. A stinger is a short piece heard over the music, which goes down meanwhile.

#include "foundation/collisionLayers.h"
#include "foundation/ecs/componentManager.h"
#include "foundation/ecs/systemManager.h"
#include "systems/audio/musicBeat.h"
#include <cstdint>
#include <glm/glm.hpp>
#include <memory>
#include <optional>
#include <string>
#include <vector>

// A file that plays along with a track
struct MusicLayer {
  std::string name; // for setMusicLayer
  std::string path; // as long as the track's own file, from the same start
  float volume = 0.0f;
};

// What pushMusic takes
struct MusicOptions {
  float volume = 1.0f;
  bool loop = true;
  // Seconds of the crossfade this push starts, and of the one that returns to the track below when it is popped; unset
  // takes kDefaultMusicFade. Set, it also fades the track in when nothing else plays.
  std::optional<float> fade;
  // The highest priority plays; ties go to the newest. The base track (playMusic) is below every priority.
  int priority = 0;
  std::vector<MusicLayer> layers;
  MusicBeat beat; // its tempo, for what waits for it
  // When it takes over from the track that is heard: on that one's next beat or bar it comes in whole, and the other
  // fades out over `fade`
  MusicAt at = MusicAt::Now;
};
constexpr float kDefaultMusicFade = 1.0f;

// One track of the stack, for tests and tools
struct MusicState {
  uint32_t handle = 0;
  int priority = 0;
  bool base = false;    // playMusic's track
  float gain = 0.0f;    // 0 to 1, how far its crossfade is (1: the audible track); times its own volume when mixed
  bool playing = false; // its stream runs (a track held under another is paused, whatever its gain)
  bool leaving = false; // popped, fading out
  uint64_t cursor = 0;  // PCM frames into its file
  float volume = 1.0f;
  bool waiting = false;                              // for a beat or a bar, to take over
  double beats = 0.0;                                // into its file, from its first bar; 0 when its tempo is not known
  std::vector<std::pair<std::string, float>> layers; // each with its volume, as heard now
};

// What playStinger takes
struct StingerOptions {
  float volume = 1.0f;
  float duck = 0.35f; // the share of its volume the music keeps meanwhile
  MusicAt at = MusicAt::Now;
};

// One spatial voice's occlusion state, for the editor's "Show audio occlusion" debug view
struct AudioOcclusionDebugRay {
  glm::vec3 listener{0.0f};
  glm::vec3 source{0.0f};
  float occlusion = 0.0f;
  std::vector<glm::vec3> hits; // world-space wall hit points (up to 2)
};

class PhysicsSystem;

class AudioSystem : public BaseSystem {
public:
  // What is said (Voice) pauses, slows down and echoes as the effects do, with a volume of its own
  enum class Bus { Effects, Music, Voice };

  explicit AudioSystem(ComponentManager &cm);
  ~AudioSystem() override;

  // Whether the next AudioSystem opens miniaudio's null backend (a device that plays to nowhere, at real speed) rather
  // than the sound card: opening a real device takes ~70 ms, and deterministic runs have nobody to listen. Sounds load,
  // play and end as usual. Before the system is created.
  static void setNullBackend(bool enabled) { s_nullBackend = enabled; }

  bool isAvailable() const;

  // Syncs listener, sources and pause state; frees finished one-shots and sounds of removed sources. Once per frame.
  // `paused`: the game's own pause (the pause menu); `editorFrozen`: the editor holds the game (Pause, editing).
  // Effects pause with either, and at a time scale of 0; music with the editor always, with the game's pause by option.
  void update(SystemManager &systemManager, bool paused, bool editorFrozen, float timeScale);

  // Decodes a sound in the background so its first play does not wait for the file
  void preload(const std::string &path);
  // Fire-and-forget effect; with a position it is placed in the world, without one it plays as is. Returns a handle
  // for stopVoice and friends (0 when nothing plays); handles are never reused, so one that ended is just not found.
  uint32_t playOneShot(const std::string &path, std::optional<glm::vec3> position, float volume, float pitch,
                       bool occlusion = true, Bus bus = Bus::Effects);
  void stopVoice(uint32_t voice);
  void setVoiceVolume(uint32_t voice, float volume);
  bool isVoicePlaying(uint32_t voice) const;
  // Streams from disk as the stack's base track, replacing the one there (the new one is audible at once if nothing
  // is pushed over it, else it waits paused under it). Returns a handle (0 when nothing plays) for the calls below, so
  // one that was replaced by newer music cannot stop that; a call with handle 0 means the audible track.
  uint32_t playMusic(const std::string &path, float volume, bool loop);
  // The same with layers and a tempo. With `at`, it waits for the beat or bar of the base it replaces, which fades out.
  // It has no priority.
  uint32_t playMusic(const std::string &path, const MusicOptions &options);
  // Pushes a track over the stack; it is audible when no other has a higher priority (see MusicOptions). Returns its
  // handle, 0 when it could not play.
  uint32_t pushMusic(const std::string &path, const MusicOptions &options = {});
  // Takes a track off the stack, the base too, with the crossfade (`fade` seconds, else the track's own) to the one
  // below, which resumes where it paused. A handle that is not in the stack does nothing. stopMusic is the same without
  // the fade: a cut.
  void popMusic(uint32_t music, std::optional<float> fade = std::nullopt, MusicAt at = MusicAt::Now);
  void stopMusic(uint32_t music = 0);
  // How loud a layer of a track is to be, over `seconds`; false (and a warning) when the track has none of that name.
  // One of a track that is held changes once it plays.
  bool setMusicLayer(const std::string &layer, float volume, float seconds = 1.0f, MusicAt at = MusicAt::Now,
                     uint32_t music = 0);
  // A short piece over the music, on its volume. Returns a handle for stopMusic and isMusicPlaying (0: nothing plays).
  uint32_t playStinger(const std::string &path, const StingerOptions &options = {});
  void stopStingers();     // of a play session that ends
  float musicDuck() const; // the share of its volume the music has now, for the stingers over it
  // Volume of a track (the one given when it started is its own); applies to the audible one when none is named
  void setMusicVolume(float volume, uint32_t music = 0);
  // True while the track is in the stack and, if it does not loop, has not ended: a track held under another counts
  // (it is paused, not gone). False for a handle that is no longer in the stack.
  bool isMusicPlaying(uint32_t music = 0) const;
  // The handle of the audible track, 0 when none
  uint32_t currentMusic() const;
  // The whole stack, bottom first (by age), then the tracks fading out
  std::vector<MusicState> musicStack() const;

  // Whether music pauses together with the game's own pause, the pause menu (on by default; off: music plays through
  // it). The editor's freeze always pauses music. Takes effect at the next update; music started while paused then
  // waits for the game to resume.
  void setMusicPausesWithGame(bool enabled) { m_musicPausesWithGame = enabled; }
  bool musicPausesWithGame() const { return m_musicPausesWithGame; }

  // Global audio occlusion: when on, walls on the occlusion layers muffle spatial sounds (volume and low-pass filter).
  // Off skips all occlusion raycasts and leaves spatial sounds unmuffled.
  void setOcclusion(bool enabled);
  bool occlusion() const { return m_occlusionEnabled; }
  void setOcclusionLayers(uint32_t mask) { m_occlusionLayers = mask; }
  uint32_t occlusionLayers() const { return m_occlusionLayers; }

  // The reverb the sound effects go through now (ReverbZones around the listener, smoothed): wet 0 is none
  struct Reverb {
    float wet = 0.0f;
    float roomSize = 0.5f;
    float damping = 0.5f;
    float width = 1.0f;
  };
  Reverb reverb() const;

  // Read-only state, for tests and the editor: whether a bus pulls audio from its sounds (false while paused), where a
  // sound is in its file (PCM frames; voice 0 or music 0 means the music playing now), and a voice's current occlusion
  // (0 to 1), low-pass cutoff (Hz, 20000 when unfiltered) and applied volume.
  bool isBusRunning(Bus bus) const;
  uint64_t voiceCursor(uint32_t voice) const;
  uint64_t musicCursor(uint32_t music = 0) const;
  float voiceOcclusion(uint32_t voice) const;
  float voiceCutoff(uint32_t voice) const;
  float voiceVolume(uint32_t voice) const;
  float entityOcclusion(Entity entity) const;
  float entityCutoff(Entity entity) const;
  uint64_t occlusionRayCount() const;
  size_t activeFilterCount() const;
  std::vector<AudioOcclusionDebugRay> occlusionDebugRays() const;

  void setMasterVolume(float volume);
  float getMasterVolume() const;
  void setBusVolume(Bus bus, float volume);
  float getBusVolume(Bus bus) const;
  size_t getVoiceCount() const;

private:
  static inline bool s_nullBackend = false;

  struct Impl;
  std::unique_ptr<Impl> m_impl;
  ComponentManager &m_componentManager;
  const PhysicsSystem *m_physics = nullptr;
  bool m_musicPausesWithGame = true;
  bool m_occlusionEnabled = true;
  uint32_t m_occlusionLayers = CollisionLayers::kAllLayers;
};
