#include "text_tile_view_select_rig.h"

#include <chrono>
#include <format>
#include <print>
#include <string>
#include <vector>

// The selection of a text tile view through layout changes (zoom, width, scroll, new colors), a long document, rest,
// the focus ring and which side takes Ctrl+C.
namespace {
  using namespace luciole;
  using namespace luciole::test;
  using namespace luciole::test::tiles;
  using Clock = std::chrono::steady_clock;

  constexpr TextPosition at(std::size_t line, std::size_t column) {
    return {.block = 0, .line = line, .column = column};
  }

  void zoomKeepsTheSameCharactersSelected(::test::SceneCapture& capture) {
    SelectRig rig(capture);
    rig.show(textOf(kCode, "a.cpp"));
    rig.drag(rig.point(at(0, 4)), rig.point(at(2, 7)));
    for (const float size : {20.0F, 8.0F, 12.0F}) {
      rig.rig.view->setTextSize(size);
      rig.rig.settle();
      rig.copy();
      TEST_CHECK(rig.copied() == "alpha = 1;\nint beta = 2;\nint gam");
      rig.expectDrawn(at(0, 4), at(2, 7), 3);
      TEST_CHECK(rig.drawn(at(0, 4), at(2, 7)).flat > 200);
    }
  }

  void aNewWidthKeepsTheSameCharactersSelected(::test::SceneCapture& capture) {
    SelectRig rig(capture);
    const std::string prose =
        "A paragraph long enough to wrap onto several rows of this view, because it keeps on going well past the width "
        "of the page it is shown in, and then some more words follow so that a narrower page needs more rows.";
    rig.show(textOf(prose + "\n", "notes.md"));
    rig.click(rig.point(at(0, 0)));
    rig.key(XKB_KEY_a, KeyMod::Ctrl);
    const auto wide = rig.drawn(at(0, 0), at(0, prose.size())).boxes;
    TEST_CHECK(wide >= 3);
    rig.expectDrawn(at(0, 0), at(0, prose.size()), wide);
    for (const int width : {250, 420}) {
      rig.rig.width = width;
      rig.rig.settle();
      rig.copy();
      TEST_CHECK(rig.copied() == prose);
      rig.expectDrawn(at(0, 0), at(0, prose.size()));
    }
    rig.rig.width = 250;
    rig.rig.settle();
    TEST_CHECK(rig.drawn(at(0, 0), at(0, prose.size())).boxes > wide);
  }

  // A long document draws the selection in the tiles in sight only, wherever they are.
  void theSelectionIsDrawnInTheTilesInSight(::test::SceneCapture& capture) {
    SelectRig rig(capture);
    rig.show(textOf(cssLines(600), "style.css"));
    rig.click(rig.point(at(0, 0)));
    for (int i = 0; i < 10; ++i) {
      rig.key(XKB_KEY_Down, KeyMod::Shift);
    }
    rig.expectDrawn(at(0, 0), at(10, 0), 10);
    rig.rig.view->scrollTo(0, 5000);
    rig.rig.settle();
    rig.expectNothingDrawn();
    rig.rig.view->scrollTo(0, 0);
    rig.rig.settle();
    rig.expectDrawn(at(0, 0), at(10, 0), 10);
    rig.key(XKB_KEY_a, KeyMod::Ctrl);
    rig.rig.view->scrollTo(0, 5000);
    rig.rig.settle();
    rig.expectDrawn(at(0, 0), at(599, 1000));
    TEST_CHECK(rig.drawn(at(0, 0), at(599, 1000)).flat > 400);
  }

  void colorsArrivingKeepTheSelection(::test::SceneCapture& capture) {
    SelectRig rig(capture);
    std::string words;
    for (int i = 0; i < 40; ++i) {
      words += std::format("word {} of the text\n", i);
    }
    auto plain = textOf(words, "notes");
    TEST_CHECK(plain.unknownLanguage && plain.shownText != nullptr);
    rig.show(plain);
    rig.drag(rig.point(at(1, 5)), rig.point(at(3, 4)));
    rig.copy();
    TEST_CHECK(rig.copied() == "1 of the text\nword 2 of the text\nword");
    std::vector<formats::ColorSpan> colors;
    std::size_t offset = 0;
    for (int i = 0; i < 40; ++i) {
      colors.push_back({.begin = offset, .end = offset + 4, .role = formats::StyleRole::Keyword});
      offset += std::format("word {} of the text\n", i).size();
    }
    auto colored = plain;
    colored.document =
        std::make_shared<const formats::StyledDocument>(formats::styledText(*plain.shownText, plain.kind, {}, colors));
    TEST_CHECK(rig.rig.view->recolor(colored));
    rig.rig.settle();
    rig.clipboard.text.reset();
    rig.copy();
    TEST_CHECK(rig.copied() == "1 of the text\nword 2 of the text\nword");
    rig.expectDrawn(at(1, 5), at(3, 4));
    TEST_CHECK(inkOfColor(rig.rig.frame(), palette.primary) > 0);
  }

