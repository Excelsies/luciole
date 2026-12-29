#include "app/page/column_menu_entry.h"
#include "i18n/i18n.h"
#include "test_check.h"
#include "workbench/column_plan.h"

#include <print>

namespace {
  using luciole::columnMenuEntry;
  using luciole::DetailsColumn;
  using luciole::DetailsColumnVisibility;
  using luciole::kDefaultDetailsColumnWidths;
  using luciole::ViewMode;

  std::string leftOut(const char* labelKey) {
    return i18n::tr("workbench.columns-menu.left-out", "label", i18n::tr(labelKey));
  }

  // A media column a Workbench list has no room for is greyed as any other column, in its submenus too.
  void aColumnThatDoesNotFitIsGreyed() {
    DetailsColumnVisibility chosen;
    chosen.duration = true;
    const auto narrow = luciole::workbench::fitListColumns(600, chosen, kDefaultDetailsColumnWidths);
    const auto entry = columnMenuEntry(DetailsColumn::Duration, ViewMode::Workbench, narrow, chosen);
    TEST_CHECK(!entry.enabled && entry.checkmark && entry.toggleState == 1);
    TEST_CHECK(entry.label == leftOut("common.duration"));
    TEST_CHECK(entry.id == static_cast<int>(DetailsColumn::Duration) + 1 && !entry.glyph.empty());
  }

  void otherColumnsCanBeChanged() {
    DetailsColumnVisibility chosen;
    chosen.duration = true;
    const auto narrow = luciole::workbench::fitListColumns(600, chosen, kDefaultDetailsColumnWidths);
    const auto unchosen = columnMenuEntry(DetailsColumn::Artist, ViewMode::Workbench, narrow, chosen);
    TEST_CHECK(unchosen.enabled && unchosen.toggleState == 0);
    TEST_CHECK(unchosen.label == i18n::tr("common.artist"));
    const auto list = columnMenuEntry(DetailsColumn::Duration, ViewMode::List, narrow, chosen);
    TEST_CHECK(list.enabled && list.toggleState == 1 && list.label == i18n::tr("common.duration"));
    const auto wide = luciole::workbench::fitListColumns(2000, chosen, kDefaultDetailsColumnWidths);
    TEST_CHECK(columnMenuEntry(DetailsColumn::Duration, ViewMode::Workbench, wide, chosen).enabled);
  }
} // namespace

int main() {
  aColumnThatDoesNotFitIsGreyed();
  otherColumnsCanBeChanged();
  std::println("column menu entry checks passed");
  return 0;
}
