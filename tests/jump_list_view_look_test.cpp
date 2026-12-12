#include "jump_list_view_rig.h"
#include "state_palette.h"
#include "ui/controls/box.h"

#include <xkbcommon/xkbcommon-keysyms.h>

namespace {
  using namespace luciole::test::jump_rig;
  using luciole::test::StatePalette;

  Color fillOf(const JumpRowTile* row) { return row->background().style().fill; }
  const Color kNone = resolveColorSpec(clearColorSpec());

  // Ends with the pointer as the last input, which is where every other test expects the modality to be.
  struct PointerAfter {
    ~PointerAfter() { InputDispatcher::notePointerPress(); }
  };

  void testHoverUsesTheHoverRoles() {
    const StatePalette colors;
    Rig rig;
    rig.show({.list = fixtureList()});
    TEST_CHECK(fillOf(rowAt(*rig.view, "a/y")) == kNone);
    rig.move(centerOf(rowAt(*rig.view, "a/y")));
    TEST_CHECK(fillOf(rowAt(*rig.view, "a/y")) == palette.hover);
    TEST_CHECK(rowAt(*rig.view, "a/y")->nameLabel().color() == palette.onHover);
    TEST_CHECK(rowAt(*rig.view, "a/y")->pathLabel().color() == palette.onHover);
    TEST_CHECK(rowAt(*rig.view, "a/y")->valueLabel().color() == palette.onHover);
    TEST_CHECK(fillOf(rowAt(*rig.view, "a/x")) == kNone);
  }

  void testLinkedRowIsAPrimaryContainer() {
    const StatePalette colors;
    Rig rig;
    auto list = fixtureList();
    const auto linked = std::ranges::find(list.rows, std::string("a/x/deep"), &JumpRow::path)->id;
    rig.show({.list = list, .linked = linked});
    const auto* row = rowAt(*rig.view, "a/x/deep");
    TEST_CHECK(fillOf(row) == palette.primaryContainer);
    TEST_CHECK(row->nameLabel().color() == palette.onPrimaryContainer);
    TEST_CHECK(row->pathLabel().color() == palette.onPrimaryContainer);
    rig.move(centerOf(row));
    TEST_CHECK(fillOf(rowAt(*rig.view, "a/x/deep")) == palette.primaryContainer);
    TEST_CHECK(rowAt(*rig.view, "a/x/deep")->nameLabel().color() == palette.onPrimaryContainer);
  }

  // The cursor's ring is the focus ring color, drawn over every fill, and only after keyboard input.
  void testCursorRingFollowsTheKeyboard() {
    const StatePalette colors;
    const PointerAfter pointerLast;
    Rig rig;
    rig.show({.list = fixtureList()});
    rig.dispatcher.setFocus(rig.view->focusArea());
    InputDispatcher::noteKeyPress(XKB_KEY_Down);
    rig.key(XKB_KEY_Down);
    const auto* row = rowAt(*rig.view, "a/x");
    TEST_CHECK(row->cursor());
    TEST_CHECK(row->background().style().border == palette.secondary);
    TEST_CHECK(row->background().style().borderWidth == Style::focusRingWidth);
    // a pointer press ends keyboard modality: the ring goes, the cursor stays
    InputDispatcher::notePointerPress();
    rig.layout();
    row = rowAt(*rig.view, "a/x");
    TEST_CHECK(rig.view->cursor() == 0);
    TEST_CHECK(!row->cursor());
    TEST_CHECK(row->background().style().borderWidth == 0.0F);
    InputDispatcher::noteKeyPress(XKB_KEY_Down);
    rig.layout();
    TEST_CHECK(rowAt(*rig.view, "a/x")->background().style().border == palette.secondary);
  }

  void testBackgroundFillsTheWholeRow() {
    Rig rig;
    rig.show({.list = fixtureList()});
    const auto* row = rowsOf(*rig.view).front();
    TEST_NEAR(row->backgroundRect().x, 0, 1e-3);
    TEST_NEAR(row->backgroundRect().y, 0, 1e-3);
    TEST_NEAR(row->backgroundRect().width, row->width(), 1e-3);
    TEST_NEAR(row->backgroundRect().height, row->height(), 1e-3);
  }
} // namespace

int main() {
  testHoverUsesTheHoverRoles();
  testLinkedRowIsAPrimaryContainer();
  testCursorRingFollowsTheKeyboard();
  testBackgroundFillsTheWholeRow();
  std::println("jump list view look checks passed");
}