  // The key returns before the tiles that draw the selection exist: they arrive from the worker on later frames.
  void aLongDocumentIsDrawnOffTheMainThread(::test::SceneCapture& capture) {
    SelectRig rig(capture);
    const auto text = cssLines(2000);
    rig.show(textOf(text, "style.css"));
    rig.click(rig.point(at(0, 0)));
    TEST_CHECK(rig.rig.view->takeKey(XKB_KEY_a, KeyMod::Ctrl));
    TEST_CHECK(!rig.rig.view->settled());
    rig.rig.settle();
    rig.expectDrawn(at(0, 0), at(1999, 1000));
    rig.copy();
    TEST_CHECK(rig.copied() == text.substr(0, text.size() - 1));
  }

  // Frames until the timer of a new layout has fired and the layout is asked for but not yet on screen.
  void intoTheRelayoutWindow(SelectRig& rig) {
    const auto deadline = Clock::now() + std::chrono::seconds(10);
    for (;;) {
      rig.rig.frame();
      if (TimerManager::instance().pollTimeoutMs() == -1) {
        break;
      }
      TEST_CHECK(Clock::now() < deadline);
    }
    TEST_CHECK(!rig.rig.view->settled()); // the window is open: the press below meets a layout about to be replaced
  }

  // A press and a drag that arrive while the layout on screen is about to be replaced start a new selection when the
  // layout settles; the old anchor takes no part.
  void aPressInTheRelayoutWindowIsKept(::test::SceneCapture& capture) {
    SelectRig rig(capture);
    const auto text = cssLines(2000);
    rig.show(textOf(text, "style.css"));
    rig.drag(rig.point(at(0, 3)), rig.point(at(2, 5)));
    rig.copy();
    TEST_CHECK(rig.copied().starts_with("le0 {"));
    rig.rig.view->setTextSize(16);
    intoTheRelayoutWindow(rig);
    const auto from = rig.point(at(6, 2));
    const auto to = rig.point(at(8, 4));
    rig.press(from);
    rig.moveTo(to);
    rig.release(to);
    rig.rig.settle();
    rig.copy();
    std::vector<std::string> lines;
    for (std::size_t begin = 0; begin < text.size();) {
      const auto end = text.find('\n', begin);
      lines.push_back(text.substr(begin, end - begin));
      begin = end + 1;
    }
    TEST_CHECK(rig.copied() == lines[6].substr(2) + "\n" + lines[7] + "\n" + lines[8].substr(0, 4));
  }

  // A hidden view lets go of its tiles and keeps its selection, which it draws again when it is shown.
  void aHiddenViewKeepsItsSelection(::test::SceneCapture& capture) {
    SelectRig rig(capture);
    rig.show(textOf(kCode, "a.cpp"));
    rig.drag(rig.point(at(0, 4)), rig.point(at(2, 7)));
    rig.rig.view->setShown(false);
    TEST_CHECK(rig.rig.view->textureBytes() == 0);
    rig.rig.view->setShown(true);
    rig.rig.settle();
    rig.expectDrawn(at(0, 4), at(2, 7), 3);
    rig.copy();
    TEST_CHECK(rig.copied() == "alpha = 1;\nint beta = 2;\nint gam");
  }

