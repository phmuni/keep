// Music in layers and in time: the arithmetic of beats and bars, the reader of a track's files (through a miniaudio
// engine without a device, whose sound is read here and compared frame by frame), and what the music stack does with a
// tempo, layers, stingers and the voices' volume (through the game API, on the null device that plays in real time).

#include "components/audioSource.h"
#include "components/componentJson.h"
#include "components/transform.h"
#include "engine/cutscene.h"
#include "engine/engine.h"
#include "engine/gameEntity.h"
#include "engine/playerSettings.h"
#include "scripting/scriptSystem.h"
#include "systems/audio/audioSystem.h"
#include "systems/audio/musicSource.h"
#include "testing.h"
#include <chrono>
#include <cmath>
#include <fstream>
#include <functional>
#include <memory>
#include <miniaudio.h>
#include <sol/sol.hpp>
#include <string>
#include <thread>
#include <vector>

namespace {
constexpr ma_uint32 kRate = 48000;
constexpr int kFrames = 100000; // the limit of a wait on audio, as in musicStackTests.cpp

AudioSystem &audio(Engine &engine) { return engine.getSystemManager().getSystem<AudioSystem>(); }

// A file of floats whose frame i is value(i) in every channel
std::string wav(const std::string &path, uint64_t frames, const std::function<float(uint64_t)> &value,
                ma_uint32 channels = 1) {
  const ma_encoder_config config = ma_encoder_config_init(ma_encoding_format_wav, ma_format_f32, channels, kRate);
  ma_encoder encoder;
  CHECK_EQ(ma_encoder_init_file(path.c_str(), &config, &encoder), MA_SUCCESS);
  std::vector<float> data(frames * channels);
  for (uint64_t i = 0; i < frames * channels; ++i)
    data[i] = value(i / channels);
  ma_encoder_write_pcm_frames(&encoder, data.data(), frames, nullptr);
  ma_encoder_uninit(&encoder);
  return path;
}
float hash(uint64_t i) { return static_cast<float>((i * 2654435761u >> 7) % 1000) / 2000.0f - 0.25f; }
std::function<float(uint64_t)> always(float value) {
  return [value](uint64_t) { return value; };
}

// An engine whose sound is read by hand
struct Listener {
  ma_engine engine{};
  Listener() {
    ma_engine_config config = ma_engine_config_init();
    config.noDevice = MA_TRUE;
    config.channels = 2;
    config.sampleRate = kRate;
    CHECK_EQ(ma_engine_init(&config, &engine), MA_SUCCESS);
  }
  ~Listener() { ma_engine_uninit(&engine); }
  // The left channel; slow enough for the files to be read from the disk meanwhile
  std::vector<float> hear(uint64_t frames) {
    std::vector<float> left;
    std::vector<float> block(480 * 2);
    while (left.size() < frames) {
      ma_engine_read_pcm_frames(&engine, block.data(), 480, nullptr);
      for (size_t i = 0; i < 480; ++i)
        left.push_back(block[i * 2]);
      std::this_thread::sleep_for(std::chrono::microseconds(1500));
    }
    return left;
  }
};
struct Played {
  std::unique_ptr<MusicSource> music;
  ma_sound sound{};
  Played(Listener &listener, const std::vector<MusicSource::File> &files, const MusicBeat &beat, bool loop = true)
      : music(MusicSource::open(listener.engine, files, beat, loop)) {
    CHECK(music != nullptr);
    CHECK_EQ(ma_sound_init_from_data_source(&listener.engine, music->source(), MA_SOUND_FLAG_NO_SPATIALIZATION, nullptr,
                                            &sound),
             MA_SUCCESS);
    ma_sound_set_looping(&sound, loop);
  }
  ~Played() { ma_sound_uninit(&sound); }
  Played(const Played &) = delete;
  Played &operator=(const Played &) = delete;
};
// The first frame louder than `level`, -1: none
int64_t onset(const std::vector<float> &heard, float level) {
  for (size_t i = 0; i < heard.size(); ++i)
    if (std::fabs(heard[i]) > level)
      return static_cast<int64_t>(i);
  return -1;
}
MusicBeat tempo(float bpm, int beats = 4, float offset = 0.0f) {
  MusicBeat beat;
  beat.bpm = bpm;
  beat.beats = beats;
  beat.offset = offset;
  return beat;
}

std::optional<MusicState> track(Engine &engine, uint32_t handle) {
  for (const MusicState &state : engine.sound().musicStack())
    if (state.handle == handle)
      return state;
  return std::nullopt;
}
// Four seconds, of bars of one second (240 beats a minute)
std::string song(const std::string &name) {
  return wav(testing::tempDir("songs_" + name) + "/" + name + ".wav", kRate * 4ull, hash);
}
MusicOptions inTime(MusicAt at = MusicAt::Now, float fade = 0.1f) {
  MusicOptions options;
  options.beat = tempo(240.0f);
  options.at = at;
  options.fade = fade;
  return options;
}
struct Held {
  uint32_t a = 0, b = 0, c = 0;
  double beats = 0.0;
  std::string path, other;
};
double partOfBar(double beats) { return std::fmod(beats, 4.0); }
} // namespace

