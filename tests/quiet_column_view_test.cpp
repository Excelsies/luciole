#include "quiet_column_view_rig.h"

namespace {
  using namespace quiet_rig;
  using luciole::DirectoryStatus;
  using luciole::EntryId;
  using luciole::Location;
  using luciole::QuietNotice;
  using luciole::WorkbenchEntry;
  namespace fs = std::filesystem;

  void testTextSizeRule() {
    TEST_NEAR(luciole::quietTextSize(14, 0), 13, 1e-6);
    TEST_NEAR(luciole::quietTextSize(14, 1), 12.5, 1e-6);
    TEST_NEAR(luciole::quietTextSize(14, 2), 12, 1e-6);
    TEST_NEAR(luciole::quietTextSize(14, 7), 12, 1e-6); // past the third column, the third's size
    TEST_NEAR(luciole::quietTextSize(11, 0), 10, 1e-6); // the floor of 11 would reach the list's size
    TEST_NEAR(luciole::quietTextSize(std::numeric_limits<float>::quiet_NaN(), 0), 13, 1e-6);
    TEST_NEAR(luciole::quietTextSize(std::numeric_limits<float>::infinity(), 1), 12.5, 1e-6);
    TEST_NEAR(luciole::quietTextSize(0, 0), 5, 1e-6);
    TEST_NEAR(luciole::quietTextSize(-3, 2), 5, 1e-6);
    TEST_NEAR(luciole::quietTextSize(500, 0), 95, 1e-6);
  }

  void testRowsShowTheListingInOrder() {
    Listed listed;
    Rig rig;
    rig.show(listed.content());
    TEST_CHECK(rig.view->notice() == QuietNotice::None);
    std::vector<std::string> names;
    for (const auto* row : rowsOf(*rig.view)) {
      names.push_back(row->nameLabel().text());
      TEST_CHECK(row->entry() == listed.id(names.back()));
      TEST_NEAR(row->height(), luciole::workbench::kColumnRowHeights[0], 1e-3);
    }
    TEST_CHECK((names == std::vector<std::string>{"nested", "other", "b.txt", "file.txt"}));
    TEST_CHECK(hasText(*rig.view, "a"));
    TEST_CHECK(hasText(*rig.view, "4"));
  }

  void testTextStaysBelowTheListAtEveryWidth() {
    Listed listed;
    for (std::size_t column = 0; column < 3; ++column) {
      Rig rig(column);
      rig.shares[listed.id("nested")] = 0.5;
      rig.show(listed.content());
      for (const float list : {11.0F, 14.0F, 20.0F}) {
        rig.view->setListTextSize(list);
        TEST_CHECK(rig.view->textSize() < list);
        // The narrowest to the widest column the contract allows, 26 widths.
        for (double width = luciole::workbench::kColumnMin; width <= luciole::workbench::kColumnMax; width += 20) {
          rig.width = static_cast<float>(width);
          rig.layout();
          const auto labels = textLabels(*rig.view);
          TEST_CHECK(labels.size() >= 6); // title, count and four names
          for (const auto* label : labels) {
            TEST_CHECK(label->fontSize() > 0 && label->fontSize() < list);
          }
          for (const auto* row : rowsOf(*rig.view)) {
            TEST_NEAR(row->width(), rig.view->width() - 16, 1.0);
          }
        }
      }
    }
  }

