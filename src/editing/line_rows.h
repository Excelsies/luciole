#pragma once

#include <cstdint>
#include <vector>

// Where the lines of a text stand below each other when things of any height stand between them. Lines have one height,
// which the caller gives. A look-up takes the logarithm of the number of gaps, and none for a text without them.
namespace luciole::editing {
  class LineRows {
  public:
    // Room under a line, in the caller's unit.
    struct Gap {
      std::uint32_t line = 0;
      double height = 0;
      bool operator==(const Gap&) const = default;
    };

    // In any order; those under one line add up. A height that is not positive and finite counts as none.
    void setGaps(std::vector<Gap> gaps);

    // From the top of line 0. The line after the last one gives the height of the text.
    double top(std::uint32_t line, double lineHeight) const;
    // The line at a height from there. Room under a line belongs to it, and what is above the text to line 0. The
    // text's end is not known here, so a height below it gives a line past it.
    std::uint32_t lineAt(double y, double lineHeight) const;

  private:
    std::vector<Gap> m_gaps; // by line, each with the height of all up to it
  };
} // namespace luciole::editing