TEST_CASE(music_beat_finds_the_next_beat_and_bar) {
  const MusicBeat beat = tempo(120.0f);                          // half a second a beat
  CHECK_EQ(beat.next(0, MusicAt::Bar, 48000.0, 0), uint64_t{0}); // on it already
  CHECK_EQ(beat.next(1, MusicAt::Beat, 48000.0, 0), uint64_t{24000});
  CHECK_EQ(beat.next(1, MusicAt::Bar, 48000.0, 0), uint64_t{96000});
  CHECK_EQ(beat.next(96000, MusicAt::Bar, 48000.0, 0), uint64_t{96000});
  CHECK_EQ(beat.next(96001, MusicAt::Bar, 48000.0, 0), uint64_t{192000});
  CHECK_EQ(beat.next(1, MusicAt::Now, 48000.0, 0), uint64_t{1});
  // The bar at which the file starts over
  CHECK_EQ(beat.next(100000, MusicAt::Bar, 48000.0, 192000), uint64_t{192000});
  // A tempo whose beats fall between frames does not wander: the thousandth is where it should be
  const MusicBeat odd = tempo(97.0f);
  const auto thousandth = static_cast<uint64_t>(std::llround(1000.0 * 44100.0 * 60.0 / 97.0));
  CHECK_EQ(odd.next(thousandth - 5, MusicAt::Beat, 44100.0, 0), thousandth);
  CHECK_EQ(odd.next(thousandth, MusicAt::Beat, 44100.0, 0), thousandth);
}

TEST_CASE(music_beat_counts_from_its_offset_and_refuses_no_tempo) {
  const MusicBeat late = tempo(120.0f, 3, 0.25f);
  CHECK_EQ(late.next(0, MusicAt::Bar, 48000.0, 0), uint64_t{12000});
  CHECK_EQ(late.next(12001, MusicAt::Bar, 48000.0, 0), uint64_t{84000});
  CHECK_EQ(late.next(150000, MusicAt::Bar, 48000.0, 156000), uint64_t{168000}); // the first of the next time around
  CHECK_EQ(late.barStart(5000, 48000.0), uint64_t{0});
  CHECK_EQ(late.barStart(84000, 48000.0), uint64_t{84000});
  CHECK_EQ(late.barStart(83999, 48000.0), uint64_t{12000});
  for (const float bpm : {0.0f, -10.0f, 1e9f, std::nanf(""), INFINITY}) {
    CHECK(!tempo(bpm).known());
    CHECK_EQ(tempo(bpm).next(77, MusicAt::Bar, 48000.0, 0), uint64_t{77});
    CHECK_EQ(tempo(bpm).barStart(77, 48000.0), uint64_t{77});
  }
  CHECK_EQ(tempo(60.0f, 0).next(1, MusicAt::Bar, 48000.0, 0), uint64_t{48000}); // a bar has at least a beat
  CHECK_EQ(tempo(60.0f, 4, std::nanf("")).next(1, MusicAt::Beat, 48000.0, 0), uint64_t{48000});
}

TEST_CASE(music_layers_stay_in_step_through_loops_and_seeks) {
  // Each undoes the other: silence, unless one is a frame ahead
  const std::string dir = testing::tempDir("layers");
  const std::string one = wav(dir + "/one.wav", 70001, hash);
  const std::string other = wav(dir + "/other.wav", 70001, [](uint64_t i) { return -hash(i); }, 2);
  Listener listener;
  Played played(listener, {{one, 1.0f}, {other, 1.0f}}, {});
  ma_sound_start(&played.sound);
  CHECK_EQ(onset(listener.hear(200000), 1e-4f), int64_t{-1}); // starts over twice
  ma_sound_seek_to_pcm_frame(&played.sound, 33333);
  CHECK_EQ(onset(listener.hear(100000), 1e-4f), int64_t{-1});
  played.music->setLayer(1, 0.0f, 0.0f, MusicAt::Now); // (they were being heard)
  CHECK(onset(listener.hear(5000), 0.1f) >= 0);
  CHECK_EQ(played.music->layerVolume(1), 0.0f);
}

