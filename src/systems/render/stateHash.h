#pragma once
// Tells whether what a kept picture shows has changed, by a number for all it depends on

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <type_traits>

inline constexpr uint64_t kHashStart = 1469598103934665603ull;

// Over raw bytes, eight at a time (every caster's matrix goes through here every frame), then a final mix so nearby
// inputs spread over all bits
inline uint64_t hashBytes(const void *data, size_t size, uint64_t hash = kHashStart) {
  const auto *bytes = static_cast<const unsigned char *>(data);
  for (; size > 0; bytes += std::min<size_t>(size, 8), size -= std::min<size_t>(size, 8)) {
    uint64_t word = 0;
    std::memcpy(&word, bytes, std::min<size_t>(size, 8));
    hash = (hash ^ word) * 0x9e3779b97f4a7c15ull;
    hash ^= hash >> 32;
  }
  hash ^= hash >> 33;
  hash *= 0xff51afd7ed558ccdull;
  return hash ^ (hash >> 33);
}
template <typename T> uint64_t hashValue(const T &value, uint64_t hash) {
  static_assert(std::is_trivially_copyable_v<T>);
  return hashBytes(&value, sizeof(value), hash);
}
