#pragma once

#include "formats/styled_text.h"

namespace luciole::formats {
  // Whether two documents have the same blocks, each of the same kind with the same lines in the same text: they
  // differ at most in colors, so one stands in for the other on screen.
  bool sameLines(const StyledDocument& a, const StyledDocument& b);
} // namespace luciole::formats
