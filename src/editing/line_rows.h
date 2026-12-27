#pragma once

#include <cstdint>
#include <vector>

// Where the lines of a text stand below each other when some are hidden and things of any height stand between others.
// Lines have one height, which the caller gives. A look-up takes the logarithm of the number of gaps and hidden
// ranges, and nothing for a text without them.
namespace luciole::editing {
  class LineRows {
  public:
    // Room under a line, in the caller's unit. Under a hidden line there is none.
    struct Gap {
      std::uint32_t line = 0;
      double height = 0;
      bool operator==(const Gap&) const = default;
    };
    struct Range {
      std::uint32_t first = 0;
      std::uint32_t last = 0; // inclusive
      bool operator==(const Range&) const = default;
    };

    // In any order; those under one line add up. A height that is not positive and finite counts as none.
    void setGaps(std::vector<Gap> gaps);
    // In any order; they may overlap. Line 0 is never hidden.
    void setHidden(std::vector<Range> lines);

    bool hidesAny() const noexcept { return !m_hidden.empty(); }
    bool hidden(std::uint32_t line) const;
    // The line itself, or for a hidden one the last shown line above it.
    std::uint32_t shownAt(std::uint32_t line) const;
    // The shown line `by` shown lines further on, or back. It may be past the text's end, which is not known here.
    std::uint32_t step(std::uint32_t line, std::int64_t by) const;

    // From the top of line 0. The line after the last one gives the height of the text. A hidden line has the place of
    // the next shown one.
    double top(std::uint32_t line, double lineHeight) const;
    // The shown line at a height from there. Room under a line belongs to it, and what is above the text to line 0. A
    // height below the text gives a line past it.
    std::uint32_t lineAt(double y, double lineHeight) const;

  private:
    struct Hidden {
      Range lines;
      std::uint32_t before = 0; // hidden lines above it
    };
    struct Placed {
      std::uint32_t row = 0; // the shown lines above the one it is under
      double height = 0;     // of all gaps up to it
    };
    // The first range after a line.
    std::vector<Hidden>::const_iterator after(std::uint32_t line) const;
    // The number of shown lines above a line, and the shown line with so many above it.
    std::uint32_t rowOf(std::uint32_t line) const;
    std::uint32_t lineOf(double row) const;
    void place();

    std::vector<Gap> m_given;
    std::vector<Placed> m_gaps;   // by row
    std::vector<Hidden> m_hidden; // by line, with a shown line between two of them
  };
} // namespace luciole::editing
