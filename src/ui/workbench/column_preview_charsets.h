#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <string_view>

namespace luciole {
  // What the listing says of a file's contents: the choice made for the file as it was is not the file replaced.
  struct ColumnPreviewFileStamp {
    std::optional<std::uint64_t> size = std::nullopt;
    std::optional<std::uint64_t> modified = std::nullopt; // seconds since the epoch
    // What a local listing adds: the file's identity and its time to the nanosecond, none where it lists neither.
    std::optional<std::uint64_t> inode = std::nullopt;
    std::optional<std::uint32_t> modifiedNanoseconds = std::nullopt;
    std::optional<std::uint64_t> device = std::nullopt;
    bool operator==(const ColumnPreviewFileStamp&) const = default;
  };

  // The encoding the user chose for each text file, by the file's location, for as long as the program runs. A choice
  // holds only for the file's size and time it was made at. It keeps the last kLimit files; a choice for one past
  // that forgets the oldest.
  class ColumnPreviewCharsets {
  public:
    static constexpr std::size_t kLimit = 256;

    // The converter name chosen for `file` as it is now, or empty for none, or for a file that has changed since.
    std::string_view of(std::string_view file, const ColumnPreviewFileStamp& stamp) const;
    // Remembers `charset` for `file` as it is now, replacing an earlier choice for it; an empty `charset` forgets.
    void choose(std::string_view file, const ColumnPreviewFileStamp& stamp, std::string_view charset);
    std::size_t size() const noexcept { return m_chosen.size(); }

  private:
    struct Choice {
      std::string file;
      ColumnPreviewFileStamp stamp;
      std::string charset;
    };
    std::deque<Choice> m_chosen; // oldest first
  };
} // namespace luciole