TEST_CASE(music_layer_comes_in_on_the_frame_of_the_bar) {
  const std::string dir = testing::tempDir("layer_bar");
  const std::string silent = wav(dir + "/silent.wav", 192000, always(0.0f));
  const std::string loud = wav(dir + "/loud.wav", 192000, always(0.5f));
  Listener listener;
  Played played(listener, {{silent, 1.0f}, {loud, 0.0f}}, tempo(240.0f));
  ma_sound_start(&played.sound);
  std::vector<float> heard = listener.hear(9600);
  CHECK_EQ(onset(heard, 0.0f), int64_t{-1});
  // The track may have waited for the disk at first: where it is tells how far the bar is
  const std::optional<uint64_t> bar = played.music->timeOf(MusicAt::Bar);
  CHECK(bar.has_value());
  played.music->setLayer(1, 1.0f, 0.1f, MusicAt::Bar);
  heard = listener.hear(60000);
  const int64_t begins = onset(heard, 0.0f) + 9600;
  CHECK(bar && std::llabs(begins - static_cast<int64_t>(*bar)) <= 1);
  CHECK_NEAR(heard[static_cast<size_t>(begins - 9600) + 2400], 0.25f, 0.01f); // half of its tenth of a second
  CHECK_NEAR(heard[static_cast<size_t>(begins - 9600) + 6000], 0.5f, 1e-4f);
  // Asked again before it came: only the last counts
  played.music->setLayer(1, 0.0f, 0.0f, MusicAt::Bar);
  played.music->setLayer(1, 1.0f, 0.0f, MusicAt::Bar);
  heard = listener.hear(60000);
  for (size_t i = 0; i < heard.size(); i += 480)
    CHECK_NEAR(heard[i], 0.5f, 1e-4f);
}

TEST_CASE(music_scheduled_at_the_bar_lands_on_it) {
  const std::string dir = testing::tempDir("scheduled");
  const std::string clicks = // a click on every bar
      wav(dir + "/clicks.wav", 192000, [](uint64_t i) { return i % 48000 < 20 ? 0.5f : 0.0f; });
  const std::string next = wav(dir + "/next.wav", 192000, always(-0.25f));
  Listener listener;
  Played first(listener, {{clicks, 1.0f}}, tempo(240.0f)), second(listener, {{next, 1.0f}}, {});
  CHECK(!first.music->timeOf(MusicAt::Bar)); // not playing yet
  ma_sound_start(&first.sound);
  listener.hear(172800); // near the end of its fourth bar: the next is the first of the next time around
  const std::optional<uint64_t> bar = first.music->timeOf(MusicAt::Bar);
  CHECK(bar.has_value());
  if (!bar)
    return;
  const uint64_t begins = ma_engine_get_time_in_pcm_frames(&listener.engine);
  ma_sound_set_start_time_in_pcm_frames(&second.sound, *bar);
  ma_sound_start(&second.sound);
  const std::vector<float> heard = listener.hear(60000);
  const int64_t click = onset(heard, 0.2f), came = static_cast<int64_t>(*bar - begins);
  CHECK(click > 0);
  CHECK(std::llabs(click - came) <= 480); // 10 ms
  CHECK_NEAR(heard[static_cast<size_t>(click) + 2000], -0.25f, 0.01f);
}

TEST_CASE(music_source_files_of_other_kinds_and_missing_ones) {
  const std::string dir = testing::tempDir("kinds");
  const std::string shorter = wav(dir + "/short.wav", 24000, always(0.25f)),
                    stereo = wav(dir + "/stereo.wav", 48000, always(0.25f), 2);
  Listener listener;
  CHECK(MusicSource::open(listener.engine, {{dir + "/none.wav", 1.0f}}, {}, true) == nullptr);
  {
    // A layer that cannot be read is left out, and the track plays
    const std::string text = dir + "/text.wav";
    std::ofstream(text) << "this is no music";
    Played without(listener, {{stereo, 1.0f}, {text, 1.0f}, {dir + "/none.wav", 1.0f}}, {});
    ma_sound_start(&without.sound);
    CHECK_NEAR(listener.hear(24000).back(), 0.25f, 0.001f);
    without.music->report();
  }
  CHECK(MusicSource::open(listener.engine, {}, {}, true) == nullptr);
  // One that ends sooner, without a loop: the rest goes on to its own end, and then the track is over
  Played played(listener, {{shorter, 1.0f}, {stereo, 1.0f}}, {}, false);
  played.music->setLayer(7, 1.0f, 0.0f, MusicAt::Now); // no such layer: nothing
  ma_sound_start(&played.sound);
  const std::vector<float> heard = listener.hear(96000);
  float most = 0.0f;
  size_t both = 0, one = 0;
  for (const float value : heard) {
    most = std::max(most, value);
    both += std::fabs(value - 0.5f) < 0.01f ? 1 : 0;
    one += std::fabs(value - 0.25f) < 0.01f ? 1 : 0;
  }
  CHECK_NEAR(most, 0.5f, 0.001f);
  CHECK_EQ(both, size_t{24000});
  CHECK(one >= 23999 && one <= 24000); // (miniaudio keeps the last frame of any sound to itself)
  CHECK(ma_sound_at_end(&played.sound));
}

