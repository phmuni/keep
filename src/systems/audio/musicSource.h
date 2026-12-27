#pragma once
// A track of music as miniaudio plays it: one or more files streamed together, its layers, each with a volume of its
// own. They are read by the same reader, as much of each at a time, so they cannot drift apart: while one is still
// being read from the disk, all wait. Layers should be cut alike: the same length, from the same start. Of a track that
// starts over, one that is shorter than its first file is silent until then, and one that is longer is cut there.
//
// A layer comes in or goes at the frame it is asked to, on the next beat or bar if so (see MusicBeat). The audio thread
// reads; everything else is for the main one.

#include "systems/audio/musicBeat.h"
#include <atomic>
#include <cstdint>
#include <memory>
#include <miniaudio.h>
#include <optional>
#include <string>
#include <vector>

class MusicSource {
public:
  struct File {
    std::string path; // on the disk
    float volume = 1.0f;
  };
  // Null when the first of them cannot be opened, with a warning; the others open meanwhile, and one that cannot be is
  // left out (see report). `loop`: it starts over at its end. The sound that plays it has to be told so too.
  static std::unique_ptr<MusicSource> open(ma_engine &engine, const std::vector<File> &files, const MusicBeat &beat,
                                           bool loop);
  ~MusicSource();
  MusicSource(const MusicSource &) = delete;
  MusicSource &operator=(const MusicSource &) = delete;

  ma_data_source *source() { return &m_source; } // for ma_sound_init_from_data_source
  // Warns of layers that turned out not to be there, or not to be as long as the track. Call it now and then.
  void report();
  // Whether all of it is open: until then it would be silent
  bool ready() const;
  // Goes to a frame at once, for a track that is held: what comes next is read from the disk meanwhile, not when it is
  // to be heard. Only while no sound plays from it.
  void goTo(uint64_t frame);
  // It is heard again: what was known of when its beats come is of before
  void resumed() { m_resumed = ma_engine_get_time_in_pcm_frames(&m_engine); }
  const MusicBeat &beat() const { return m_beat; }
  double rate() const { return m_rate; } // frames a second

  // How loud a layer is to be, over `seconds`, from when `at` comes
  void setLayer(size_t layer, float volume, float seconds, MusicAt at);
  float layerVolume(size_t layer) const; // as it is heard now

  // The engine's time (frames) at which its next beat or bar is heard. None while it is not playing, or when it has no
  // more of them.
  std::optional<uint64_t> timeOf(MusicAt at) const;

private:
  struct Source {
    ma_data_source_base base; // first, as miniaudio wants it
    MusicSource *owner = nullptr;
  };
  struct Layer {
    std::unique_ptr<ma_resource_manager_data_source> file;
    std::string path;
    bool reported = false;
    ma_uint32 channels = 0; // 0: not open yet, and so is its length
    bool failed = false;
    uint64_t length = 0; // 0: not known
    uint64_t extra = 0;  // frames past the first file's end, to be thrown away before it goes on
    bool ended = false;
    // A frame read only to know whether there are more; it is the next to be heard
    std::vector<float> kept;
    bool hasKept = false;
    // What was asked for: read again when `version` changes, and odd while it is being written
    std::atomic<uint32_t> version{0};
    std::atomic<float> askedVolume{0.0f}, askedSeconds{0.0f};
    std::atomic<MusicAt> askedAt{MusicAt::Now};
    // The audio thread's
    uint32_t taken = 0;
    float target = 0.0f, step = 0.0f;        // what it goes to, and by how much a frame
    float nextTarget = 0.0f, seconds = 0.0f; // once `waits` is over
    MusicAt waits = MusicAt::Now;
    bool waiting = false;
    std::atomic<float> volume{0.0f}; // now
  };

  MusicSource(ma_engine &engine, const MusicBeat &beat);
  static ma_result read(ma_data_source *source, void *out, ma_uint64 count, ma_uint64 *done);
  static ma_result seek(ma_data_source *source, ma_uint64 frame);
  static ma_result format(ma_data_source *source, ma_format *format, ma_uint32 *channels, ma_uint32 *rate,
                          ma_channel *map, size_t mapSize);
  static ma_result cursor(ma_data_source *source, ma_uint64 *cursor);
  static ma_result length(ma_data_source *source, ma_uint64 *length);
  static ma_result setLooping(ma_data_source *source, ma_bool32 looping);
  static ma_data_source_vtable s_vtable;

  void takeRequests();
  static bool opened(Layer &layer);     // or left out
  bool rests(const Layer &layer) const; // it ended, and waits for the track to start over
  ma_uint64 readyFrames(ma_uint64 most, bool &over);
  void mix(float *out, ma_uint64 count);

  Source m_source;
  ma_engine &m_engine;
  MusicBeat m_beat;
  std::vector<std::unique_ptr<Layer>> m_layers;
  std::vector<float> m_scratch;
  ma_uint32 m_channels = 0;
  double m_rate = 48000.0;
  std::atomic<uint64_t> m_length{0}; // 0: not known
  std::atomic<bool> m_looping{false};
  std::atomic<uint64_t> m_cursor{0};
  std::atomic<uint64_t> m_resumed{0}; // the engine's time
  // Which time of the engine what is read is heard at. The engine reads ahead by less than a block, so the time of a
  // read less what was read before it is at most how far the two are apart, and the largest of them is that.
  uint64_t m_read = 0;
  int64_t m_apart = INT64_MIN;
  // The two of a moment, for the main thread: odd while they are being written
  std::atomic<uint32_t> m_placeVersion{0};
  std::atomic<uint64_t> m_placeTime{0}, m_placeCursor{0};
};
