#include "editing/diff_layout.h"
#include "test_check.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <print>
#include <random>
#include <string>
#include <utility>
#include <vector>

using namespace luciole::editing;

// The rows of a view of changes, held against a model that writes every line of both texts out and folds by counting.
namespace {
  using Lines = std::optional<std::uint32_t>;
  using Changes = std::vector<DiffChange>;

  struct ModelRow {
    DiffRow row;
    double top = 0;
    double height = 0;
    std::vector<std::size_t> rooms;
  };

  // An unchanged stretch with how much of it was opened.
  struct Stretch {
    std::uint32_t older = 0;
    std::uint32_t newer = 0;
    std::uint32_t lines = 0;
    std::uint32_t above = 0;
    std::uint32_t below = 0;
  };

  struct Model {
    std::uint32_t olderLines = 0;
    std::uint32_t newerLines = 0;
    Changes changes;
    std::vector<Stretch> stretches; // one before each change and one at the end
    std::vector<DiffRoom> rooms;
    std::vector<ModelRow> rows;

    void build(bool sideBySide, double height) {
      rows.clear();
      for (std::size_t i = 0; i <= changes.size(); ++i) {
        addStretch(stretches[i]);
        if (i < changes.size()) {
          addChange(changes[i], static_cast<std::uint32_t>(i), sideBySide);
        }
      }
      double at = 0;
      for (auto& entry : rows) {
        entry.top = at;
        entry.height = height;
        for (std::size_t i = 0; i < rooms.size(); ++i) {
          if (entry.row.kind != DiffRowKind::Fold && entry.row.line(rooms[i].side) == rooms[i].line) {
            entry.rooms.push_back(i);
            entry.height += rooms[i].height;
          }
        }
        at += entry.height;
      }
    }

    void addStretch(const Stretch& stretch) {
      std::vector<bool> shown(stretch.lines, false);
      for (std::uint32_t i = 0; i < stretch.lines; ++i) {
        shown[i] = i < stretch.above || stretch.lines - i <= stretch.below;
      }
      const auto hidden = static_cast<std::uint32_t>(std::ranges::count(shown, false));
      bool folded = false;
      for (std::uint32_t i = 0; i < stretch.lines; ++i) {
        DiffRow row{.kind = DiffRowKind::Same, .older = stretch.older + i, .newer = stretch.newer + i, .change = {}};
        if (shown[i] || hidden < DiffLayout::kLeastFolded) {
          rows.push_back({.row = row, .rooms = {}});
        } else if (!folded) {
          folded = true;
          row.kind = DiffRowKind::Fold;
          row.hidden = hidden;
          rows.push_back({.row = row, .rooms = {}});
        }
      }
    }

    void addChange(const DiffChange& change, std::uint32_t number, bool sideBySide) {
      std::vector<DiffRow> made;
      made.reserve(change.olderCount + change.newerCount);
      for (std::uint32_t i = 0; i < change.olderCount; ++i) {
        made.push_back({.kind = DiffRowKind::Removed, .older = change.olderFirst + i, .newer = {}, .change = number});
      }
      for (std::uint32_t i = 0; i < change.newerCount; ++i) {
        if (!sideBySide) {
          made.push_back({.kind = DiffRowKind::Added, .older = {}, .newer = change.newerFirst + i, .change = number});
          continue;
        }
        if (i >= made.size()) {
          made.push_back({.kind = DiffRowKind::Paired, .older = {}, .newer = {}, .change = number});
        }
        made[i].newer = change.newerFirst + i;
      }
      for (auto& row : made) {
        row.kind = sideBySide ? DiffRowKind::Paired : row.kind;
        rows.push_back({.row = row, .rooms = {}});
      }
    }
  };

  struct Random {
    std::mt19937 engine;
    std::uint32_t below(std::uint32_t end) { return static_cast<std::uint32_t>(engine() % end); }
    bool chance(std::uint32_t percent) { return below(100) < percent; }
    // Mostly short, sometimes long, and around the lengths at which a stretch begins to fold.
    std::uint32_t length() { return chance(50) ? below(12) : chance(80) ? below(60) : below(400); }
  };

