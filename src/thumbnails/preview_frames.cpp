#include "thumbnails/preview_frames.h"

#include <algorithm>

bool luciole::PreviewFrames::Key::operator==(const Key& other) const {
  return device == other.device
      && inode == other.inode
      && size == other.size
      && modified.tv_sec == other.modified.tv_sec
      && modified.tv_nsec == other.modified.tv_nsec
      && changed.tv_sec == other.changed.tv_sec
      && changed.tv_nsec == other.changed.tv_nsec
      && side == other.side;
}

std::optional<luciole::PreviewFrames::Key> luciole::PreviewFrames::keyOf(int fd, int side) {
  struct stat info{};
  if (::fstat(fd, &info) < 0) {
    return std::nullopt;
  }
  return Key{info.st_dev, info.st_ino, info.st_size, info.st_mtim, info.st_ctim, side};
}

std::optional<std::vector<std::uint8_t>> luciole::PreviewFrames::find(const Key& key) {
  const std::scoped_lock lock(m_mutex);
  for (auto it = m_frames.begin(); it != m_frames.end(); ++it) {
    if (it->first == key) {
      std::rotate(m_frames.begin(), it, it + 1); // most recent first
      return m_frames.front().second;
    }
  }
  return std::nullopt;
}

void luciole::PreviewFrames::add(const Key& key, std::vector<std::uint8_t> png) {
  if (png.empty() || png.size() > kBytes) {
    return;
  }
  const std::scoped_lock lock(m_mutex);
  std::erase_if(m_frames, [&](const auto& frame) { return frame.first == key; });
  m_frames.insert(m_frames.begin(), {key, std::move(png)});
  std::size_t total = 0;
  for (std::size_t i = 0; i < m_frames.size(); ++i) {
    total += m_frames[i].second.size();
    if (i >= kFrames || total > kBytes) {
      m_frames.resize(i);
      break;
    }
  }
}

void luciole::PreviewFrames::clear() {
  const std::scoped_lock lock(m_mutex);
  m_frames.clear();
  m_probes.clear();
}

std::optional<luciole::VideoProbe> luciole::PreviewFrames::findProbe(const Key& key) {
  const std::scoped_lock lock(m_mutex);
  for (const auto& entry : m_probes) {
    if (entry.first == key) {
      return entry.second;
    }
  }
  return std::nullopt;
}

void luciole::PreviewFrames::addProbe(const Key& key, const VideoProbe& probe) {
  const std::scoped_lock lock(m_mutex);
  std::erase_if(m_probes, [&](const auto& entry) { return entry.first == key; });
  m_probes.insert(m_probes.begin(), {key, probe});
  if (m_probes.size() > kProbes) {
    m_probes.resize(kProbes);
  }
}

std::size_t luciole::PreviewFrames::bytes() const {
  const std::scoped_lock lock(m_mutex);
  std::size_t total = 0;
  for (const auto& frame : m_frames) {
    total += frame.second.size();
  }
  return total;
}