TEST_CASE(music_layers_of_other_lengths_start_over_together) {
  const std::string dir = testing::tempDir("lengths");
  const auto first = [](uint64_t i) { return i < 20 ? 0.25f : 0.0f; }; // heard only where each file begins
  Listener listener;
  Played played(listener,
                {{wav(dir + "/track.wav", 48000, first), 1.0f},
                 {wav(dir + "/shorter.wav", 47400, first), 1.0f},
                 {wav(dir + "/longer.wav", 48700, first), 1.0f}},
                {});
  ma_sound_start(&played.sound);
  size_t together = 0, alone = 0;
  const auto hear = [&](uint64_t frames) {
    for (const float value : listener.hear(frames)) {
      together += std::fabs(value - 0.75f) < 0.001f ? 1 : 0;
      alone += value > 0.001f && value < 0.749f ? 1 : 0;
    }
  };
  hear(48000 * 5 + 4800);
  CHECK(together <= 120);                         // six times (the first frame of all may be lost to the start's fade)
  for (int i = 0; i < 200 && together < 119; ++i) // all of them wait, silent, for a disk that is late
    hear(4800);
  CHECK(together >= 119 && together <= 120);
  CHECK(alone <= 1);
  // Past the end of the shorter one: it waits there for the rest
  ma_sound_seek_to_pcm_frame(&played.sound, 47700);
  together = 0;
  hear(24000);
  for (int i = 0; i < 200 && together < 20; ++i)
    hear(4800);
  CHECK_EQ(together, size_t{20});
}

TEST_CASE(music_numbers_that_are_none) {
  MusicBeat far = tempo(120.0f);
  far.offset = 1e30f; // (it counted bars for ever)
  CHECK(far.next(5, MusicAt::Bar, 48000.0, 0) >= uint64_t{48000});
  CHECK_EQ(far.barStart(5, 48000.0), uint64_t{0});
  const std::string file = wav(testing::tempDir("numbers") + "/a.wav", 48000, always(0.25f));
  Listener listener;
  CHECK_EQ(Played(listener, {{file, INFINITY}}, {}).music->layerVolume(0), 0.0f);
  Engine *game = &engine;
  steps.step(0, [=] {
    game->sound().playMusic(song("base"), inTime());
    MusicOptions options = inTime();
    options.fade = std::nanf("");
    const uint32_t handle = game->sound().pushMusic(song("over"), options);
    CHECK_EQ(game->sound().currentMusic(), handle);
  });
  steps.until([=] { return !game->sound().musicStack()[0].playing; }, "a fade of no number ends", kFrames);
}

TEST_CASE(music_held_plays_from_its_bar_as_soon_as_it_is_back) {
  Engine *game = &engine;
  auto h = std::make_shared<Held>();
  steps.step(0, [=] { h->a = game->sound().playMusic(song("base"), inTime()); });
  steps.until([=] { return track(*game, h->a)->beats > 1.5; }, "the base plays", kFrames);
  steps.step(0, [=] { h->b = game->sound().pushMusic(song("over"), inTime()); });
  steps.until([=] { return !track(*game, h->a)->playing; }, "the base is held", kFrames);
  steps.step(0, [=] { CHECK_EQ(track(*game, h->a)->cursor % kRate, uint64_t{0}); }); // it is there already
  steps.until([=] { return partOfBar(track(*game, h->b)->beats) > 1.0; }, "a bar goes on", kFrames);
  steps.step(0, [=] { game->sound().popMusic(h->b, 0.5f, MusicAt::Bar); });
  steps.until([=] { return game->sound().currentMusic() == h->a; }, "the bar", kFrames);
  // Whole at once, and as far into its bar as the time that went by since: the one that leaves says how much
  steps.step(0, [=] { CHECK_EQ(track(*game, h->a)->gain, 1.0f); });
  steps.realTime(150);
  steps.step(0, [=] {
    const auto back = track(*game, h->a), leaves = track(*game, h->b);
    CHECK(back && leaves);
    if (back && leaves)
      CHECK_NEAR(static_cast<float>(partOfBar(back->beats)), static_cast<float>(partOfBar(leaves->beats)), 0.12f);
  });
}