  Model randomTexts(Random& random) {
    Model model;
    const auto count = random.below(8);
    std::uint32_t older = 0;
    std::uint32_t newer = 0;
    for (std::uint32_t i = 0; i <= count; ++i) {
      const auto lines = random.length() + (i > 0 && i < count ? 1 : 0);
      const auto context = [](bool changed) { return changed ? DiffLayout::kContext : 0; };
      model.stretches.push_back(
          {.older = older, .newer = newer, .lines = lines, .above = context(i > 0), .below = context(i < count)}
      );
      older += lines;
      newer += lines;
      if (i < count) {
        DiffChange change{.olderFirst = older, .olderCount = 0, .newerFirst = newer, .newerCount = 0};
        while (change.olderCount + change.newerCount == 0) {
          change.olderCount = random.below(6);
          change.newerCount = random.below(6);
        }
        older += change.olderCount;
        newer += change.newerCount;
        model.changes.push_back(change);
      }
    }
    model.olderLines = older;
    model.newerLines = newer;
    return model;
  }

  void same(const DiffLayout& layout, const Model& model, double height, std::uint32_t seed) {
    bool right = layout.rows() == model.rows.size();
    for (std::uint32_t i = 0; right && i < model.rows.size(); ++i) {
      const auto& wanted = model.rows[i];
      right = layout.row(i) == wanted.row
          && layout.top(i, height) == wanted.top
          && layout.bottom(i, height) == wanted.top + wanted.height
          && layout.rowAt(wanted.top, height) == i
          && layout.rowAt(wanted.top + wanted.height - 0.25, height) == i
          && layout.roomsBelow(i) == wanted.rooms;
    }
    if (!right) {
      std::println("seed {} differs, side by side {}", seed, layout.sideBySide());
    }
    TEST_CHECK(right);
  }

  // Whether the row goes on where the one before it left off.
  bool goesOn(const DiffRow& before, const DiffRow& row) {
    const auto next = [](Lines a, Lines b) { return a.has_value() == b.has_value() && (!a || *a + 1 == *b); };
    return before.kind == row.kind
        && before.kind != DiffRowKind::Fold
        && next(before.older, row.older)
        && next(before.newer, row.newer);
  }

  void findsLines(const DiffLayout& layout, const Model& model) {
    for (const auto side : {DiffSide::Older, DiffSide::Newer}) {
      for (std::uint32_t line = 0; line < layout.lines(side); ++line) {
        const auto row = std::ranges::find_if(model.rows, [&](const ModelRow& entry) {
          const auto first = entry.row.line(side);
          const auto count = entry.row.kind == DiffRowKind::Fold ? entry.row.hidden : 1;
          return first && line >= *first && line - *first < count;
        });
        TEST_CHECK(row != model.rows.end());
        TEST_CHECK(layout.rowOf(side, line) == static_cast<std::uint32_t>(row - model.rows.begin()));
      }
      TEST_CHECK(!layout.rowOf(side, layout.lines(side)));
    }
    for (std::uint32_t i = 0; i < model.changes.size(); ++i) {
      const auto [first, last] = layout.rowsOf(i);
      for (std::uint32_t row = 0; row < model.rows.size(); ++row) {
        TEST_CHECK((model.rows[row].row.change == i) == (row >= first && row < last));
      }
    }
    for (std::uint32_t row = 0; row < model.rows.size(); ++row) {
      auto end = row + 1;
      while (end < model.rows.size() && goesOn(model.rows[end - 1].row, model.rows[end].row)) {
        ++end;
      }
      TEST_CHECK(layout.runEnd(row) == end);
    }
    for (std::uint32_t row = 0; row <= model.rows.size(); ++row) {
      const auto next = std::find_if(model.rows.begin() + row, model.rows.end(), [](const ModelRow& entry) {
        return entry.row.change.has_value();
      });
      TEST_CHECK(layout.changeFrom(row) == (next == model.rows.end() ? model.changes.size() : *next->row.change));
    }
  }

