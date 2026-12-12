#include "quiet_column_view_rig.h"
#include "share_bar_probe.h"
#include "state_palette.h"
#include "ui/controls/box.h"

#include <algorithm>

namespace {
  using namespace quiet_rig;
  using luciole::QuietColumnContent;
  using luciole::test::StatePalette;

  Color fillOf(const luciole::QuietRow* row) { return row->background().style().fill; }
  Color nameOf(const luciole::QuietRow* row) { return row->nameLabel().color(); }
  const Color kNone = resolveColorSpec(clearColorSpec());

  // Hover is the app's Hover role under the row's whole cell, with OnHover text.
  void testHoverUsesTheHoverRoles() {
    const StatePalette colors;
    Listed listed;
    Rig rig;
    rig.show(listed.content());
    TEST_CHECK(fillOf(rowNamed(*rig.view, "other")) == kNone);
    rig.move(centerOf(rowNamed(*rig.view, "other")));
    rig.layout();
    TEST_CHECK(fillOf(rowNamed(*rig.view, "other")) == palette.hover);
    TEST_CHECK(nameOf(rowNamed(*rig.view, "other")) == palette.onHover);
    TEST_CHECK(fillOf(rowNamed(*rig.view, "nested")) == kNone);
    rig.move({.x = 1500, .y = 1500});
    rig.layout();
    TEST_CHECK(fillOf(rowNamed(*rig.view, "other")) == kNone);
  }

  // The entry another pane points at is drawn like upstream's Miller path entry, also under the pointer.
  void testLinkedRowIsAPrimaryContainer() {
    const StatePalette colors;
    Listed listed;
    Rig rig;
    QuietColumnContent content = listed.content();
    content.linked = listed.id("other");
    rig.show(content);
    TEST_CHECK(fillOf(rowNamed(*rig.view, "other")) == palette.primaryContainer);
    TEST_CHECK(nameOf(rowNamed(*rig.view, "other")) == palette.onPrimaryContainer);
    rig.move(centerOf(rowNamed(*rig.view, "other")));
    rig.layout();
    TEST_CHECK(fillOf(rowNamed(*rig.view, "other")) == palette.primaryContainer);
    TEST_CHECK(fillOf(rowNamed(*rig.view, "nested")) == kNone);
  }

  // The lead bar marks the row the next column follows: a Box in Primary beside the row's background.
  bool leadShown(const luciole::QuietRow* row) {
    return std::ranges::any_of(row->children(), [row](const auto& child) {
      const auto* box = dynamic_cast<const Box*>(child.get());
      return box != nullptr && box != &row->background() && box->visible() && box->style().fill == palette.primary;
    });
  }

  // The entry the next column follows has no upstream counterpart: with the pointer elsewhere it takes the highlighted
  // row's roles. Under the pointer it takes the Hover look like every other row, and keeps its lead bar; a row another
  // pane points at beats both.
  void testFollowedRowIsASecondaryContainerUntilThePointerIsOnIt() {
    const StatePalette colors;
    Listed listed;
    Rig rig;
    QuietColumnContent content = listed.content();
    content.followed = listed.id("nested");
    content.linked = listed.id("other");
    rig.show(content);
    TEST_CHECK(fillOf(rowNamed(*rig.view, "nested")) == palette.secondaryContainer);
    TEST_CHECK(nameOf(rowNamed(*rig.view, "nested")) == palette.onSecondaryContainer);
    TEST_CHECK(leadShown(rowNamed(*rig.view, "nested")));
    TEST_CHECK(fillOf(rowNamed(*rig.view, "other")) == palette.primaryContainer);
    TEST_CHECK(!leadShown(rowNamed(*rig.view, "other")));
    rig.move(centerOf(rowNamed(*rig.view, "nested")));
    rig.layout();
    TEST_CHECK(fillOf(rowNamed(*rig.view, "nested")) == palette.hover);
    TEST_CHECK(nameOf(rowNamed(*rig.view, "nested")) == palette.onHover);
    TEST_CHECK(leadShown(rowNamed(*rig.view, "nested")));
    rig.move(centerOf(rowNamed(*rig.view, "other")));
    rig.layout();
    TEST_CHECK(fillOf(rowNamed(*rig.view, "nested")) == palette.secondaryContainer);
    TEST_CHECK(fillOf(rowNamed(*rig.view, "other")) == palette.primaryContainer);
    content.linked = listed.id("nested"); // linked and followed and under the pointer: linked wins
    rig.show(content);
    rig.move(centerOf(rowNamed(*rig.view, "nested")));
    rig.layout();
    TEST_CHECK(fillOf(rowNamed(*rig.view, "nested")) == palette.primaryContainer);
    TEST_CHECK(leadShown(rowNamed(*rig.view, "nested")));
  }

  // The share bar's track is SurfaceContainerHigh on a plain row. On a row with a fill (the pointer's, linked or
  // followed) it is Surface, which stands apart from each of those fills in every palette.
  void testShareTrackStaysVisibleUnderHover() {
    const StatePalette colors;
    palette.surface = rgba(0.05F, 0.05F, 0.05F);
    palette.surfaceContainerHigh = rgba(0.25F, 0.25F, 0.30F);
    Listed listed;
    Rig rig;
    rig.shares[listed.id("other")] = 0.5;
    QuietColumnContent content = listed.content();
    rig.show(content);
    const auto track = [&] { return luciole::test::shareTrackOf(*rowNamed(*rig.view, "other")); };
    TEST_CHECK(track() == palette.surfaceContainerHigh);
    rig.move(centerOf(rowNamed(*rig.view, "other")));
    rig.layout();
    TEST_CHECK(fillOf(rowNamed(*rig.view, "other")) == palette.hover);
    TEST_CHECK(track() == palette.surface);
    content.linked = listed.id("other");
    rig.show(content);
    rig.move(centerOf(rowNamed(*rig.view, "other")));
    rig.layout();
    TEST_CHECK(fillOf(rowNamed(*rig.view, "other")) == palette.primaryContainer);
    TEST_CHECK(track() == palette.surface);
    content.linked = std::nullopt;
    content.followed = listed.id("other");
    rig.show(content);
    rig.move(centerOf(rowNamed(*rig.view, "nested")));
    rig.layout();
    TEST_CHECK(fillOf(rowNamed(*rig.view, "other")) == palette.secondaryContainer);
    TEST_CHECK(track() == palette.surface);
    rig.move(centerOf(rowNamed(*rig.view, "other")));
    rig.layout();
    TEST_CHECK(fillOf(rowNamed(*rig.view, "other")) == palette.hover);
    TEST_CHECK(track() == palette.surface);
  }

  // A row's background covers its whole cell: the main list has no inset around hover and selection fills.
  void testBackgroundFillsTheWholeRow() {
    Listed listed;
    Rig rig;
    rig.show(listed.content());
    const auto* row = rowNamed(*rig.view, "other");
    TEST_NEAR(row->background().x(), 0, 1e-3);
    TEST_NEAR(row->background().y(), 0, 1e-3);
    TEST_NEAR(row->background().width(), row->width(), 1e-3);
    TEST_NEAR(row->background().height(), row->height(), 1e-3);
  }
} // namespace

int main() {
  testHoverUsesTheHoverRoles();
  testLinkedRowIsAPrimaryContainer();
  testFollowedRowIsASecondaryContainerUntilThePointerIsOnIt();
  testShareTrackStaysVisibleUnderHover();
  testBackgroundFillsTheWholeRow();
  std::println("quiet column view look checks passed");
}