TEST_CASE(music_that_ended_stays_so_when_covered) {
  Engine *game = &engine;
  auto h = std::make_shared<Held>();
  steps.step(0, [=] {
    MusicOptions once = inTime();
    once.loop = false;
    h->a = game->sound().playMusic(wav(testing::tempDir("once") + "/once.wav", kRate / 4, hash), once);
    CHECK(game->sound().isMusicPlaying(h->a));
  });
  steps.until([=] { return !game->sound().isMusicPlaying(h->a); }, "it ends", kFrames);
  steps.step(0, [=] { h->b = game->sound().pushMusic(song("over"), inTime()); });
  steps.until([=] { return !track(*game, h->a)->playing; }, "it is held", kFrames);
  steps.step(0, [=] {
    CHECK(!game->sound().isMusicPlaying(h->a));
    game->sound().stopMusic(h->b);
  });
  steps.realTime(100);
  steps.step(0, [=] { CHECK(!game->sound().isMusicPlaying(h->a)); });
}

TEST_CASE(music_pushed_at_the_last_moment_is_heard_on_a_bar) {
  Engine *game = &engine;
  auto h = std::make_shared<Held>();
  steps.step(0, [=] {
    h->path = song("over");
    h->other = song("layer");
    h->a = game->sound().playMusic(song("base"), inTime());
  });
  steps.until([=] { return partOfBar(track(*game, h->a)->beats) > 3.8; }, "the end of a bar", kFrames);
  steps.step(0, [=] {
    MusicOptions options = inTime(MusicAt::Bar, 1.0f);
    for (int i = 0; i < 6; ++i)
      options.layers.push_back({"layer" + std::to_string(i), h->other, 0.0f});
    h->b = game->sound().pushMusic(h->path, options);
  });
  steps.until([=] { return game->sound().currentMusic() == h->b; }, "a bar", kFrames);
  steps.realTime(150);
  steps.step(0, [=] { // the two are as far into their bars
    CHECK_NEAR(static_cast<float>(partOfBar(track(*game, h->b)->beats)),
               static_cast<float>(partOfBar(track(*game, h->a)->beats)), 0.12f);
  });
}

TEST_CASE(music_waits_settle_when_others_come_between) {
  Engine *game = &engine;
  auto h = std::make_shared<Held>();
  steps.step(0, [=] { h->a = game->sound().playMusic(song("base"), inTime()); });
  steps.until([=] { return track(*game, h->a)->beats > 0.5; }, "the base plays", kFrames);
  steps.step(0, [=] {
    h->b = game->sound().pushMusic(song("over"), inTime(MusicAt::Bar));
    MusicOptions now = inTime();
    now.priority = 5;
    h->c = game->sound().pushMusic(song("third"), now);
    CHECK(!track(*game, h->b)->waiting); // held as any other now
    game->sound().stopMusic(h->b);
  });
  // A pop on the bar, and a track pushed that is to be held under what comes next: it still waits
  steps.until([=] { return track(*game, h->c)->beats > 0.5; }, "the third plays", kFrames);
  steps.step(0, [=] {
    game->sound().stopMusic(h->a);
    MusicOptions under = inTime();
    under.priority = 2;
    h->a = game->sound().pushMusic(song("under"), under);
    game->sound().popMusic(h->c, 0.1f, MusicAt::Bar);
    under.priority = 1;
    game->sound().pushMusic(song("lowest"), under);
    CHECK_EQ(game->sound().currentMusic(), h->c);
  });
  steps.until([=] { return game->sound().currentMusic() == h->a; }, "the bar", kFrames);
}

