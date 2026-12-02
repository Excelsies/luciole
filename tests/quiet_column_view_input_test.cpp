#include "quiet_column_view_rig.h"

namespace {
  using namespace quiet_rig;
  using luciole::DirectoryStatus;
  using luciole::EntryId;
  using luciole::Location;
  using luciole::QuietNotice;
  using luciole::WorkbenchEntry;
  namespace fs = std::filesystem;

  void testNewListingStartsAtTheTop() {
    const Listed first("big", 300);
    const Listed second("big", 300);
    Rig rig;
    rig.show(first.content());
    const auto at = centerOf(rowNamed(*rig.view, "f00003"));
    for (int notch = 0; notch < 4; ++notch) {
      rig.wheel(at);
    }
    TEST_CHECK(rig.firstShown() != "f00000");
    // New rows of the same listing keep the scroll.
    const auto scrolled = rig.firstShown();
    rig.show(first.content(2));
    TEST_CHECK(rig.firstShown() == scrolled);
    rig.show(second.content());
    TEST_CHECK(rig.firstShown() == "f00000");
  }

  // Keys stay with whatever had focus: a click on a row takes none.
  void testClickLeavesFocusAlone() {
    Listed listed;
    Rig rig;
    auto* list = static_cast<InputArea*>(rig.root.addChild(std::make_unique<InputArea>()));
    list->setFocusable(true);
    list->setPosition(1500, 1500);
    list->setFrameSize(100, 100);
    rig.show(listed.content());
    rig.dispatcher.setFocus(list);
    rig.click(centerOf(rowNamed(*rig.view, "b.txt")));
    TEST_CHECK(rig.clicks.size() == 1);
    TEST_CHECK(rig.dispatcher.focusedArea() == list);
  }

  // A size that is not finite reads as the body size, so it binds nothing again when the text size stays.
  void testListTextSizeThatIsNotFinite() {
    Listed listed;
    Rig rig;
    rig.show(listed.content());
    TEST_NEAR(rig.view->textSize(), 13, 1e-6);
    (void)rig.takeReads();
    for (int call = 0; call < 2; ++call) {
      rig.view->setListTextSize(std::numeric_limits<float>::quiet_NaN());
      rig.layout();
      TEST_CHECK(rig.takeReads().empty());
      TEST_NEAR(rig.view->textSize(), 13, 1e-6);
    }
    rig.view->setListTextSize(20);
    rig.layout();
    TEST_CHECK(rig.takeReads().size() == 4);
  }

  void testMarksRebindOnlyTheirRows() {
    Listed listed;
    Rig rig;
    const auto nested = listed.id("nested");
    const auto other = listed.id("other");
    const auto file = listed.id("file.txt");
    auto content = listed.content();
    rig.show(content);
    TEST_CHECK(rig.takeReads().size() == 4);
    content.followed = other;
    rig.show(content);
    TEST_CHECK((rig.takeReads() == std::map<EntryId, int>{{other, 1}}));
    TEST_CHECK(rowNamed(*rig.view, "other")->marks().followed);
    TEST_CHECK(!rowNamed(*rig.view, "nested")->marks().followed);
    content.pinned = file;
    rig.show(content);
    TEST_CHECK((rig.takeReads() == std::map<EntryId, int>{{file, 1}}));
    TEST_CHECK(rowNamed(*rig.view, "file.txt")->marks().pinned);
    TEST_CHECK(!rowNamed(*rig.view, "other")->marks().pinned);
    content.linked = nested;
    rig.show(content);
    TEST_CHECK((rig.takeReads() == std::map<EntryId, int>{{nested, 1}}));
    TEST_CHECK(rowNamed(*rig.view, "nested")->marks().linked);
    TEST_CHECK(rowNamed(*rig.view, "b.txt")->marks() == luciole::RowMarks{});
    // Moving a mark binds the row it left and the row it reached.
    content.followed = nested;
    rig.show(content);
    TEST_CHECK((rig.takeReads() == std::map<EntryId, int>{{nested, 1}, {other, 1}}));
    TEST_CHECK(!rowNamed(*rig.view, "other")->marks().followed);
    // The same serial changes nothing; a new rowsSerial binds every row.
    content.linked = other;
    rig.view->setContent(content, rig.contentSerial);
    rig.layout();
    TEST_CHECK(rig.takeReads().empty());
    TEST_CHECK(rowNamed(*rig.view, "nested")->marks().linked);
    content.rowsSerial = 2;
    rig.show(content);
    TEST_CHECK(rig.takeReads().size() == 4);
    TEST_CHECK(rowNamed(*rig.view, "other")->marks().linked);
  }

  // Selection gutters keep a 2 pixel gap around each row's background, as the main list's rows do; without them the
  // background fills the row.
  void testGuttersInsetTheRowBackground() {
    Listed listed;
    Rig rig;
    rig.show(listed.content());
    const auto* row = rowNamed(*rig.view, "other");
    TEST_NEAR(row->backgroundRect().x, 0, 1e-3);
    TEST_NEAR(row->backgroundRect().width, row->width(), 1e-3);
    rig.view->setGutters(true);
    rig.show(listed.content(2));
    row = rowNamed(*rig.view, "other");
    TEST_NEAR(row->backgroundRect().x, 2, 1e-3);
    TEST_NEAR(row->backgroundRect().y, 2, 1e-3);
    TEST_NEAR(row->backgroundRect().width, row->width() - 4, 1e-3);
    TEST_NEAR(row->backgroundRect().height, row->height() - 4, 1e-3);
  }

