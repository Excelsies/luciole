#include "text_tile_view_select_rig.h"

#include <cmath>
#include <print>
#include <string>

// Select and copy in a text tile view: the pointer and the keys as the seat delivers them, the clipboard read back, the
// bands checked against the layout's own boxes.
namespace {
  using namespace luciole;
  using namespace luciole::test::tiles;

  constexpr TextPosition at(std::size_t line, std::size_t column) {
    return {.block = 0, .line = line, .column = column};
  }

  // Pixels within a hair of `color`: the glyphs' edges blend through nearby colors, the bands are flat.
  std::size_t tight(const ::test::GlPixels& pixels, const Color& color) {
    const auto wanted = bytesOf(color);
    std::size_t count = 0;
    for (int y = 0; y < pixels.height; ++y) {
      for (int x = 0; x < pixels.width; ++x) {
        count += distance(pixels.at(x, y), wanted) < 6 ? 1 : 0;
      }
    }
    return count;
  }

  // The boxes the layout gives for a range, as the bands should be, in logical pixels.
  void bandsAre(SelectRig& rig, const TextPosition& from, const TextPosition& to, std::size_t expected) {
    const auto layout = rig.layout();
    const auto boxes = layout->selectionBoxes(from, to, 0, layout->height());
    TEST_CHECK(boxes.size() == expected);
    TEST_CHECK(rig.rig.view->bandCount() == boxes.size());
    const double s = rig.rig.scale;
    for (std::size_t i = 0; i < boxes.size() && i < rig.rig.view->bandCount(); ++i) {
      const auto band = rig.rig.view->bandRect(i);
      TEST_NEAR(band.x * s, boxes[i].x, 1.0);
      TEST_NEAR(band.y * s, boxes[i].y, 1.0);
      TEST_NEAR(band.width * s, boxes[i].width, 2.0);
      TEST_NEAR(band.height * s, boxes[i].height, 2.0);
    }
  }

  void dragSelectsCopiesAndDrawsBands(::test::SceneCapture& capture) {
    SelectRig rig(capture);
    rig.show(textOf(kCode, "a.cpp"));
    rig.drag(rig.point(at(0, 4)), rig.point(at(2, 7)));
    rig.copy();
    TEST_CHECK(rig.copied() == "alpha = 1;\nint beta = 2;\nint gam");
    bandsAre(rig, at(0, 4), at(2, 7), 3);
    // Over the tiles, in the selection color: PrimaryContainer 3C3C48 half over the background 1C1C24.
    const auto pixels = rig.rig.frame();
    const auto half = tight(pixels, rgbHex(0x2C2C36));
    TEST_CHECK(half > 400);
    TEST_CHECK(tight(pixels, palette.primaryContainer) * 10 < half);
  }

  void aPressAloneSelectsNothing(::test::SceneCapture& capture) {
    SelectRig rig(capture);
    rig.show(textOf(kCode, "a.cpp"));
    rig.clipboard.text = "kept";
    rig.click(rig.point(at(1, 3)));
    rig.copy();
    TEST_CHECK(rig.copied() == "kept");
    TEST_CHECK(rig.rig.view->bandCount() == 0);
  }

  void shiftWithAPressExtends(::test::SceneCapture& capture) {
    SelectRig rig(capture);
    rig.show(textOf(kCode, "a.cpp"));
    rig.click(rig.point(at(0, 4)));
    rig.held = KeyMod::Shift;
    rig.click(rig.point(at(1, 8)));
    rig.held = 0;
    rig.copy();
    TEST_CHECK(rig.copied() == "alpha = 1;\nint beta");
    // Without Shift, a press elsewhere starts over.
    rig.click(rig.point(at(3, 4)));
    rig.copy();
    TEST_CHECK(rig.copied() == "alpha = 1;\nint beta");
    TEST_CHECK(rig.rig.view->bandCount() == 0);
  }

  void controlACopiesEverythingShown(::test::SceneCapture& capture) {
    SelectRig rig(capture);
    rig.show(textOf(kCode, "a.cpp"));
    rig.click(rig.point(at(0, 0)));
    rig.key(XKB_KEY_a, KeyMod::Ctrl);
    rig.copy();
    TEST_CHECK(rig.copied() == "int alpha = 1;\nint beta = 2;\nint gamma = 3;\nint delta = 4;");
    TEST_CHECK(rig.rig.view->bandCount() == 4);
  }

  void shiftArrowsHomeAndEndMoveTheCaret(::test::SceneCapture& capture) {
    SelectRig rig(capture);
    rig.show(textOf(kCode, "a.cpp"));
    rig.click(rig.point(at(1, 4)));
    for (int i = 0; i < 3; ++i) {
      rig.key(XKB_KEY_Right, KeyMod::Shift);
    }
    rig.copy();
    TEST_CHECK(rig.copied() == "bet");
    rig.key(XKB_KEY_Down, KeyMod::Shift);
    rig.copy();
    TEST_CHECK(rig.copied() == "beta = 2;\nint gam");
    rig.key(XKB_KEY_End, KeyMod::Shift);
    rig.copy();
    TEST_CHECK(rig.copied() == "beta = 2;\nint gamma = 3;");
    rig.key(XKB_KEY_Home, KeyMod::Shift);
    rig.copy();
    TEST_CHECK(rig.copied() == "beta = 2;\n");
    rig.key(XKB_KEY_Up, KeyMod::Shift);
    rig.copy();
    TEST_CHECK(rig.copied() == "int ");
    rig.key(XKB_KEY_Left, KeyMod::Shift);
    rig.copy();
    TEST_CHECK(rig.copied() == "\nint ");
    // The arrows alone are not the view's.
    TEST_CHECK(!rig.rig.view->selectionKey(XKB_KEY_Down, 0));
  }