  void testPointerReportsTheRow() {
    Listed listed;
    Rig rig;
    rig.show(listed.content());
    const auto other = centerOf(rowNamed(*rig.view, "other"));
    rig.move(other);
    TEST_CHECK(!rig.moves.empty() && rig.moves.back().row == listed.id("other"));
    TEST_NEAR(rig.moves.back().at.x, other.x, 1e-3);
    TEST_NEAR(rig.moves.back().at.y, other.y, 1e-3);
    rig.layout();
    TEST_CHECK(rowNamed(*rig.view, "other")->marks().hovered);
    TEST_CHECK(!rowNamed(*rig.view, "nested")->marks().hovered);
    // Small travel inside one row still reports, so the owner can measure the rest.
    const auto before = rig.moves.size();
    rig.move({.x = other.x + 3, .y = other.y + 1});
    TEST_CHECK(rig.moves.size() == before + 1);
    TEST_CHECK(rig.moves.back().row == listed.id("other"));
    const auto file = centerOf(rowNamed(*rig.view, "file.txt"));
    rig.move(file);
    TEST_CHECK(rig.moves.back().row == listed.id("file.txt"));
    rig.layout();
    TEST_CHECK(!rowNamed(*rig.view, "other")->marks().hovered);
    TEST_CHECK(rowNamed(*rig.view, "file.txt")->marks().hovered);
    // Empty space below the rows is no row.
    rig.move({.x = file.x, .y = 380});
    TEST_CHECK(rig.moves.back().row == std::nullopt && rig.leaves == 0);
    rig.move({.x = 1500, .y = 1500});
    TEST_CHECK(rig.leaves == 1);
    rig.layout();
    TEST_CHECK(!rowNamed(*rig.view, "file.txt")->marks().hovered);
  }

  void testClicksActivationPinAndContext() {
    Listed listed;
    Rig rig;
    rig.show(listed.content());
    rig.modifiers = KeyMod::Ctrl;
    const auto nested = centerOf(rowNamed(*rig.view, "nested"));
    rig.click(nested);
    TEST_CHECK(rig.clicks.size() == 1 && rig.activations.empty());
    TEST_CHECK(same(rig.clicks[0], {.entry = listed.id("nested"), .button = BTN_LEFT, .modifiers = KeyMod::Ctrl}));
    rig.modifiers = 0;
    rig.click(nested);
    TEST_CHECK(rig.activations.size() == 1);
    TEST_CHECK(same(rig.activations[0], {.entry = listed.id("nested"), .button = BTN_LEFT, .modifiers = 0}));
    // The second click reports the activation only; a click on another row is a new first click.
    rig.click(centerOf(rowNamed(*rig.view, "b.txt")));
    TEST_CHECK(rig.clicks.size() == 2 && rig.clicks[1].entry == listed.id("b.txt") && rig.activations.size() == 1);
    // A press released over another row is no click.
    rig.press(centerOf(rowNamed(*rig.view, "other")));
    rig.release(centerOf(rowNamed(*rig.view, "file.txt")));
    TEST_CHECK(rig.clicks.size() == 2);
    const auto file = centerOf(rowNamed(*rig.view, "file.txt"));
    rig.press(file, BTN_RIGHT);
    rig.release(file, BTN_RIGHT);
    TEST_CHECK((rig.contexts == std::vector<EntryId>{listed.id("file.txt")}));
    TEST_CHECK(rig.clicks.size() == 2);
    std::vector<const Button*> buttons;
    collect(*rig.view, buttons, true);
    TEST_CHECK(buttons.size() == 1);
    rig.click(centerOf(buttons[0]));
    TEST_CHECK(rig.pins == 1);
    TEST_CHECK(rig.clicks.size() == 2);
    // The pin control shows whether the column is pinned.
    TEST_CHECK(tooltipOf(buttons[0]) == "Pin this column");
    auto pinned = listed.content();
    pinned.columnPinned = true;
    rig.show(pinned);
    TEST_CHECK(tooltipOf(buttons[0]) == "Unpin this column");
    pinned.columnPinned = false;
    rig.show(pinned);
    TEST_CHECK(tooltipOf(buttons[0]) == "Pin this column");
  }

