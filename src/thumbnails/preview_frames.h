#pragma once

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <sys/stat.h>
#include <utility>
#include <vector>

namespace luciole {
  // What ffprobe says about a video file that sampling frames or covers needs.
  struct VideoProbe {
    std::optional<double> duration;
    std::optional<int> cover; // stream index of the best embedded cover
    int coverPacket = 0;      // 1-based position of that cover among the attached pictures, in stream order
    bool av1 = false;         // the first non-cover video stream, the one frame sampling maps
  };

  // The most recent video preview frames, as the PNG the helper made: a preview is a clean picture that never enters
  // the shared disk cache, so selecting the same video again would run the helpers again. A file is the same when its
  // identity, size and both change times are; the cache is tight and holds the small encoded form, not pixels.
  class PreviewFrames {
  public:
    struct Key {
      dev_t device;
      ino_t inode;
      off_t size;
      timespec modified, changed;
      int side;
      bool operator==(const Key& other) const;
    };
    static constexpr std::size_t kFrames = 3, kBytes = 8U * 1024U * 1024U;
    // The key of the file open as `fd`; nullopt when it cannot be read.
    static std::optional<Key> keyOf(int fd, int side);
    std::optional<std::vector<std::uint8_t>> find(const Key& key);
    // Keeps the newest kFrames frames within kBytes; an empty or over-large frame is not kept.
    void add(const Key& key, std::vector<std::uint8_t> png);
    void clear();
    std::size_t bytes() const;
    // The probe of a file, kept apart from the frames so a render that is cancelled still leaves it behind; the key
    // is made with side 0 because the probe does not depend on the size. At most kProbes are kept, newest first.
    static constexpr std::size_t kProbes = 8;
    std::optional<VideoProbe> findProbe(const Key& key);
    void addProbe(const Key& key, const VideoProbe& probe);

  private:
    mutable std::mutex m_mutex;
    std::vector<std::pair<Key, VideoProbe>> m_probes;
    std::vector<std::pair<Key, std::vector<std::uint8_t>>> m_frames;
  };
} // namespace luciole