  void escapeClearsAndCopyWithNothingDoesNothing(::test::SceneCapture& capture) {
    SelectRig rig(capture);
    rig.show(textOf(kCode, "a.cpp"));
    rig.drag(rig.point(at(0, 4)), rig.point(at(1, 4)));
    TEST_CHECK(rig.rig.view->bandCount() == 2);
    rig.key(XKB_KEY_Escape);
    TEST_CHECK(rig.rig.view->bandCount() == 0);
    rig.clipboard.text = "kept";
    rig.copy();
    TEST_CHECK(rig.copied() == "kept");
    // Nothing selected: Escape is not the view's.
    TEST_CHECK(!rig.rig.view->selectionKey(XKB_KEY_Escape, 0));
  }

  void wrappedProseGivesABandPerRowAndCopiesItsText(::test::SceneCapture& capture) {
    SelectRig rig(capture);
    const std::string prose =
        "A paragraph long enough to wrap onto several rows of this narrow view, because it keeps on going well past "
        "the width of the page it is shown in.\n";
    rig.show(textOf(prose, "notes.md"));
    rig.click(rig.point(at(0, 0)));
    rig.key(XKB_KEY_a, KeyMod::Ctrl);
    rig.copy();
    TEST_CHECK(rig.copied() + "\n" == prose);
    const auto boxes = rig.layout()->selectionBoxes(at(0, 0), at(0, prose.size() - 1), 0, rig.layout()->height());
    TEST_CHECK(boxes.size() >= 3);
    TEST_CHECK(rig.rig.view->bandCount() == boxes.size());
  }

  void aTableCopiesCellsWithTabs(::test::SceneCapture& capture) {
    SelectRig rig(capture);
    rig.show(textOf("| Name | Size |\n|------|-----:|\n| a | 1 |\n| b | 22 |\n", "notes.md"));
    rig.click(rig.point(at(0, 0)));
    rig.key(XKB_KEY_a, KeyMod::Ctrl);
    rig.copy();
    TEST_CHECK(rig.copied() == "Name\tSize\na\t1\nb\t22");
  }

  void printedJsonAndRenderedMarkdownCopyWhatIsShown(::test::SceneCapture& capture) {
    SelectRig rig(capture);
    rig.show(textOf(R"({"a":1,"b":[true,null]})", "data.json"));
    rig.click(rig.point(at(0, 0)));
    rig.key(XKB_KEY_a, KeyMod::Ctrl);
    rig.copy();
    TEST_CHECK(rig.copied() != R"({"a":1,"b":[true,null]})");
    TEST_CHECK(rig.copied().starts_with("{\n"));
    TEST_CHECK(rig.copied().contains("  \"a\": 1,"));
    rig.show(textOf("# Title\n\nSome *prose* here.\n", "notes.md"));
    rig.click(rig.point(at(0, 0)));
    rig.key(XKB_KEY_a, KeyMod::Ctrl);
    rig.copy();
    TEST_CHECK(rig.copied().starts_with("Title"));
    TEST_CHECK(rig.copied().contains("Some prose here."));
    TEST_CHECK(!rig.copied().contains('#') && !rig.copied().contains('*'));
  }

  void aHexDumpAndAWordsOnlyViewTakeNoSelection(::test::SceneCapture& capture) {
    SelectRig rig(capture);
    rig.show(textOf(
        std::string(
            "\x7F"
            "ELF\x02\x01\x01\x00",
            8
        ),
        "program"
    ));
    rig.clipboard.text = "kept";
    rig.key(XKB_KEY_a, KeyMod::Ctrl);
    rig.copy();
    TEST_CHECK(rig.copied() == "kept");
    TEST_CHECK(rig.rig.view->bandCount() == 0);
    TEST_CHECK(!rig.rig.view->selectionKey(XKB_KEY_a, KeyMod::Ctrl));
  }

  void aNewDocumentStartsWithNothingSelected(::test::SceneCapture& capture) {
    SelectRig rig(capture);
    rig.show(textOf(kCode, "a.cpp"));
    rig.drag(rig.point(at(0, 0)), rig.point(at(3, 3)));
    TEST_CHECK(rig.rig.view->bandCount() == 4);
    rig.show(textOf("other one\nother two\nother three\nother four\n", "b.cpp"));
    TEST_CHECK(rig.rig.view->bandCount() == 0);
    rig.clipboard.text = "kept";
    rig.copy();
    TEST_CHECK(rig.copied() == "kept");
    rig.key(XKB_KEY_a, KeyMod::Ctrl);
    rig.copy();
    TEST_CHECK(rig.copied() == "other one\nother two\nother three\nother four");
  }