  // Opens a random fold in both.
  void openOne(DiffLayout& layout, Model& model, Random& random) {
    std::vector<std::uint32_t> folds;
    for (std::uint32_t i = 0; i < model.rows.size(); ++i) {
      if (model.rows[i].row.kind == DiffRowKind::Fold) {
        folds.push_back(i);
      }
    }
    if (folds.empty()) {
      return;
    }
    const auto at = folds[random.below(static_cast<std::uint32_t>(folds.size()))];
    const auto fold = model.rows[at].row;
    auto& stretch = *std::ranges::find_if(model.stretches, [&](const Stretch& s) {
      return *fold.older >= s.older && *fold.older < s.older + s.lines;
    });
    switch (random.below(4)) {
    case 0:
      TEST_CHECK(layout.open(at, DiffLayout::Open::Above));
      stretch.above += DiffLayout::kPart;
      break;
    case 1:
      TEST_CHECK(layout.open(at, DiffLayout::Open::Below));
      stretch.below += DiffLayout::kPart;
      break;
    case 2:
      TEST_CHECK(layout.open(at, DiffLayout::Open::All));
      stretch.above = stretch.lines;
      break;
    default: {
      const auto within = random.below(fold.hidden);
      layout.openTo(DiffSide::Newer, *fold.newer + within);
      if (within < fold.hidden - within) {
        stretch.above += within + 1 + DiffLayout::kContext;
      } else {
        stretch.below += fold.hidden - within + DiffLayout::kContext;
      }
      break;
    }
    }
  }

  void agreesWithTheModel() {
    for (std::uint32_t seed = 0; seed < 600; ++seed) {
      Random random{std::mt19937(seed)};
      auto model = randomTexts(random);
      DiffLayout layout;
      const double height = 16;
      TEST_CHECK(layout.setTexts(model.olderLines, model.newerLines, model.changes));
      for (std::uint32_t i = random.chance(60) ? random.below(6) : 0; i > 0; --i) {
        const auto side = random.chance(50) ? DiffSide::Older : DiffSide::Newer;
        // Some name a line the text does not have.
        model.rooms.push_back({.side = side, .line = random.below(layout.lines(side) + 2), .height = 0.5 * i});
      }
      layout.setRooms(model.rooms);
      for (int step = 0; step < 6; ++step) {
        const bool sideBySide = random.chance(50);
        layout.setSideBySide(sideBySide);
        model.build(sideBySide, height);
        same(layout, model, height, seed);
        findsLines(layout, model);
        openOne(layout, model, random);
      }
    }
  }

  // Changed lines are paired in order, and what is left over stands beside a blank.
  void pairs() {
    DiffLayout layout;
    layout.setSideBySide(true);
    TEST_CHECK(layout.setTexts(5, 3, {{.olderFirst = 1, .olderCount = 3, .newerFirst = 1, .newerCount = 1}}));
    const auto at = [&](std::uint32_t row) { return std::pair(layout.row(row).older, layout.row(row).newer); };
    TEST_CHECK(layout.rows() == 5);
    TEST_CHECK(at(0) == std::pair(Lines(0), Lines(0)) && at(1) == std::pair(Lines(1), Lines(1)));
    TEST_CHECK(at(2) == std::pair(Lines(2), Lines()) && at(3) == std::pair(Lines(3), Lines()));
    TEST_CHECK(at(4) == std::pair(Lines(4), Lines(2)) && layout.row(4).kind == DiffRowKind::Same);
    layout.setSideBySide(false);
    TEST_CHECK(layout.rows() == 6 && layout.row(3).kind == DiffRowKind::Removed);
    TEST_CHECK(at(4) == std::pair(Lines(), Lines(1)) && layout.row(4).kind == DiffRowKind::Added);
  }

