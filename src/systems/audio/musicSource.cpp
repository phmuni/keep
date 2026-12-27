// See musicSource.h.

#include "systems/audio/musicSource.h"

#include "foundation/logger.h"
#include <cstring>

namespace {
constexpr ma_uint32 kFlags = MA_RESOURCE_MANAGER_DATA_SOURCE_FLAG_STREAM | MA_RESOURCE_MANAGER_DATA_SOURCE_FLAG_ASYNC;
constexpr ma_uint32 kMostChannels = MA_MAX_CHANNELS;
constexpr ma_uint64 kBlock = 1024;    // frames mixed at once
constexpr double kRunning = 0.25;     // seconds since it was last read, at most, for it to count as playing
constexpr double kLengthSlack = 0.02; // seconds layers may differ by, as compressed files do
} // namespace

ma_data_source_vtable MusicSource::s_vtable = {
    read, seek, format, cursor, length, setLooping, MA_DATA_SOURCE_SELF_MANAGED_RANGE_AND_LOOP_POINT};

MusicSource::MusicSource(ma_engine &engine, const MusicBeat &beat) : m_engine(engine), m_beat(beat) {
  ma_data_source_config config = ma_data_source_config_init();
  config.vtable = &s_vtable;
  ma_data_source_init(&config, &m_source);
  m_source.owner = this;
}

MusicSource::~MusicSource() {
  for (const std::unique_ptr<Layer> &layer : m_layers)
    if (layer->file)
      ma_resource_manager_data_source_uninit(layer->file.get());
  ma_data_source_uninit(&m_source);
}

std::unique_ptr<MusicSource> MusicSource::open(ma_engine &engine, const std::vector<File> &files, const MusicBeat &beat,
                                               bool loop) {
  std::unique_ptr<MusicSource> music(new MusicSource(engine, beat));
  music->m_looping = loop;
  // Said now, not only once a sound plays it: what is read ahead, up to two seconds, would stop at the end of the file
  const ma_uint32 flags = kFlags | (loop ? static_cast<ma_uint32>(MA_RESOURCE_MANAGER_DATA_SOURCE_FLAG_LOOPING) : 0u);
  for (const File &file : files) {
    auto layer = std::make_unique<Layer>();
    layer->path = file.path;
    layer->file = std::make_unique<ma_resource_manager_data_source>();
    // Only the first is waited for: a file is open once a second or two of the one before it are decoded
    const bool first = music->m_layers.empty();
    const ma_result result = ma_resource_manager_data_source_init(
        ma_engine_get_resource_manager(&engine), file.path.c_str(),
        first ? flags | MA_RESOURCE_MANAGER_DATA_SOURCE_FLAG_WAIT_INIT : flags, nullptr, layer->file.get());
    if (result != MA_SUCCESS) {
      LOG_W("[AudioSystem] Could not load %s: %s", file.path.c_str(), ma_result_description(result));
      if (first)
        return nullptr;
      layer->file.reset();
      layer->failed = layer->reported = true;
    }
    layer->volume = layer->target = file.volume > 0.0f && std::isfinite(file.volume) ? file.volume : 0.0f;
    layer->kept.resize(kMostChannels);
    music->m_layers.push_back(std::move(layer));
    if (!first)
      continue;
    Layer &track = *music->m_layers.front();
    ma_uint32 rate = 0;
    ma_resource_manager_data_source_get_data_format(track.file.get(), nullptr, nullptr, &rate, nullptr, 0);
    if (!opened(track) || track.failed || rate == 0) {
      LOG_W("[AudioSystem] Could not play %s as music", file.path.c_str());
      return nullptr;
    }
    music->m_channels = std::max(track.channels, 2u); // for a layer in stereo over a track that is not
    music->m_rate = rate;
    music->m_length = track.length;
    track.reported = true;
  }
  if (music->m_layers.empty())
    return nullptr;
  music->m_scratch.resize(kBlock * kMostChannels);
  return music;
}