TEST_CASE(music_push_waits_for_the_bar_and_pop_too) {
  Engine *game = &engine;
  auto h = std::make_shared<Held>();
  steps.step(0, [=] {
    h->a = game->sound().playMusic(song("base"), inTime());
    CHECK_EQ(game->sound().currentMusic(), h->a);
  });
  steps.until([=] { return track(*game, h->a)->beats > 1.0; }, "the base plays", kFrames);
  steps.step(0, [=] {
    h->b = game->sound().pushMusic(song("over"), inTime(MusicAt::Bar));
    CHECK(h->b != 0);
    CHECK_EQ(game->sound().currentMusic(), h->a);
    CHECK(track(*game, h->b)->waiting);
    CHECK_EQ(track(*game, h->b)->cursor, uint64_t{0});
  });
  steps.until(
      [=] {
        h->beats = track(*game, h->a)->beats;
        return game->sound().currentMusic() == h->b;
      },
      "the bar", kFrames);
  steps.step(0, [=] {
    CHECK(partOfBar(h->beats) < 1.0); // (a slow frame may see it a little late)
    CHECK(h->beats >= 4.0);
    CHECK_EQ(track(*game, h->b)->gain, 1.0f); // whole at once
    CHECK(!track(*game, h->b)->waiting);
  });
  steps.until([=] { return !track(*game, h->a)->playing; }, "the base is held", kFrames);
  steps.step(0, [=] {
    CHECK_NEAR(static_cast<float>(partOfBar(track(*game, h->a)->beats)), 0.0f, 0.001f); // at the start of its bar
    CHECK(track(*game, h->a)->beats >= 4.0);
  });
  steps.until([=] { return partOfBar(track(*game, h->b)->beats) > 0.5; }, "a bar begins", kFrames);
  steps.step(0, [=] {
    game->sound().popMusic(h->b, 0.1f, MusicAt::Bar);
    CHECK_EQ(game->sound().currentMusic(), h->b);
  });
  steps.until(
      [=] {
        if (auto state = track(*game, h->b); state && !state->leaving)
          h->beats = state->beats;
        return game->sound().currentMusic() == h->a;
      },
      "the next bar", kFrames);
  steps.step(0, [=] { CHECK(partOfBar(h->beats) > 3.0 || partOfBar(h->beats) < 1.0); });
  steps.until([=] { return !track(*game, h->b); }, "it is gone", kFrames);
}

TEST_CASE(music_that_waits_can_be_called_off_or_overtaken) {
  Engine *game = &engine;
  auto h = std::make_shared<Held>();
  steps.step(0, [=] { h->a = game->sound().playMusic(song("base"), inTime()); });
  // Popped in the moment before the bar, when it is already set to start
  steps.until([=] { return track(*game, h->a)->beats > 1.0; }, "the base plays", kFrames);
  steps.step(0, [=] { h->b = game->sound().pushMusic(song("over"), inTime(MusicAt::Bar)); });
  steps.until([=] { return track(*game, h->b)->playing || game->sound().currentMusic() == h->b; }, "the last tenth",
              kFrames);
  steps.step(0, [=] {
    if (game->sound().currentMusic() == h->a) {
      game->sound().popMusic(h->b);
      CHECK(!track(*game, h->b)); // cut, not faded: nobody heard it
    } else {
      game->sound().popMusic(h->b);
    }
    CHECK_EQ(game->sound().currentMusic(), h->a);
  });
  steps.realTime(300);
  steps.step(0, [=] {
    CHECK_EQ(game->sound().currentMusic(), h->a);
    CHECK_EQ(track(*game, h->a)->gain, 1.0f);
    // One of a higher priority that does not wait goes before one that does
    h->b = game->sound().pushMusic(song("over"), inTime(MusicAt::Bar));
    MusicOptions now = inTime();
    now.priority = 5;
    h->c = game->sound().pushMusic(song("third"), now);
    CHECK_EQ(game->sound().currentMusic(), h->c);
    game->sound().popMusic(h->c);
    CHECK_EQ(game->sound().currentMusic(), h->b); // nothing to wait for any more
    // And one pushed at once does not wait for a pop on the bar
    game->sound().popMusic(h->b, 0.1f, MusicAt::Bar);
    h->c = game->sound().pushMusic(song("third"), inTime());
  });
  steps.step(1, [=] { CHECK_EQ(game->sound().currentMusic(), h->c); });
}

TEST_CASE(music_without_a_tempo_is_not_waited_for) {
  Engine *game = &engine;
  steps.step(0, [=] {
    MusicOptions bar;
    bar.at = MusicAt::Bar;
    const uint32_t first = game->sound().pushMusic(song("first"), bar); // over silence
    CHECK_EQ(game->sound().currentMusic(), first);
    const uint32_t second = game->sound().pushMusic(song("second"), bar);
    CHECK_EQ(game->sound().currentMusic(), second);
    game->sound().popMusic(second, 0.1f, MusicAt::Bar);
    CHECK_EQ(game->sound().currentMusic(), first);
  });
}