  void testShareBar() {
    Listed listed;
    Rig rig(1);
    rig.shares[listed.id("nested")] = 0.5;
    rig.shares[listed.id("other")] = 3;
    rig.shares[listed.id("b.txt")] = std::numeric_limits<double>::quiet_NaN();
    rig.shares[listed.id("file.txt")] = 0;
    rig.show(listed.content());
    // As tall as the bars of the operations list: 6 logical pixels.
    TEST_CHECK(rowNamed(*rig.view, "nested")->barHeight() == 6.0F);
    TEST_CHECK(rowNamed(*rig.view, "nested")->share() == 0.5F);
    TEST_CHECK(rowNamed(*rig.view, "other")->share() == 1.0F); // clamped
    TEST_CHECK(!rowNamed(*rig.view, "b.txt")->share().has_value());
    TEST_CHECK(rowNamed(*rig.view, "file.txt")->share() == 0.0F);
    rig.shares[listed.id("nested")] = 0.25;
    rig.shares.erase(listed.id("other"));
    rig.show(listed.content(2));
    TEST_CHECK(rowNamed(*rig.view, "nested")->share() == 0.25F);
    TEST_CHECK(!rowNamed(*rig.view, "other")->share().has_value());
  }

  void checkNotice(const Rig& rig, QuietNotice notice, const std::string& text) {
    TEST_CHECK(rig.view->notice() == notice);
    TEST_CHECK(rowsOf(*rig.view).empty());
    TEST_CHECK(hasText(*rig.view, text));
  }

  void testNotices() {
    Listed listed(nullptr);
    Rig rig;
    listed.columns.follow({.target = listed.fixture.folder("a")});
    rig.show(listed.content(1));
    checkNotice(rig, QuietNotice::Loading, "Loading…");
    settle(listed.source, listed.columns);
    rig.show(listed.content(2));
    TEST_CHECK(rig.view->notice() == QuietNotice::None);
    TEST_CHECK(rowsOf(*rig.view).size() == 4);
    listed.follow("empty");
    rig.show(listed.content(3));
    checkNotice(rig, QuietNotice::Empty, "This folder is empty");
    if (::geteuid() != 0) { // permission bits do not stop the superuser
      listed.follow("locked");
      rig.show(listed.content(4));
      checkNotice(rig, QuietNotice::Unreadable, "This folder could not be read");
    } else {
      std::println("skipped unreadable folder notice: running as root");
    }
    listed.follow("missing");
    rig.show(listed.content(5));
    checkNotice(rig, QuietNotice::Gone, "This folder no longer exists");
    for (const auto* label : textLabels(*rig.view)) {
      TEST_CHECK(label->fontSize() < 14);
    }
    rig.show({});
    TEST_CHECK(rig.view->notice() == QuietNotice::None && rowsOf(*rig.view).empty());
  }

  // A column with nothing to show draws no header, no pin and no outline; a column that says why has the sentence
  // alone.
  void testNothingToShow() {
    Rig rig;
    rig.show({});
    std::vector<const Button*> buttons;
    collect(*rig.view, buttons, true);
    TEST_CHECK(rig.view->blank() && rig.view->notice() == QuietNotice::None);
    TEST_CHECK(buttons.empty() && textLabels(*rig.view).empty() && rowsOf(*rig.view).empty());
    rig.show({.noFolders = true});
    buttons.clear();
    collect(*rig.view, buttons, true);
    TEST_CHECK(!rig.view->blank() && rig.view->notice() == QuietNotice::NoFolders);
    TEST_CHECK(buttons.empty() && textLabels(*rig.view).size() == 1 && hasText(*rig.view, "No folders ahead"));
    const Listed listed;
    rig.show(listed.content(1));
    buttons.clear();
    collect(*rig.view, buttons, true);
    TEST_CHECK(!rig.view->blank() && !buttons.empty() && rowsOf(*rig.view).size() == 4);
    rig.show({});
    TEST_CHECK(rig.view->blank() && rowsOf(*rig.view).empty());
  }

  void testBigListingCreatesAScreenful() {
    const Listed listed("big", kBigFolder);
    TEST_CHECK(listed.columns.model(0).rows().size() == kBigFolder);
    Rig rig;
    rig.height = 600;
    rig.show(listed.content());
    const auto shown = rowsOf(*rig.view);
    TEST_CHECK(shown.size() >= 20);
    TEST_CHECK(shown.front()->nameLabel().text() == "f00000");
    std::vector<const QuietRow*> made;
    collect(*rig.view, made, false);
    // 600 px minus the header holds 22 rows of 26 px; the grid adds at most two rows of overscan on each side.
    TEST_CHECK(made.size() <= 30);
    TEST_CHECK(std::ranges::fold_left(rig.shareReads | std::views::values, 0, std::plus{}) <= 30);
    TEST_CHECK(hasText(*rig.view, "20,000"));
    TEST_CHECK(shown.back()->nameLabel().text() < "f00030");
  }
} // namespace

int main() {
  testNewListingStartsAtTheTop();
  testClickLeavesFocusAlone();
  testListTextSizeThatIsNotFinite();
  testMarksRebindOnlyTheirRows();
  testGuttersInsetTheRowBackground();
  testShareBar();
  testNotices();
  testNothingToShow();
  testBigListingCreatesAScreenful();
  std::println("quiet column view rows checks passed");
}