  // What was opened stays open when the newer text and its changes become others.
  void keepsWhatWasOpened() {
    DiffLayout layout;
    const Changes before{
        {.olderFirst = 100, .olderCount = 1, .newerFirst = 100, .newerCount = 1},
        {.olderFirst = 200, .olderCount = 1, .newerFirst = 200, .newerCount = 1},
    };
    TEST_CHECK(layout.setTexts(300, 300, before));
    const auto foldOf = [&](std::uint32_t older) { return layout.row(*layout.rowOf(DiffSide::Older, older)); };
    TEST_CHECK(foldOf(150).kind == DiffRowKind::Fold && foldOf(150).hidden == 99 - 6);
    TEST_CHECK(layout.open(*layout.rowOf(DiffSide::Older, 150), DiffLayout::Open::Above));
    TEST_CHECK(foldOf(150).older == 124U && foldOf(150).hidden == 99 - 26);
    TEST_CHECK(layout.open(*layout.rowOf(DiffSide::Older, 250), DiffLayout::Open::All));
    TEST_CHECK(foldOf(250).kind == DiffRowKind::Same);
    // Ten lines came in at the start, and one below both changes went.
    auto after = before;
    after.insert(after.begin(), {.olderFirst = 0, .olderCount = 0, .newerFirst = 0, .newerCount = 10});
    after[1].newerFirst += 10;
    after[2].newerFirst += 10;
    after.push_back({.olderFirst = 250, .olderCount = 1, .newerFirst = 260, .newerCount = 0});
    TEST_CHECK(layout.setTexts(300, 309, after));
    TEST_CHECK(foldOf(150).older == 124U && foldOf(150).newer == 134U && foldOf(150).hidden == 99 - 26);
    TEST_CHECK(foldOf(225).kind == DiffRowKind::Same && foldOf(290).kind == DiffRowKind::Same);
    TEST_CHECK(foldOf(50).kind == DiffRowKind::Fold);
  }

  void refusesWhatDoesNotFit() {
    const auto refused = [](std::uint32_t older, std::uint32_t newer, Changes changes) {
      DiffLayout layout;
      TEST_CHECK(!layout.setTexts(older, newer, std::move(changes)) && layout.rows() == 0 && layout.changes().empty());
    };
    refused(1, 2, {});
    refused(3, 3, {{.olderFirst = 1, .olderCount = 0, .newerFirst = 1, .newerCount = 0}});
    refused(3, 3, {{.olderFirst = 1, .olderCount = 3, .newerFirst = 1, .newerCount = 1}});
    refused(3, 3, {{.olderFirst = 0, .olderCount = 1, .newerFirst = 1, .newerCount = 1}});
    refused(3, 4, {{.olderFirst = 1, .olderCount = 1, .newerFirst = 1, .newerCount = 1}});
    // Two changes with nothing between them, and two in the wrong order.
    refused(
        4, 4,
        {{.olderFirst = 0, .olderCount = 1, .newerFirst = 0, .newerCount = 1},
         {.olderFirst = 1, .olderCount = 1, .newerFirst = 1, .newerCount = 1}}
    );
    refused(
        4, 4,
        {{.olderFirst = 2, .olderCount = 1, .newerFirst = 2, .newerCount = 1},
         {.olderFirst = 0, .olderCount = 1, .newerFirst = 0, .newerCount = 1}}
    );
    refused(0xFFFFFFFF, 0xFFFFFFFF, {});
    DiffLayout empty;
    TEST_CHECK(empty.setTexts(0, 0, {}) && empty.rows() == 0 && empty.rowAt(50, 16) == 0 && empty.total(16) == 0);
    TEST_CHECK(empty.changeFrom(0) == 0 && !empty.open(0, DiffLayout::Open::All));
  }

  // The largest texts and the most changes the engine gives: what is held follows from the changes alone.
  void holdsLargeTexts() {
    DiffLayout layout;
    Changes changes;
    for (std::uint32_t i = 0; i < 20'000; ++i) {
      changes.push_back({.olderFirst = i * 5000, .olderCount = 1, .newerFirst = i * 5000, .newerCount = 1});
    }
    TEST_CHECK(layout.setTexts(100'000'000, 100'000'000, changes));
    TEST_CHECK(layout.rows() == (20'000 * 2) + (19'999 * 7) + 4);
    TEST_CHECK(layout.open(*layout.rowOf(DiffSide::Newer, 99'999'999), DiffLayout::Open::All));
    TEST_CHECK(layout.rowOf(DiffSide::Newer, 99'999'999) == layout.rows() - 1);
    TEST_CHECK(layout.rowAt(layout.total(16) - 1, 16) == layout.rows() - 1);
  }
} // namespace

int main() {
  agreesWithTheModel();
  pairs();
  keepsWhatWasOpened();
  refusesWhatDoesNotFit();
  holdsLargeTexts();
  return 0;
}