  void nothingRunsAtRest(::test::SceneCapture& capture) {
    SelectRig rig(capture);
    rig.show(textOf(kCode, "a.cpp"));
    rig.drag(rig.point(at(0, 4)), rig.point(at(2, 7)));
    rig.rig.idle(std::chrono::milliseconds(50));
    const auto asked = rig.rig.framesAsked;
    rig.rig.idle(std::chrono::milliseconds(300));
    TEST_CHECK(rig.rig.framesAsked == asked);
    TEST_CHECK(rig.rig.view->settled());
    // The same with the keyboard focus on it and the pointer resting over it.
    focusByKeyboard(rig.rig.dispatcher, rig.rig.view->inputArea());
    rig.rig.idle(std::chrono::milliseconds(50));
    const auto focused = rig.rig.framesAsked;
    rig.rig.idle(std::chrono::milliseconds(300));
    TEST_CHECK(rig.rig.framesAsked == focused);
  }

  // The pixel two rows in from the left edge, half way down: the focus ring is drawn there, and nothing else is.
  bool ringShows(SelectRig& rig) {
    const auto pixels = rig.rig.frame();
    const auto ring = bytesOf(palette.secondary);
    return distance(pixels.at(0, pixels.height / 2), ring) < 30 && distance(pixels.at(1, pixels.height / 2), ring) < 30;
  }

  void theRingShowsOnlyForKeyboardFocus(::test::SceneCapture& capture) {
    SelectRig rig(capture);
    rig.show(textOf(kCode, "a.cpp"));
    TEST_CHECK(!ringShows(rig));
    rig.click(rig.point(at(1, 3)));
    TEST_CHECK(rig.rig.dispatcher.focusedArea() == &rig.rig.view->inputArea());
    TEST_CHECK(!ringShows(rig));
    focusByKeyboard(rig.rig.dispatcher, rig.rig.view->inputArea());
    TEST_CHECK(ringShows(rig));
    rig.click(rig.point(at(1, 3)));
    TEST_CHECK(!ringShows(rig));
    // A key that moves the focus here is a keyboard press: the ring follows the modality while the focus stays.
    pressKey(rig.rig.dispatcher, rig.rig.view->inputArea(), XKB_KEY_Right, 0, KeyMod::Shift);
    TEST_CHECK(ringShows(rig));
    rig.rig.dispatcher.setFocus(nullptr);
    TEST_CHECK(!ringShows(rig));
  }

  void theFocusedViewTakesCtrlCWhateverIsSelected(::test::SceneCapture& capture) {
    SelectRig rig(capture);
    rig.show(textOf(kCode, "a.cpp"));
    rig.clipboard.text = "kept";
    // Focus on the view: Ctrl+C is taken with nothing selected (so the file list's copy never runs) and copies nothing.
    rig.click(rig.point(at(1, 3)));
    TEST_CHECK(rig.rig.view->takeKey(XKB_KEY_c, KeyMod::Ctrl));
    TEST_CHECK(rig.copied() == "kept");
    // And with a selection.
    rig.key(XKB_KEY_a, KeyMod::Ctrl);
    TEST_CHECK(rig.rig.view->takeKey(XKB_KEY_c, KeyMod::Ctrl));
    TEST_CHECK(rig.copied() == "int alpha = 1;\nint beta = 2;\nint gamma = 3;\nint delta = 4;");
    // Focus elsewhere (the file list): the view takes no key, and its selection does not reach the clipboard.
    rig.clipboard.text = "files";
    rig.rig.dispatcher.setFocus(nullptr);
    for (const auto sym : {XKB_KEY_c, XKB_KEY_a}) {
      TEST_CHECK(!rig.rig.view->takeKey(sym, KeyMod::Ctrl));
    }
    TEST_CHECK(!rig.rig.view->takeKey(XKB_KEY_Right, KeyMod::Shift));
    TEST_CHECK(rig.copied() == "files");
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
  zoomKeepsTheSameCharactersSelected(*capture);
  aNewWidthKeepsTheSameCharactersSelected(*capture);
  theSelectionIsDrawnInTheTilesInSight(*capture);
  colorsArrivingKeepTheSelection(*capture);
  aLongDocumentIsDrawnOffTheMainThread(*capture);
  aPressInTheRelayoutWindowIsKept(*capture);
  aHiddenViewKeepsItsSelection(*capture);
  nothingRunsAtRest(*capture);
  theRingShowsOnlyForKeyboardFocus(*capture);
  theFocusedViewTakesCtrlCWhateverIsSelected(*capture);
  std::println("text-tile-view-select-layout: all checks passed");
  return 0;
}
