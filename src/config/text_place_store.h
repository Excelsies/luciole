#pragma once

#include "config/diagnostic.h"
#include "fs/atomic_file.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace luciole {
  // A place in a text: its line and the byte in that line, both from 0.
  struct TextPlace {
    std::uint32_t line = 0;
    std::uint32_t column = 0;
    bool operator==(const TextPlace&) const = default;
  };

  struct TextPlaceEntry {
    std::string uri;
    TextPlace place;
    bool operator==(const TextPlaceEntry&) const = default;
  };

  // Where edited files were left, in text_places.toml, which counts lines and columns from 1; the least recently left
  // file first. Loading skips invalid entries and reports them; an unreadable or unparsable file loads as empty and the
  // next save replaces it. Not thread-safe: use one instance from one thread at a time.
  class TextPlaceStore {
  public:
    static constexpr std::size_t limit = 200;
    // The file stays below this size, under the atomic writer's 256 KiB cap; older entries go first.
    static constexpr std::size_t maxBytes = 240 * 1024;
    explicit TextPlaceStore(std::filesystem::path path);
    static std::filesystem::path pathFromEnvironment();
    void load();
    // Keeps the last `limit` entries, or fewer when they don't fit in `maxBytes`.
    AtomicWriteState save(std::vector<TextPlaceEntry> entries);
    // Forgets all, and the file goes.
    void clear();
    const std::vector<TextPlaceEntry>& entries() const { return m_entries; }
    const ConfigIssues& issues() const { return m_issues; }

  private:
    std::filesystem::path m_path;
    std::vector<TextPlaceEntry> m_entries;
    ConfigIssues m_issues;
  };
} // namespace luciole