TEST_CASE(music_base_is_replaced_on_the_bar) {
  Engine *game = &engine;
  auto h = std::make_shared<Held>();
  steps.step(0, [=] { h->a = game->sound().playMusic(song("base"), inTime()); });
  steps.until([=] { return track(*game, h->a)->beats > 0.5; }, "the base plays", kFrames);
  steps.step(0, [=] {
    h->b = game->sound().playMusic(song("dropped"), inTime(MusicAt::Bar));
    h->c = game->sound().playMusic(song("next"), inTime(MusicAt::Bar)); // instead of that one
    CHECK(!track(*game, h->b));
    CHECK_EQ(game->sound().currentMusic(), h->a);
  });
  steps.until([=] { return game->sound().currentMusic() == h->c; }, "the bar", kFrames);
  steps.until([=] { return !track(*game, h->a); }, "the old base is gone", kFrames);
  steps.step(0, [=] { CHECK_EQ(game->sound().musicStack().size(), size_t{1}); });
}

TEST_CASE(music_that_waits_does_not_come_in_a_pause) {
  Engine *game = &engine;
  auto h = std::make_shared<Held>();
  steps.step(0, [=] { h->a = game->sound().playMusic(song("base"), inTime()); });
  steps.until([=] { return track(*game, h->a)->beats > 1.0; }, "the base plays", kFrames);
  steps.step(0, [=] { h->b = game->sound().pushMusic(song("over"), inTime(MusicAt::Bar)); });
  steps.until([=] { return track(*game, h->b)->playing || game->sound().currentMusic() == h->b; }, "the last tenth",
              kFrames);
  steps.step(0, [=] { game->setToggle(Toggle::Paused, true); });
  steps.realTime(1300); // more than a bar
  steps.step(0, [=] {
    if (track(*game, h->b)->waiting) { // (else the bar came before the pause)
      CHECK_EQ(game->sound().currentMusic(), h->a);
      CHECK_EQ(track(*game, h->b)->cursor, uint64_t{0});
    }
    game->setToggle(Toggle::Paused, false);
  });
  steps.until([=] { return game->sound().currentMusic() == h->b && track(*game, h->b)->cursor > 0; }, "the bar",
              kFrames);
}

TEST_CASE(music_layers_of_the_stack) {
  Engine *game = &engine;
  auto h = std::make_shared<Held>();
  steps.step(0, [=] {
    MusicOptions options = inTime();
    options.layers = {{"choir", song("choir"), 0.0f}, {"drums", song("drums"), 0.5f}, {"lost", "none.wav", 1.0f}};
    h->a = game->sound().pushMusic(song("base"), options);
    CHECK(h->a != 0); // without the layer whose file is not there
    const MusicState state = *track(*game, h->a);
    CHECK_EQ(state.layers.size(), size_t{2});
    CHECK_EQ(state.layers[0].first, std::string("choir"));
    CHECK_EQ(state.layers[1].second, 0.5f);
    CHECK(game->sound().setMusicLayer("choir", 0.8f, 0.1f, MusicAt::Bar));
    CHECK(game->sound().setMusicLayer("drums", 0.0f, 0.0f, MusicAt::Now, h->a));
    CHECK(!game->sound().setMusicLayer("lost", 1.0f));
    CHECK(!game->sound().setMusicLayer("choir", 1.0f, 1.0f, MusicAt::Now, 987654));
  });
  steps.until(
      [=] { return track(*game, h->a)->layers[0].second == 0.8f && track(*game, h->a)->layers[1].second == 0.0f; },
      "the layers change", kFrames);
}

