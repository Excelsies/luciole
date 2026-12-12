#pragma once

#include "formats/styled_text.h"

#include <optional>

// How the fork's style roles and the external highlighter's eight ANSI colors stand for each other.
namespace luciole {
  // The role of upstream's ANSI slot (0 through 7). Throws std::out_of_range for a slot past 7.
  formats::StyleRole highlighterRole(unsigned slot);

  // The slot that draws the role in the color the Workbench gives it; none for roles drawn in the text color.
  std::optional<unsigned> highlighterSlot(formats::StyleRole role);
} // namespace luciole