  // Entry ids start again in every listing, so a click in one folder never pairs with a click in the next.
  void testNewListingForgetsClicksAndHover() {
    const Listed first;
    const Listed second("big", 10);
    Rig rig;
    rig.show(first.content());
    const auto nested = first.id("nested");
    const auto at = centerOf(rowNamed(*rig.view, "nested"));
    rig.click(at);
    TEST_CHECK(rig.clicks.size() == 1);
    rig.show(second.content());
    rig.layout();
    // The row now under the pointer is the hovered one, not the row that shares the old row's id.
    const auto* under = rowUnder(*rig.view, at);
    TEST_CHECK(under != nullptr && under->entry() != nested);
    TEST_CHECK((hoveredNames(*rig.view) == std::vector<std::string>{under->nameLabel().text()}));
    TEST_CHECK(!rig.moves.empty() && rig.moves.back().row == under->entry());
    const auto shown = rowsOf(*rig.view);
    const auto twin = std::ranges::find(shown, nested, &QuietRow::entry);
    TEST_CHECK(twin != shown.end());
    rig.click(centerOf(*twin));
    TEST_CHECK(rig.activations.empty());
    TEST_CHECK(rig.clicks.size() == 2 && rig.clicks[1].entry == nested);
  }

  // A press held while the listing changes is no click, even when released over the row with the pressed id.
  void testNewListingDropsAHeldPress() {
    const Listed first;
    const Listed second("big", 10);
    Rig rig;
    rig.show(first.content());
    const auto nested = first.id("nested");
    rig.press(centerOf(rowNamed(*rig.view, "nested")));
    rig.show(second.content());
    const auto shown = rowsOf(*rig.view);
    const auto twin = std::ranges::find(shown, nested, &QuietRow::entry);
    TEST_CHECK(twin != shown.end());
    rig.release(centerOf(*twin));
    TEST_CHECK(rig.clicks.empty() && rig.activations.empty());
  }

  void testWheelMovesTheHover() {
    const Listed listed("big", 300);
    Rig rig;
    rig.show(listed.content());
    const auto at = centerOf(rowNamed(*rig.view, "f00005"));
    rig.move(at);
    rig.layout();
    TEST_CHECK((hoveredNames(*rig.view) == std::vector<std::string>{"f00005"}));
    for (int notch = 0; notch < 4; ++notch) {
      rig.wheel(at);
    }
    rig.layout();
    TEST_CHECK(rig.firstShown() != "f00000");
    const auto* under = rowUnder(*rig.view, at);
    TEST_CHECK(under != nullptr && under->nameLabel().text() != "f00005");
    TEST_CHECK((hoveredNames(*rig.view) == std::vector<std::string>{under->nameLabel().text()}));
    TEST_CHECK(rig.moves.back().row == under->entry());
    TEST_NEAR(rig.moves.back().at.y, at.y, 1e-3);
  }