bool MusicSource::opened(Layer &layer) {
  if (layer.channels > 0 || layer.failed)
    return true;
  const ma_result result = ma_resource_manager_data_source_result(layer.file.get());
  if (result == MA_BUSY)
    return false;
  ma_uint32 channels = 0;
  ma_format format = ma_format_unknown;
  ma_uint64 length = 0;
  if (result == MA_SUCCESS) {
    ma_resource_manager_data_source_get_data_format(layer.file.get(), &format, &channels, nullptr, nullptr, 0);
    ma_resource_manager_data_source_get_length_in_pcm_frames(layer.file.get(), &length);
  }
  layer.failed = format != ma_format_f32 || channels == 0 || channels > kMostChannels;
  layer.length = length;
  layer.channels = channels;
  return true;
}

bool MusicSource::ready() const {
  return std::none_of(m_layers.begin(), m_layers.end(), [](const std::unique_ptr<Layer> &layer) {
    return layer->file && ma_resource_manager_data_source_result(layer->file.get()) == MA_BUSY;
  });
}

void MusicSource::report() {
  for (const std::unique_ptr<Layer> &layer : m_layers) {
    if (layer->reported)
      continue;
    const ma_result result = ma_resource_manager_data_source_result(layer->file.get());
    if (result == MA_BUSY)
      continue;
    layer->reported = true;
    ma_uint64 length = 0;
    ma_resource_manager_data_source_get_length_in_pcm_frames(layer->file.get(), &length);
    if (result != MA_SUCCESS)
      LOG_W("[AudioSystem] Could not load %s: %s", layer->path.c_str(), ma_result_description(result));
    else if (length > 0 && m_length > 0 &&
             std::abs(static_cast<double>(length) - static_cast<double>(m_length)) > kLengthSlack * m_rate)
      LOG_W("[AudioSystem] %s is not as long as %s: layers of a track should be cut alike. It is silent, or cut, where "
            "the track starts over",
            layer->path.c_str(), m_layers.front()->path.c_str());
  }
}

void MusicSource::setLayer(size_t layer, float volume, float seconds, MusicAt at) {
  if (layer >= m_layers.size())
    return;
  Layer &asked = *m_layers[layer];
  asked.version.fetch_add(1, std::memory_order_acq_rel);
  asked.askedVolume = volume > 0.0f && std::isfinite(volume) ? volume : 0.0f;
  asked.askedSeconds = seconds > 0.0f && std::isfinite(seconds) ? seconds : 0.0f;
  asked.askedAt = at;
  asked.version.fetch_add(1, std::memory_order_release);
}

float MusicSource::layerVolume(size_t layer) const {
  return layer < m_layers.size() ? m_layers[layer]->volume.load(std::memory_order_relaxed) : 0.0f;
}

std::optional<uint64_t> MusicSource::timeOf(MusicAt at) const {
  uint64_t time = 0, place = 0;
  uint32_t version = 0;
  do {
    version = m_placeVersion.load(std::memory_order_acquire);
    time = m_placeTime.load(std::memory_order_acquire);
    place = m_placeCursor.load(std::memory_order_acquire);
  } while ((version & 1u) != 0 || version != m_placeVersion.load(std::memory_order_acquire));
  const uint64_t now = ma_engine_get_time_in_pcm_frames(&m_engine);
  if (version == 0 || time <= m_resumed || time + static_cast<uint64_t>(kRunning * m_rate) < now)
    return std::nullopt;
  const uint64_t length = m_length, frame = m_beat.next(place, at, m_rate, m_looping ? length : 0);
  if (!m_looping && length > 0 && frame >= length)
    return std::nullopt;
  return time + (frame - place);
}

void MusicSource::goTo(uint64_t frame) {
  seek(&m_source, frame);
  m_apart = INT64_MIN;
}

bool MusicSource::rests(const Layer &layer) const {
  return m_looping && m_length > 0 && layer.length > 0 && m_cursor >= layer.length;
}

ma_result MusicSource::seek(ma_data_source *source, ma_uint64 frame) {
  MusicSource &music = *reinterpret_cast<Source *>(source)->owner;
  ma_result result = MA_SUCCESS;
  for (const std::unique_ptr<Layer> &layer : music.m_layers) {
    if (!layer->file)
      continue;
    opened(*layer);
    const bool past = music.m_looping && layer->length > 0 && frame >= layer->length;
    const ma_result one = ma_resource_manager_data_source_seek_to_pcm_frame(layer->file.get(), past ? 0 : frame);
    layer->ended = layer->hasKept = false;
    layer->extra = 0;
    if (one != MA_SUCCESS && !layer->failed)
      result = one;
  }
  music.m_cursor = frame;
  return result;
}

