#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <utility>
#include <vector>

// Which row of a view of changes shows what: an older and a newer text, one below the other or beside each other, with
// long unchanged stretches folded to one row. It knows line numbers only, neither the texts nor how a row is drawn, and
// what it holds grows with the number of changes, not with the texts.
namespace luciole::editing {
  enum class DiffSide : std::uint8_t { Older, Newer };
  enum class DiffChangeKind : std::uint8_t { Text, Blanks, LineBreaks };

  // Lines of the older text that became lines of the newer one.
  struct DiffChange {
    std::uint32_t olderFirst = 0;
    std::uint32_t olderCount = 0;
    std::uint32_t newerFirst = 0;
    std::uint32_t newerCount = 0;
    DiffChangeKind kind = DiffChangeKind::Text;
    std::uint32_t first(DiffSide side) const { return side == DiffSide::Older ? olderFirst : newerFirst; }
    std::uint32_t count(DiffSide side) const { return side == DiffSide::Older ? olderCount : newerCount; }
    bool operator==(const DiffChange&) const = default;
  };

  enum class DiffRowKind : std::uint8_t {
    Same,    // a line of both texts
    Removed, // a line of the older text only
    Added,   // a line of the newer text only
    Paired,  // side by side: changed lines of both, or one of them beside a blank
    Fold,    // stands for `hidden` unchanged lines from `older` and `newer` on
  };

  struct DiffRow {
    DiffRowKind kind = DiffRowKind::Same;
    std::optional<std::uint32_t> older;
    std::optional<std::uint32_t> newer;
    std::optional<std::uint32_t> change; // the change the row belongs to
    std::uint32_t hidden = 0;            // of a fold
    std::optional<std::uint32_t> line(DiffSide side) const { return side == DiffSide::Older ? older : newer; }
    bool operator==(const DiffRow&) const = default;
  };

  // Room kept below a line for something that is not a line, in the unit of the row height. It goes out of sight with
  // its line, when that is folded away.
  struct DiffRoom {
    DiffSide side = DiffSide::Newer;
    std::uint32_t line = 0;
    double height = 0;
  };

  class DiffLayout {
  public:
    static constexpr std::uint32_t kContext = 3;     // unchanged lines shown on each side of a change
    static constexpr std::uint32_t kLeastFolded = 2; // fewer lines are shown rather than folded
    static constexpr std::uint32_t kPart = 20;       // lines one step of opening a fold shows

    enum class Open : std::uint8_t {
      Above, // the first lines of the fold, which join those above it
      Below, // the last ones
      All,
    };

    // The texts have this many lines, and between two changes both have the same number. Stretches opened before stay
    // open where the older text still has them between changes. False, with nothing shown, when the changes do not fit
    // the texts.
    bool setTexts(std::uint32_t olderLines, std::uint32_t newerLines, std::vector<DiffChange> changes);
    void setSideBySide(bool sideBySide);
    bool sideBySide() const noexcept { return m_sideBySide; }
    void setRooms(std::vector<DiffRoom> rooms);

    const std::vector<DiffChange>& changes() const noexcept { return m_changes; }
    std::uint32_t lines(DiffSide side) const noexcept { return side == DiffSide::Older ? m_olderLines : m_newerLines; }
    std::uint32_t rows() const noexcept { return m_rows; }

    // `index` is below rows().
    DiffRow row(std::uint32_t index) const;
    // The end of the rows from this one on that go on in the same way: lines of the same texts, one after the other.
    std::uint32_t runEnd(std::uint32_t row) const;
    // The row that shows the line, or the fold that hides it; none for a line the text does not have.
    std::optional<std::uint32_t> rowOf(DiffSide side, std::uint32_t line) const;
    // The rows [first, second) of a change.
    std::pair<std::uint32_t, std::uint32_t> rowsOf(std::size_t change) const;
    // The first change with a row at or below this one; changes().size() when there is none.
    std::size_t changeFrom(std::uint32_t row) const;
    // Opens the fold in this row; false when it is none.
    bool open(std::uint32_t row, Open how);
    // Opens as much of a fold as shows the line and those next to it.
    void openTo(DiffSide side, std::uint32_t line);

    // Where rows stand, one row being `height` high. The room below a line belongs to its row.
    double top(std::uint32_t row, double height) const;
    double bottom(std::uint32_t row, double height) const { return top(row + 1, height); }
    double total(double height) const { return top(m_rows, height); }
    // The row at a place, the nearest one for a place outside; 0 without rows.
    std::uint32_t rowAt(double y, double height) const;
    // The rooms below a row, by their number in setRooms().
    std::vector<std::size_t> roomsBelow(std::uint32_t row) const;

  private:
    enum class Part : std::uint8_t { Same, Fold, Changed };
    // A run of rows of one part.
    struct Section {
      std::uint32_t row = 0;
      std::uint32_t older = 0;
      std::uint32_t newer = 0;
      std::uint32_t change = 0; // the change itself, or the one after an unchanged stretch
      std::uint32_t lines = 0;  // of an unchanged stretch
      Part part = Part::Same;
    };
    struct PlacedRoom {
      std::uint32_t row = 0;
      std::size_t room = 0;
      double before = 0; // of all rooms up to and with this one
    };

    void build();
    void addSame(std::uint32_t older, std::uint32_t newer, std::uint32_t lines, std::uint32_t change);
    void add(Part part, std::uint32_t older, std::uint32_t newer, std::uint32_t change, std::uint32_t lines);
    void placeRooms();
    const Section& sectionAt(std::uint32_t row) const;
    std::uint32_t rowsIn(const DiffChange& change) const;

    std::uint32_t m_olderLines = 0;
    std::uint32_t m_newerLines = 0;
    std::vector<DiffChange> m_changes;
    bool m_sideBySide = false;
    std::vector<Section> m_sections;
    std::uint32_t m_rows = 0;
    // Lines opened beyond the context, at the start of the unchanged stretch that begins at this line of the older
    // text, and at the end of the one that ends before it.
    std::map<std::uint32_t, std::uint32_t> m_openedAfter;
    std::map<std::uint32_t, std::uint32_t> m_openedBefore;
    std::vector<DiffRoom> m_rooms;
    std::vector<PlacedRoom> m_placed; // by row
  };
} // namespace luciole::editing
