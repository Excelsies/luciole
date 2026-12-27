#include "editing/diff_layout.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <utility>

namespace luciole::editing {
  namespace {
    std::uint32_t openedAt(const std::map<std::uint32_t, std::uint32_t>& opened, std::uint32_t line) {
      const auto found = opened.find(line);
      return found == opened.end() ? 0 : found->second;
    }

    std::uint32_t sum(std::uint32_t a, std::uint32_t b) {
      return a > std::numeric_limits<std::uint32_t>::max() - b ? std::numeric_limits<std::uint32_t>::max() : a + b;
    }

    // Changes ascend, with the same number of lines between them in both texts and at least one, and end in the texts.
    bool fits(std::uint32_t olderLines, std::uint32_t newerLines, const std::vector<DiffChange>& changes) {
      std::uint64_t older = 0;
      std::uint64_t newer = 0;
      for (const auto& change : changes) {
        const bool follows = change.olderFirst >= older
            && change.newerFirst >= newer
            && change.olderFirst - older == change.newerFirst - newer
            && (&change == changes.data() || change.olderFirst > older)
            && (change.olderCount > 0 || change.newerCount > 0);
        if (!follows) {
          return false;
        }
        older = std::uint64_t{change.olderFirst} + change.olderCount;
        newer = std::uint64_t{change.newerFirst} + change.newerCount;
      }
      return older <= olderLines
          && newer <= newerLines
          && olderLines - older == newerLines - newer
          && std::uint64_t{olderLines} + newerLines < std::numeric_limits<std::uint32_t>::max();
    }
  } // namespace

  bool DiffLayout::setTexts(std::uint32_t olderLines, std::uint32_t newerLines, std::vector<DiffChange> changes) {
    const bool taken = fits(olderLines, newerLines, changes);
    m_olderLines = taken ? olderLines : 0;
    m_newerLines = taken ? newerLines : 0;
    m_changes = taken ? std::move(changes) : std::vector<DiffChange>{};
    build();
    return taken;
  }

  void DiffLayout::setSideBySide(bool sideBySide) {
    if (sideBySide != m_sideBySide) {
      m_sideBySide = sideBySide;
      build();
    }
  }

  void DiffLayout::setRooms(std::vector<DiffRoom> rooms) {
    m_rooms = std::move(rooms);
    placeRooms();
  }

  std::uint32_t DiffLayout::rowsIn(const DiffChange& change) const {
    return m_sideBySide ? std::max(change.olderCount, change.newerCount) : change.olderCount + change.newerCount;
  }

  void DiffLayout::add(Part part, std::uint32_t older, std::uint32_t newer, std::uint32_t change, std::uint32_t lines) {
    m_sections.push_back(
        {.row = m_rows, .older = older, .newer = newer, .change = change, .lines = lines, .part = part}
    );
    m_rows += part == Part::Fold ? 1 : part == Part::Same ? lines : rowsIn(m_changes[change]);
  }

  void DiffLayout::addSame(std::uint32_t older, std::uint32_t newer, std::uint32_t lines, std::uint32_t change) {
    if (lines == 0) {
      return;
    }
    // Nothing changed above the first stretch or below the last one, so there is no context to show there.
    const auto above = std::min(lines, sum(change == 0 ? 0 : kContext, openedAt(m_openedAfter, older)));
    const auto below = std::min(
        lines - above, sum(change == m_changes.size() ? 0 : kContext, openedAt(m_openedBefore, older + lines))
    );
    const auto hidden = lines - above - below;
    if (hidden < kLeastFolded) {
      add(Part::Same, older, newer, change, lines);
      return;
    }
    if (above > 0) {
      add(Part::Same, older, newer, change, above);
    }
    add(Part::Fold, older + above, newer + above, change, hidden);
    if (below > 0) {
      add(Part::Same, older + above + hidden, newer + above + hidden, change, below);
    }
  }

  void DiffLayout::build() {
    m_sections.clear();
    m_rows = 0;
    std::uint32_t older = 0;
    std::uint32_t newer = 0;
    for (std::uint32_t i = 0; i < m_changes.size(); ++i) {
      const auto& change = m_changes[i];
      addSame(older, newer, change.olderFirst - older, i);
      add(Part::Changed, change.olderFirst, change.newerFirst, i, 0);
      older = change.olderFirst + change.olderCount;
      newer = change.newerFirst + change.newerCount;
    }
    addSame(older, newer, m_olderLines - older, static_cast<std::uint32_t>(m_changes.size()));
    placeRooms();
  }

  void DiffLayout::placeRooms() {
    m_placed.clear();
    for (std::size_t i = 0; i < m_rooms.size(); ++i) {
      const auto& room = m_rooms[i];
      const auto at = rowOf(room.side, room.line);
      if (at && row(*at).kind != DiffRowKind::Fold && room.height > 0) {
        m_placed.push_back({.row = *at, .room = i, .before = 0});
      }
    }
    std::ranges::stable_sort(m_placed, {}, &PlacedRoom::row);
    double before = 0;
    for (auto& placed : m_placed) {
      before += m_rooms[placed.room].height;
      placed.before = before;
    }
  }

  const DiffLayout::Section& DiffLayout::sectionAt(std::uint32_t row) const {
    return *std::prev(std::ranges::upper_bound(m_sections, row, {}, &Section::row));
  }

