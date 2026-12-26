#pragma once

#include "incant/protocol.h"

#include <cstdint>
#include <optional>
#include <vector>

namespace luciole::incant {
  struct TouchedLines;

  // Where the bytes of a text went with one edit. What lies in no stretch is gone, or it is not known where it is. The
  // end of a line counts as a byte, its line break, and so does the end of the text.
  class Moved {
  public:
    struct Stretch {
      static constexpr std::uint32_t kEnd = UINT32_MAX; // to the end of the text
      std::uint32_t first = 0;
      std::uint32_t last = kEnd; // exclusive
      std::int64_t by = 0;
      bool operator==(const Stretch&) const = default;
    };

    // Nothing is known.
    Moved() = default;
    // In order and apart from each other.
    explicit Moved(std::vector<Stretch> stayed) : m_stayed(std::move(stayed)) {}

    // Where a byte is now.
    std::optional<std::uint32_t> of(std::uint32_t byte) const;
    const std::vector<Stretch>& stayed() const noexcept { return m_stayed; }

  private:
    std::vector<Stretch> m_stayed;
  };

  // What there is to know of an edit once it is sent.
  struct EditSent {
    enum class Kind : std::uint8_t {
      Type,   // a bracket, a quote or a line break as a key, for which the engine may do more than put it in
      Insert, // text as it is
      EraseBackward,
      EraseForward,
      Other, // only the engine knows what it changes
    };
    explicit EditSent(const Request& request);

    Kind kind = Kind::Other;
    bool breaks = false;  // puts in a line break
    bool pairs = false;   // a bracket or a quote, which may come with its partner or step over it
    bool indents = false; // as Insert, but only when nothing is selected
  };

  // What the edit between these two answers did, from the rows and selections of both. An edit at the selections is
  // followed to each byte, and that is held against the text of the lines it touched; when something else happened
  // there, only the lines above and below these are known.
  Moved movedBy(const Rows& before, const Rows& after, EditSent edit, const std::optional<TouchedLines>& touched);
} // namespace luciole::incant
