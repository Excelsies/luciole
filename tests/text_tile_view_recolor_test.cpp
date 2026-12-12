#include "text_tile_view_rig.h"

#include <print>
#include <stdexcept>
#include <string>
#include <vector>

// A document whose colors arrive after it was shown: the layout, the scroll position and the tiles stay.
namespace {
  using namespace luciole;
  using namespace luciole::test::tiles;

  std::string words(int count) {
    std::string out;
    for (int i = 0; i < count; ++i) {
      out += std::format("word {} of the text\n", i);
    }
    return out;
  }

  // The document `plain` as the external highlighter would have it: every "word" a keyword.
  TextDocument keywordsIn(const TextDocument& plain, int count) {
    std::vector<formats::ColorSpan> colors;
    std::size_t at = 0;
    for (int i = 0; i < count; ++i) {
      colors.push_back({.begin = at, .end = at + 4, .role = formats::StyleRole::Keyword});
      at += std::format("word {} of the text\n", i).size();
    }
    auto colored = plain;
    colored.document =
        std::make_shared<const formats::StyledDocument>(formats::styledText(*plain.shownText, plain.kind, {}, colors));
    return colored;
  }

  std::size_t keywordInk(const ::test::GlPixels& pixels) { return inkOfColor(pixels, palette.primary); }

  TextDocument unknownText(int count) {
    auto document = textOf(words(count), "notes");
    TEST_CHECK(document.unknownLanguage && document.shownText != nullptr);
    return document;
  }

  void colorsArriveWithoutMovingTheText(::test::SceneCapture& capture) {
    constexpr int kLines = 400;
    Rig rig(capture);
    const auto plain = unknownText(kLines);
    rig.view->show(plain);
    const auto before = rig.settle();
    TEST_CHECK(keywordInk(before) == 0);
    rig.view->scrollTo(0, 1500);
    rig.settle();
    const float scrolled = rig.view->scrollY();
    const auto geometry = rig.view->geometry();
    TEST_CHECK(scrolled > 1000);

    rig.view->recolor(keywordsIn(plain, kLines));
    const auto after = rig.settle();
    TEST_CHECK(keywordInk(after) > 0);
    TEST_NEAR(rig.view->scrollY(), scrolled, 0.0F);
    TEST_CHECK(rig.view->geometry() == geometry);
  }

  void theOldTilesStayUntilTheNewOnesCover(::test::SceneCapture& capture) {
    Rig rig(capture);
    const auto plain = unknownText(100);
    rig.view->show(plain);
    rig.settle();
    rig.view->recolor(keywordsIn(plain, 100));
    // Not a blank frame: the tiles on screen are held until the recolored ones are in.
    const auto frame = rig.frame();
    TEST_CHECK(inkIn(frame, 0, rig.width, 0, rig.height - 1) > 0);
    rig.settle();
  }

  void anotherShapeIsRefused(::test::SceneCapture& capture) {
    Rig rig(capture);
    const auto plain = unknownText(50);
    rig.view->show(plain);
    rig.settle();
    const auto expectRefusal = [&](const TextDocument& other) {
      bool threw = false;
      try {
        rig.view->recolor(other);
      } catch (const std::invalid_argument&) {
        threw = true;
      }
      TEST_CHECK(threw);
    };
    expectRefusal(keywordsIn(unknownText(60), 60)); // more lines
    auto notText = plain;
    notText.state = TextDocumentState::NotText;
    expectRefusal(notText);
    auto none = plain;
    none.document.reset();
    expectRefusal(none);
    expectRefusal(textOf("other text of the same\nlength as nothing here\n", "notes")); // another text
    rig.settle();
  }

  void recoloringAHiddenViewShowsTheColorsWhenShownAgain(::test::SceneCapture& capture) {
    Rig rig(capture);
    const auto plain = unknownText(80);
    rig.view->show(plain);
    rig.settle();
    rig.view->setShown(false);
    rig.view->recolor(keywordsIn(plain, 80));
    rig.view->setShown(true);
    TEST_CHECK(keywordInk(rig.settle()) > 0);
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
  colorsArriveWithoutMovingTheText(*capture);
  theOldTilesStayUntilTheNewOnesCover(*capture);
  anotherShapeIsRefused(*capture);
  recoloringAHiddenViewShowsTheColorsWhenShownAgain(*capture);
  std::println("text-tile-view-recolor: all checks passed");
  return 0;
}
