#include "engine_editor_rig.h"
#include "scene_capture.h"
#include "test_check.h"
#include "ui/palette.h"

#include <print>
#include <string>

// Markdown is styled in the engine's editor as in Luciole's own: bold, italic, and a shade behind code.
namespace {
  using namespace luciole::test::engine;

  // Lines: 0 text with every style, 2 the fence, 3 code with marks that are not Markdown there, 4 the fence's end.
  constexpr auto kText = "xx **xx** *xx* `xx` xx\n\n```python\n**xx** xx\n```\n";

  struct Looks {
    ::test::GlPixels pixels;
    const Rig& rig;

    // Pixels of the shade in the cells [from, to) of a line.
    std::size_t shaded(std::uint32_t line, std::uint32_t from, std::uint32_t to) const {
      return pixelsOf(pixels, cells(line, from, to), rig.scale, shade(), 2);
    }
    static Pixel shade() { return luciole::test::tiles::bytesOf(colorForRole(ColorRole::SurfaceContainerHigh)); }
    LayoutRect cells(std::uint32_t line, std::uint32_t from, std::uint32_t to) const {
      const auto first = rig.view->cellRect(line, from);
      TEST_CHECK(first.has_value());
      return {
          .x = first->x,
          .y = first->y,
          .width = first->width * static_cast<float>(to - from),
          .height = first->height,
      };
    }
    // The picture of the cells, as which pixels differ from the background.
    std::string ink(std::uint32_t line, std::uint32_t from, std::uint32_t to) const {
      const auto at = cells(line, from, to);
      const auto back = pixels.at(static_cast<int>(at.x), static_cast<int>(at.y));
      std::string out;
      for (int y = static_cast<int>(at.y); y < static_cast<int>(at.y + at.height); ++y) {
        for (int x = static_cast<int>(at.x); x < static_cast<int>(at.x + at.width); ++x) {
          out += luciole::test::tiles::distance(pixels.at(x, y), back) > 80 ? '#' : '.';
        }
      }
      return out;
    }
  };

  std::size_t lit(const std::string& ink) { return static_cast<std::size_t>(std::ranges::count(ink, '#')); }

  void stylesMarkdown(::test::SceneCapture& capture) {
    Rig rig(capture, kText, "notes.md");
    rig.view->setTextSize(20);
    rig.width = 600;
    const Looks looks{.pixels = rig.settle(), .rig = rig};
    keep(looks.pixels, "engine-editor-markdown", 2);
    // The code span, the fence's language and the code inside are shaded; the rest is not.
    TEST_CHECK(looks.shaded(0, 15, 19) > 0);
    TEST_CHECK(looks.shaded(2, 3, 9) > 0);
    TEST_CHECK(looks.shaded(3, 0, 9) > 0);
    TEST_CHECK(looks.shaded(0, 0, 14) == 0);
    TEST_CHECK(looks.shaded(2, 0, 3) == 0);
    TEST_CHECK(looks.shaded(4, 0, 3) == 0);
    // Bold covers more than the same letters plain, and italic stands otherwise.
    const auto plain = looks.ink(0, 0, 2);
    const auto bold = looks.ink(0, 5, 7);
    const auto italic = looks.ink(0, 11, 13);
    std::println("lit: plain {}, bold {}, italic {}", lit(plain), lit(bold), lit(italic));
    TEST_CHECK(lit(bold) > lit(plain) * 115 / 100);
    TEST_CHECK(italic != plain);
  }

  // Text of another language has none of it.
  void leavesOtherTextAlone(::test::SceneCapture& capture) {
    Rig rig(capture, "x = \"`xx`\"\n", "notes.py");
    const Looks looks{.pixels = rig.settle(), .rig = rig};
    TEST_CHECK(looks.shaded(0, 0, 10) == 0);
  }

