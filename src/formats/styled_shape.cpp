#include "formats/styled_shape.h"

#include <algorithm>

namespace luciole::formats {
  namespace {
    bool sameText(const StyledLine& a, const StyledLine& b) { return joinedText(a) == joinedText(b); }

    bool sameBlock(const StyledBlock& a, const StyledBlock& b) {
      return a.kind == b.kind && a.lines.size() == b.lines.size() && std::ranges::equal(a.lines, b.lines, sameText);
    }
  } // namespace

  bool sameLines(const StyledDocument& a, const StyledDocument& b) {
    return std::ranges::equal(a.blocks, b.blocks, sameBlock);
  }
} // namespace luciole::formats