ma_result MusicSource::format(ma_data_source *source, ma_format *format, ma_uint32 *channels, ma_uint32 *rate,
                              ma_channel *map, size_t mapSize) {
  const MusicSource &music = *reinterpret_cast<Source *>(source)->owner;
  if (format)
    *format = ma_format_f32;
  if (channels)
    *channels = music.m_channels;
  if (rate)
    *rate = static_cast<ma_uint32>(music.m_rate);
  if (map)
    ma_channel_map_init_standard(ma_standard_channel_map_default, map, mapSize, music.m_channels);
  return MA_SUCCESS;
}

ma_result MusicSource::cursor(ma_data_source *source, ma_uint64 *cursor) {
  *cursor = reinterpret_cast<Source *>(source)->owner->m_cursor.load(std::memory_order_relaxed);
  return MA_SUCCESS;
}

ma_result MusicSource::length(ma_data_source *source, ma_uint64 *length) {
  *length = reinterpret_cast<Source *>(source)->owner->m_length.load(std::memory_order_relaxed);
  return *length > 0 ? MA_SUCCESS : MA_NOT_IMPLEMENTED;
}

ma_result MusicSource::setLooping(ma_data_source *source, ma_bool32 looping) {
  MusicSource &music = *reinterpret_cast<Source *>(source)->owner;
  music.m_looping = looping != MA_FALSE;
  for (const std::unique_ptr<Layer> &layer : music.m_layers)
    if (layer->file)
      ma_resource_manager_data_source_set_looping(layer->file.get(), looping);
  return MA_SUCCESS;
}

void MusicSource::takeRequests() {
  for (const std::unique_ptr<Layer> &held : m_layers) {
    Layer &layer = *held;
    const uint32_t version = layer.version.load(std::memory_order_acquire);
    if (version == layer.taken || (version & 1u) != 0)
      continue;
    const float volume = layer.askedVolume, seconds = layer.askedSeconds;
    const MusicAt at = layer.askedAt;
    if (layer.version.load(std::memory_order_acquire) != version)
      continue; // being asked again: next time
    layer.taken = version;
    layer.nextTarget = volume;
    layer.seconds = seconds;
    layer.waits = at;
    layer.waiting = true;
  }
}

// How many frames all of them have, up to `most`. `over`: none has any more, ever.
ma_uint64 MusicSource::readyFrames(ma_uint64 most, bool &over) {
  over = true;
  for (const std::unique_ptr<Layer> &layer : m_layers) {
    if (!opened(*layer)) {
      over = false;
      return 0;
    }
    if (layer->ended || layer->failed)
      continue;
    if (rests(*layer)) {
      over = false;
      continue;
    }
    while (layer->extra > 0) {
      ma_uint64 there = 0, thrown = 0;
      ma_resource_manager_data_source_get_available_frames(layer->file.get(), &there);
      ma_resource_manager_data_source_read_pcm_frames(layer->file.get(), nullptr,
                                                      std::min<ma_uint64>(there, layer->extra), &thrown);
      if (thrown == 0) { // not read from the disk yet
        over = false;
        return 0;
      }
      layer->extra -= thrown;
    }
    // (what is said to be there may not be readable yet, after a seek, or be the end: only a read tells)
    if (!layer->hasKept) {
      ma_uint64 one = 0;
      const ma_result result =
          ma_resource_manager_data_source_read_pcm_frames(layer->file.get(), layer->kept.data(), 1, &one);
      layer->hasKept = one > 0;
      if (result == MA_AT_END && one == 0 && !m_looping) {
        layer->ended = true;
        continue;
      }
    }
    ma_uint64 ready = 0;
    if (layer->hasKept) {
      ma_resource_manager_data_source_get_available_frames(layer->file.get(), &ready);
      ++ready;
    }
    over = false;
    most = std::min(most, ready);
  }
  return over ? 0 : most;
}