  // What is typed above a code block moves its shade with it.
  void followsAnEdit(::test::SceneCapture& capture) {
    Rig rig(capture, "one\n```\ncode\n```\ntwo\n", "notes.md");
    rig.focus();
    TEST_CHECK((Looks{.pixels = rig.settle(), .rig = rig}.shaded(2, 0, 4) > 0));
    rig.key(XKB_KEY_Return);
    const Looks looks{.pixels = rig.settle(), .rig = rig};
    TEST_CHECK(looks.shaded(3, 0, 4) > 0);
    TEST_CHECK(looks.shaded(1, 0, 3) == 0);
    TEST_CHECK(looks.shaded(5, 0, 3) == 0);
  }

  // Lines shown far below the others, past a large fold, have the same styles.
  void stylesBelowALargeFold(::test::SceneCapture& capture) {
    std::string source = "# A\n";
    for (int i = 0; i < 600; ++i) {
      source += "text\n";
    }
    source += "# B\n\n```python\n**xx** xx\n```\n";
    Rig rig(capture, source, "notes.md");
    rig.focus();
    rig.settle();
    rig.key(XKB_KEY_bracketleft, KeyMod::Ctrl | KeyMod::Shift);
    const Looks looks{.pixels = rig.settle(), .rig = rig};
    TEST_CHECK(rig.view->lineHidden(600) && !rig.view->lineHidden(604));
    TEST_CHECK(looks.shaded(603, 3, 9) > 0);
    TEST_CHECK(looks.shaded(604, 0, 9) > 0);
    // The marks in the code are not Markdown's.
    TEST_CHECK(lit(looks.ink(604, 2, 4)) == lit(looks.ink(604, 7, 9)));
  }

  // A very long text stays unstyled, as reading its blocks after every edit would stall the typing.
  void leavesAVeryLongTextUnstyled(::test::SceneCapture& capture) {
    for (const std::uint32_t lines : {19'000U, 21'000U}) {
      std::string source = "```\ncode\n```\n";
      for (std::uint32_t i = 3; i < lines; ++i) {
        source += "text\n";
      }
      Rig rig(capture, source, "notes.md");
      const Looks looks{.pixels = rig.settle(), .rig = rig};
      TEST_CHECK((looks.shaded(1, 0, 4) > 0) == (lines < 20'000));
    }
  }

  // Wherever the breaks fall, a span that starts a row is styled like any other.
  void startsABrokenRow(::test::SceneCapture& capture) {
    Rig rig(capture, "one two three `xx` four five six `yy` seven eight\n", "notes.md");
    rig.view->setWrapped(true);
    for (int width = 140; width <= 320; width += 20) {
      rig.width = width;
      const Looks looks{.pixels = rig.settle(), .rig = rig};
      TEST_CHECK(looks.shaded(0, 15, 17) > 0);
      TEST_CHECK(looks.shaded(0, 34, 36) > 0);
    }
  }

  // A style goes on in the rows a long line is broken into.
  void goesOnInBrokenLines(::test::SceneCapture& capture) {
    Rig rig(capture, "`one two three four five six seven eight`\n", "notes.md");
    rig.width = 200;
    rig.view->setWrapped(true);
    const Looks looks{.pixels = rig.settle(), .rig = rig};
    TEST_CHECK(looks.shaded(0, 30, 34) > 0);
  }
} // namespace

int main() {
  if (!program()) {
    return 77;
  }
  std::string reason;
  const auto capture = ::test::SceneCapture::create(reason);
  if (!capture) {
    std::println("skipped: {}", reason);
    return 77;
  }
  setPalette(luciole::test::tiles::testPalette());
  stylesMarkdown(*capture);
  leavesOtherTextAlone(*capture);
  followsAnEdit(*capture);
  stylesBelowALargeFold(*capture);
  leavesAVeryLongTextUnstyled(*capture);
  goesOnInBrokenLines(*capture);
  startsABrokenRow(*capture);
  std::println("engine-editor-markdown: all checks passed");
  return 0;
}
