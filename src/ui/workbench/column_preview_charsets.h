#pragma once

#include <cstddef>
#include <deque>
#include <string>
#include <string_view>
#include <utility>

namespace luciole {
  // The encoding the user chose for each text file, by the file's location, for as long as the program runs. It keeps
  // the last kLimit files; a choice for one past that forgets the oldest.
  class ColumnPreviewCharsets {
  public:
    static constexpr std::size_t kLimit = 256;

    // The converter name chosen for `file`, or empty for none.
    std::string_view of(std::string_view file) const;
    // Remembers `charset` for `file`, replacing an earlier choice for it.
    void choose(std::string_view file, std::string_view charset);
    std::size_t size() const noexcept { return m_chosen.size(); }

  private:
    std::deque<std::pair<std::string, std::string>> m_chosen; // oldest first
  };
} // namespace luciole