TEST_CASE(music_stinger_lowers_the_music_and_gives_it_back) {
  Engine *game = &engine;
  auto h = std::make_shared<Held>();
  steps.step(0, [=] {
    game->sound().playMusic(song("base"), inTime());
    h->path = wav(testing::tempDir("stinger") + "/stinger.wav", kRate / 2, hash);
    StingerOptions options;
    options.duck = 0.2f;
    h->b = game->sound().playStinger(h->path, options);
    CHECK(h->b != 0);
    CHECK(game->sound().isMusicPlaying(h->b));
    CHECK_EQ(game->sound().playStinger("none.wav"), 0u);
  });
  // A frame longer than the stinger (a slow machine's first ones) sees nothing of it: it is played again
  steps.until(
      [=] {
        if (!game->sound().isMusicPlaying(h->b)) {
          StingerOptions options;
          options.duck = 0.2f;
          h->b = game->sound().playStinger(h->path, options);
        }
        return audio(*game).musicDuck() <= 0.2f;
      },
      "the music goes down", kFrames);
  steps.until([=] { return !game->sound().isMusicPlaying(h->b); }, "the stinger ends", kFrames);
  steps.until([=] { return audio(*game).musicDuck() == 1.0f; }, "the music comes back", kFrames);
  // Stopped, held by a pause, and on the bar
  steps.step(0, [=] {
    h->b = game->sound().playStinger(h->path);
    game->sound().stopMusic(h->b);
    CHECK(!game->sound().isMusicPlaying(h->b));
    StingerOptions options;
    options.at = MusicAt::Bar;
    options.duck = std::nanf(""); // as much as nothing was said
    h->b = game->sound().playStinger(h->path, options);
    game->setToggle(Toggle::Paused, true);
  });
  steps.realTime(1300);
  steps.step(0, [=] {
    CHECK(game->sound().isMusicPlaying(h->b));
    game->setToggle(Toggle::Paused, false);
  });
  steps.until([=] { return !game->sound().isMusicPlaying(h->b); }, "it plays on the bar and ends", kFrames);
}

TEST_CASE(voices_have_a_volume_of_their_own_and_pause_as_effects) {
  Engine *game = &engine;
  auto h = std::make_shared<Held>();
  steps.step(0, [=] {
    game->settings().set("voiceVolume", 0.25);
    CHECK_NEAR(audio(*game).getBusVolume(AudioSystem::Bus::Voice), 0.25f, 1e-6f);
    CHECK_EQ(audio(*game).getBusVolume(AudioSystem::Bus::Effects), 1.0f);
    h->a = game->sound().playVoice("sounds/music.wav");
    h->b = game->sound().playVoiceAt("sounds/music.wav", glm::vec3(0.0f));
    CHECK(h->a != 0 && h->b != 0);
  });
  steps.until([=] { return audio(*game).voiceCursor(h->a) > 0 && audio(*game).voiceCursor(h->b) > 0; }, "they play",
              kFrames);
  steps.step(0, [=] { game->setToggle(Toggle::Paused, true); });
  steps.realTime(80);
  steps.step(0, [=] {
    CHECK(!audio(*game).isBusRunning(AudioSystem::Bus::Voice));
    h->beats = static_cast<double>(audio(*game).voiceCursor(h->a));
  });
  steps.realTime(150);
  steps.step(0, [=] {
    CHECK_EQ(static_cast<double>(audio(*game).voiceCursor(h->a)), h->beats);
    game->setToggle(Toggle::Paused, false);
  });
  steps.until([=] { return static_cast<double>(audio(*game).voiceCursor(h->a)) > h->beats; }, "they go on", kFrames);
}

TEST_CASE(voices_speech_of_an_audio_source_is_kept_and_can_change) {
  AudioSource source;
  CHECK(!nlohmann::json(source)["speech"].get<bool>());
  source.speech = true;
  CHECK(nlohmann::json(source).get<AudioSource>().speech);
  CHECK(!nlohmann::json({{"path", "a.wav"}}).get<AudioSource>().speech); // scenes from before

  Engine *game = &engine;
  auto speaker = std::make_shared<GameEntity>(
      engine.entity(engine.entities().create("Speaker").withSound("sounds/music.wav", true, 1.0f).build()));
  steps.until([=] { return speaker->isAudioPlaying(); }, "it plays", kFrames);
  auto voice = std::make_shared<uint32_t>(0);
  steps.step(2, [=] {
    *voice = game->tryGet<AudioSource>(speaker->id())->voice;
    CHECK(!speaker->audioSpeech());
    speaker->setAudioSpeech(true);
  });
  steps.step(3, [=] {
    CHECK(speaker->audioSpeech());
    CHECK(speaker->isAudioPlaying());                                  // on the other volume now
    CHECK_EQ(game->tryGet<AudioSource>(speaker->id())->voice, *voice); // and not from the start again
    CHECK(audio(*game).isBusRunning(AudioSystem::Bus::Voice));
  });

  std::string error;
  const auto parsed = Cutscene::parse(nlohmann::json::parse(R"({"events": [
      {"at": 0, "type": "sound", "path": "a.wav", "voice": true}, {"at": 1, "type": "sound", "path": "b.wav"}]})"),
                                      error);
  CHECK(parsed && parsed->events[0].voice && !parsed->events[1].voice);
  CHECK(!Cutscene::parse(nlohmann::json::parse(R"({"events": [{"at": 0, "type": "sound", "path": "a", "voice": 1}]})"),
                         error));
}