  DiffRow DiffLayout::row(std::uint32_t index) const {
    const auto& section = sectionAt(index);
    const auto within = index - section.row;
    if (section.part == Part::Fold) {
      return {
          .kind = DiffRowKind::Fold,
          .older = section.older,
          .newer = section.newer,
          .change = std::nullopt,
          .hidden = section.lines,
      };
    }
    if (section.part == Part::Same) {
      return {
          .kind = DiffRowKind::Same,
          .older = section.older + within,
          .newer = section.newer + within,
          .change = std::nullopt,
          .hidden = 0,
      };
    }
    const auto& change = m_changes[section.change];
    DiffRow out{.kind = DiffRowKind::Paired, .older = {}, .newer = {}, .change = section.change, .hidden = 0};
    if (m_sideBySide) {
      if (within < change.olderCount) {
        out.older = change.olderFirst + within;
      }
      if (within < change.newerCount) {
        out.newer = change.newerFirst + within;
      }
    } else if (within < change.olderCount) {
      out.kind = DiffRowKind::Removed;
      out.older = change.olderFirst + within;
    } else {
      out.kind = DiffRowKind::Added;
      out.newer = change.newerFirst + (within - change.olderCount);
    }
    return out;
  }

  std::uint32_t DiffLayout::runEnd(std::uint32_t row) const {
    const auto& section = sectionAt(row);
    if (section.part == Part::Fold) {
      return section.row + 1;
    }
    if (section.part == Part::Same) {
      return section.row + section.lines;
    }
    const auto& change = m_changes[section.change];
    // Side by side, one text ends before the other; below each other, the newer lines follow the older ones.
    const auto turn = section.row + (m_sideBySide ? std::min(change.olderCount, change.newerCount) : change.olderCount);
    return row < turn ? turn : section.row + rowsIn(change);
  }

  std::optional<std::uint32_t> DiffLayout::rowOf(DiffSide side, std::uint32_t line) const {
    if (line >= lines(side)) {
      return std::nullopt;
    }
    // The last section that begins at or before the line. Of several that begin at it, only the last one can hold it:
    // the others have no line on this side.
    const auto start = side == DiffSide::Older ? &Section::older : &Section::newer;
    const auto& section = *std::prev(std::ranges::upper_bound(m_sections, line, {}, start));
    const auto within = line - section.*start;
    if (section.part == Part::Fold) {
      return section.row;
    }
    const bool belowOlder = section.part == Part::Changed && side == DiffSide::Newer && !m_sideBySide;
    return section.row + within + (belowOlder ? m_changes[section.change].olderCount : 0);
  }

  std::pair<std::uint32_t, std::uint32_t> DiffLayout::rowsOf(std::size_t change) const {
    const auto count = rowsIn(m_changes.at(change));
    // The unchanged stretch before a change carries its number too, so the change is the last section with it.
    const auto first = std::prev(std::ranges::upper_bound(m_sections, change, {}, &Section::change))->row;
    return {first, first + count};
  }

  std::size_t DiffLayout::changeFrom(std::uint32_t row) const {
    if (row >= m_rows) {
      return m_changes.size();
    }
    return sectionAt(row).change;
  }

  bool DiffLayout::open(std::uint32_t row, Open how) {
    if (row >= m_rows || sectionAt(row).part != Part::Fold) {
      return false;
    }
    const auto change = sectionAt(row).change;
    const auto begin = change == 0 ? 0 : m_changes[change - 1].olderFirst + m_changes[change - 1].olderCount;
    const auto end = change == m_changes.size() ? m_olderLines : m_changes[change].olderFirst;
    if (how != Open::Below) {
      auto& opened = m_openedAfter[begin];
      opened = how == Open::All ? end - begin : sum(opened, kPart);
    }
    if (how != Open::Above) {
      auto& opened = m_openedBefore[end];
      opened = how == Open::All ? end - begin : sum(opened, kPart);
    }
    build();
    return true;
  }

  void DiffLayout::openTo(DiffSide side, std::uint32_t line) {
    const auto at = rowOf(side, line);
    if (!at || sectionAt(*at).part != Part::Fold) {
      return;
    }
    const auto section = sectionAt(*at);
    const auto within = line - (side == DiffSide::Older ? section.older : section.newer);
    // From the nearer end, so that as little as possible comes into view.
    const bool above = within < section.lines - within;
    const auto change = section.change;
    if (above) {
      const auto begin = change == 0 ? 0 : m_changes[change - 1].olderFirst + m_changes[change - 1].olderCount;
      auto& opened = m_openedAfter[begin];
      opened = sum(opened, within + 1 + kContext);
    } else {
      const auto end = change == m_changes.size() ? m_olderLines : m_changes[change].olderFirst;
      auto& opened = m_openedBefore[end];
      opened = sum(opened, section.lines - within + kContext);
    }
    build();
  }

  double DiffLayout::top(std::uint32_t row, double height) const {
    const auto after = std::ranges::lower_bound(m_placed, row, {}, &PlacedRoom::row);
    const double rooms = after == m_placed.begin() ? 0 : std::prev(after)->before;
    return (static_cast<double>(row) * height) + rooms;
  }

  std::uint32_t DiffLayout::rowAt(double y, double height) const {
    if (m_rows == 0 || !(height > 0) || !(y > 0)) {
      return 0;
    }
    if (m_placed.empty()) {
      return static_cast<std::uint32_t>(std::min(std::floor(y / height), static_cast<double>(m_rows - 1)));
    }
    std::uint32_t low = 0;
    std::uint32_t high = m_rows; // halved at each pass
    while (high - low > 1) {
      const auto middle = low + ((high - low) / 2);
      (top(middle, height) <= y ? low : high) = middle;
    }
    return low;
  }

  std::vector<std::size_t> DiffLayout::roomsBelow(std::uint32_t row) const {
    std::vector<std::size_t> out;
    const auto [first, last] = std::ranges::equal_range(m_placed, row, {}, &PlacedRoom::row);
    for (auto at = first; at != last; ++at) {
      out.push_back(at->room);
    }
    return out;
  }
} // namespace luciole::editing