void MusicSource::mix(float *out, ma_uint64 count) {
  if (out)
    std::memset(out, 0, sizeof(float) * count * m_channels);
  for (const std::unique_ptr<Layer> &held : m_layers) {
    Layer &layer = *held;
    if (layer.ended || layer.failed || rests(layer))
      continue;
    float volume = layer.volume.load(std::memory_order_relaxed);
    const bool silent = !out || (volume == 0.0f && layer.target == 0.0f);
    const ma_uint32 own = layer.channels;
    ma_uint64 done = 0;
    const ma_uint64 first = layer.hasKept ? 1 : 0;
    if (first > 0)
      std::copy_n(layer.kept.begin(), own, m_scratch.begin());
    layer.hasKept = false;
    if (count > first)
      ma_resource_manager_data_source_read_pcm_frames(
          layer.file.get(), silent ? nullptr : m_scratch.data() + first * own, count - first, &done);
    done += first;
    if (silent)
      continue;
    for (ma_uint64 i = 0; i < done; ++i) {
      if (volume != layer.target)
        volume = volume < layer.target ? std::min(volume + layer.step, layer.target)
                                       : std::max(volume - layer.step, layer.target);
      for (ma_uint32 c = 0; c < m_channels; ++c)
        if (own == 1 || c < own)
          out[i * m_channels + c] += m_scratch[i * own + (own == 1 ? 0 : c)] * volume;
    }
    layer.volume.store(volume, std::memory_order_relaxed);
  }
}

ma_result MusicSource::read(ma_data_source *source, void *out, ma_uint64 count, ma_uint64 *done) {
  MusicSource &music = *reinterpret_cast<Source *>(source)->owner;
  const auto time = static_cast<int64_t>(ma_engine_get_time_in_pcm_frames(&music.m_engine));
  music.m_apart = std::max(music.m_apart, time - static_cast<int64_t>(music.m_read));
  music.takeRequests();
  *done = 0;
  bool over = false;
  while (*done < count) {
    ma_uint64 frames = music.readyFrames(std::min(count - *done, kBlock), over);
    if (frames == 0)
      break;
    const uint64_t place = music.m_cursor, length = music.m_looping ? music.m_length.load() : 0;
    for (const std::unique_ptr<Layer> &held : music.m_layers) {
      Layer &layer = *held;
      if (!layer.waiting)
        continue;
      const uint64_t wait = music.m_beat.next(place, layer.waits, music.m_rate, length) - place;
      if (wait > 0) {
        frames = std::min<ma_uint64>(frames, wait);
        continue;
      }
      layer.waiting = false;
      layer.target = layer.nextTarget;
      // (a step would be heard as a click)
      const float span = std::max(layer.seconds, 0.01f) * static_cast<float>(music.m_rate);
      layer.step = std::max(std::abs(layer.target - layer.volume.load()) / span, 1e-9f);
    }
    if (length > 0) {
      frames = std::min<ma_uint64>(frames, length > place ? length - place : 1);
      for (const std::unique_ptr<Layer> &layer : music.m_layers)
        if (layer->length > place)
          frames = std::min<ma_uint64>(frames, layer->length - place);
    }
    music.mix(out ? static_cast<float *>(out) + *done * music.m_channels : nullptr, frames);
    *done += frames;
    const uint64_t next = place + frames;
    if (length > 0 && next >= length) { // over again
      for (const std::unique_ptr<Layer> &layer : music.m_layers)
        layer->extra = layer->length > length ? layer->length - length : 0;
      music.m_cursor = next - length;
    } else {
      music.m_cursor = next;
    }
  }
  music.m_read += *done;
  if (*done > 0) {
    music.m_placeVersion.fetch_add(1, std::memory_order_acq_rel);
    music.m_placeTime.store(static_cast<uint64_t>(music.m_apart + static_cast<int64_t>(music.m_read)));
    music.m_placeCursor.store(music.m_cursor);
    music.m_placeVersion.fetch_add(1, std::memory_order_release);
    return MA_SUCCESS;
  }
  return over ? MA_AT_END : MA_BUSY;
}
