#pragma once

#include "incant/edited_text.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

namespace luciole::incant {
  // Bytes [start, end) of a text.
  struct Stretch {
    std::uint32_t start = 0;
    std::uint32_t end = 0;
    bool operator==(const Stretch&) const = default;
  };
  using StretchesHandler = std::move_only_function<void(std::optional<std::vector<Stretch>> stretches)>;

  // Asks where these lines stand, each range from the first line's start to before the last one's line break. A range
  // without lines is the place before its first line, and at the text's end that is the end. `done` gets none when a
  // range is not in the text, or when the text was edited or closed before all was known. Nothing is called once the
  // text is gone. A long list takes several questions.
  void askStretches(EditedText& text, std::vector<request::LineRange> lines, StretchesHandler done);
} // namespace luciole::incant