  // The caret's row is inside the viewport: the view's scroll position, the viewport and the layout's own box agree.
  bool caretRowIsInView(SelectRig& rig, const TextPosition& caret) {
    const auto box = rig.layout()->characterBox(caret);
    TEST_CHECK(box.has_value());
    const double s = rig.rig.scale;
    const double top = rig.rig.view->scrollY();
    return box->y / s >= top - 0.5 && (box->y + box->height) / s <= top + rig.rig.view->height() + 0.5;
  }

  // A selection extended by key past the viewport's bottom scrolls with it, and back up.
  void aKeyThatMovesTheCaretScrollsItIntoView(::test::SceneCapture& capture) {
    SelectRig rig(capture);
    std::string many;
    for (int i = 0; i < 300; ++i) {
      many += "int line" + std::to_string(i) + " = 1;\n";
    }
    rig.show(textOf(many, "a.cpp"));
    rig.click(rig.point(at(0, 0)));
    TEST_CHECK(rig.rig.view->scrollY() == 0.0F);
    for (int i = 0; i < 60; ++i) {
      rig.key(XKB_KEY_Down, KeyMod::Shift);
    }
    TEST_CHECK(rig.rig.view->scrollY() > 0.0F);
    TEST_CHECK(caretRowIsInView(rig, at(60, 0)));
    for (int i = 0; i < 60; ++i) {
      rig.key(XKB_KEY_Up, KeyMod::Shift);
    }
    // Back at the first line, the view is scrolled to that line's top: the document's margin above it stays out of
    // sight.
    const auto first = rig.layout()->characterBox(at(0, 0));
    TEST_CHECK(first.has_value());
    TEST_NEAR(rig.rig.view->scrollY(), first->y / rig.rig.scale, 0.5);
    TEST_CHECK(caretRowIsInView(rig, at(0, 0)));
  }

  // Shift+End on a line wider than the view scrolls sideways to the end of the line, and Home back.
  void aLongLineIsFollowedSideways(::test::SceneCapture& capture) {
    SelectRig rig(capture);
    rig.show(textOf("int " + std::string(120, 'x') + " = 1;\nshort\n", "a.cpp"));
    TEST_CHECK(rig.rig.view->maxScrollX() > 0.0F);
    rig.click(rig.point(at(0, 0)));
    rig.key(XKB_KEY_End, KeyMod::Shift);
    TEST_CHECK(rig.rig.view->scrollX() > 0.0F);
    const auto box = rig.layout()->characterBox(at(0, 120 + 4 + 5));
    TEST_CHECK(box.has_value());
    const double s = rig.rig.scale;
    TEST_CHECK(box->x / s >= rig.rig.view->scrollX() - 0.5 && box->x / s <= rig.rig.view->scrollX() + rig.rig.width);
    rig.key(XKB_KEY_Home, KeyMod::Shift);
    const auto start = rig.layout()->characterBox(at(0, 0));
    TEST_CHECK(start.has_value());
    TEST_NEAR(rig.rig.view->scrollX(), start->x / s, 0.5); // the line's own start; its margin stays out of sight
  }

  // Wrapped prose has no sideways scroll, and a key that moves the caret leaves it at zero.
  void proseIsNotScrolledSideways(::test::SceneCapture& capture) {
    SelectRig rig(capture);
    rig.show(textOf(std::string(2000, 'w') + "\nnext line\n", "notes.txt"));
    TEST_CHECK(rig.rig.view->maxScrollX() == 0.0F);
    rig.click(rig.point(at(0, 0)));
    rig.key(XKB_KEY_End, KeyMod::Shift);
    TEST_CHECK(rig.rig.view->scrollX() == 0.0F);
  }
} // namespace

int main() {
  std::string reason;
  const auto capture = ::test::SceneCapture::create(reason);
  if (!capture) {
    std::println("skipped: {}", reason);
    return ::test::kSkipExitCode;
  }
  setPalette(testPalette());
  dragSelectsCopiesAndDrawsBands(*capture);
  aPressAloneSelectsNothing(*capture);
  shiftWithAPressExtends(*capture);
  controlACopiesEverythingShown(*capture);
  shiftArrowsHomeAndEndMoveTheCaret(*capture);
  escapeClearsAndCopyWithNothingDoesNothing(*capture);
  wrappedProseGivesABandPerRowAndCopiesItsText(*capture);
  aTableCopiesCellsWithTabs(*capture);
  printedJsonAndRenderedMarkdownCopyWhatIsShown(*capture);
  aHexDumpAndAWordsOnlyViewTakeNoSelection(*capture);
  aNewDocumentStartsWithNothingSelected(*capture);
  aKeyThatMovesTheCaretScrollsItIntoView(*capture);
  aLongLineIsFollowedSideways(*capture);
  proseIsNotScrolledSideways(*capture);
  std::println("text-tile-view-select: all checks passed");
  return 0;
}