  // Rests the pointer at `at` and runs the window's tooltip presenter until it shows; false when nothing shows
  // within five seconds.
  bool restTooltip(Rig& rig, TooltipPresenter& presenter, Center at) {
    rig.move(at);
    rig.layout();
    presenter.resume();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline) { // bounded by the deadline
      TimerManager::instance().tick();
      presenter.sync(rig.renderer, rig.root, at.x, at.y, {rig.root.width(), rig.root.height()});
      if (presenter.visible()) {
        return true;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return false;
  }

  // A row's tooltip names it and sits by that row, also far down a scrolled column, not by the header.
  void testTooltipSitsByItsRow() {
    const Listed listed("big", 300);
    Rig rig;
    rig.show(listed.content());
    const auto top = centerOf(rowNamed(*rig.view, "f00003"));
    for (int notch = 0; notch < 4; ++notch) {
      rig.wheel(top);
    }
    TEST_CHECK(rig.firstShown() != "f00000");
    const auto* row = rowUnder(*rig.view, {.x = top.x, .y = 20 + rig.height - 40});
    TEST_CHECK(row != nullptr);
    const std::string name = row->nameLabel().text();
    float rowX = 0;
    float rowY = 0;
    Node::absolutePosition(row, rowX, rowY);
    const float rowBottom = rowY + row->height();
    TooltipPresenter presenter([] {});
    TEST_CHECK(restTooltip(rig, presenter, centerOf(row)));
    TEST_CHECK(hasText(presenter, name));
    const bool below = presenter.y() >= rowBottom && presenter.y() <= rowBottom + Style::spaceSm;
    const bool above =
        presenter.y() + presenter.height() <= rowY && presenter.y() + presenter.height() >= rowY - Style::spaceMd;
    TEST_CHECK(below || above);
    presenter.dismiss();
  }
  // A change that moves something lays out; a mark that only recolors does not (workbench-view-hover).
  void testPinToggleLaysOut() {
    Listed listed;
    Rig rig;
    auto content = listed.content();
    rig.show(content);
    rig.root.clearDirty();
    content.pinned = listed.id("other");
    rig.view->setContent(content, ++rig.contentSerial);
    TEST_CHECK(rig.view->layoutDirty());
    rig.layout();
    rig.root.clearDirty();
    content.pinned = std::nullopt;
    rig.view->setContent(content, ++rig.contentSerial);
    TEST_CHECK(rig.view->layoutDirty());
  }

  void testShareBarAppearingLaysOut() {
    Listed listed;
    Rig rig;
    rig.show(listed.content(1));
    rig.root.clearDirty();
    rig.shares[listed.id("nested")] = 0.5;
    rig.view->setContent(listed.content(2), ++rig.contentSerial);
    TEST_CHECK(rig.view->layoutDirty());
    rig.layout();
    TEST_CHECK(rowNamed(*rig.view, "nested")->share().has_value());
  }

  void testRowTextChangeLaysOut() {
    Listed listed;
    Rig rig;
    const auto& model = listed.columns.model(0);
    luciole::QuietRow row(rig.icons, 0);
    row.bind(*model.entry(listed.id("nested")), {}, std::nullopt, 13);
    row.arrange(rig.renderer, {0, 0, 200, 24});
    row.clearDirty();
    row.bind(*model.entry(listed.id("nested")), {.hovered = true}, std::nullopt, 13);
    TEST_CHECK(!row.layoutDirty()); // the same name and size: colors only
    row.bind(*model.entry(listed.id("other")), {}, std::nullopt, 13);
    TEST_CHECK(row.layoutDirty());
    row.arrange(rig.renderer, {0, 0, 200, 24});
    row.clearDirty();
    row.bind(*model.entry(listed.id("other")), {}, std::nullopt, 12);
    TEST_CHECK(row.layoutDirty());
  }

  void testHeaderCountAndNoticeChangesLayOut() {
    Listed listed("a", 7);
    Rig rig;
    rig.show(listed.content(1));
    const auto folder = listed.columns.location(0);
    listed.follow("big");
    auto counted = listed.content(2);
    counted.folder = folder; // the same title; only the count differs
    rig.root.clearDirty();
    rig.view->setContent(counted, ++rig.contentSerial);
    TEST_CHECK(rig.view->layoutDirty());
    rig.layout();
    TEST_CHECK(hasText(*rig.view, "7"));
    rig.root.clearDirty();
    rig.view->setContent(counted, ++rig.contentSerial);
    TEST_CHECK(!rig.view->layoutDirty()); // nothing the header shows changed

    Listed noticed("empty", 0);
    Rig other;
    auto empty = noticed.content(1);
    other.show(empty);
    TEST_CHECK(other.view->notice() == QuietNotice::Empty);
    noticed.follow("missing"); // a folder that no longer exists shows the Gone notice
    auto gone = noticed.content(2);
    gone.folder = empty.folder; // the same title; only the notice differs
    other.root.clearDirty();
    other.view->setContent(gone, ++other.contentSerial);
    TEST_CHECK(other.view->notice() == QuietNotice::Gone);
    TEST_CHECK(other.view->layoutDirty());
  }

} // namespace

int main() {
  testTextSizeRule();
  testRowsShowTheListingInOrder();
  testTextStaysBelowTheListAtEveryWidth();
  testPointerReportsTheRow();
  testClicksActivationPinAndContext();
  testNewListingForgetsClicksAndHover();
  testNewListingDropsAHeldPress();
  testWheelMovesTheHover();
  testTooltipSitsByItsRow();
  testPinToggleLaysOut();
  testShareBarAppearingLaysOut();
  testRowTextChangeLaysOut();
  testHeaderCountAndNoticeChangesLayOut();
  std::println("quiet column view checks passed");
}
