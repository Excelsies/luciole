#include "desktop_palette_fixtures.h"
#include "diff_view_rig.h"
#include "ui/color_mix.h"

#include <csignal>

using namespace luciole::test::diff;
namespace incant = luciole::incant;
using luciole::test::tiles::distance;

namespace {
  constexpr const char* kOlder = "fn main() {\n"
                                 "    let width = 40;\n"
                                 "    let name = \"old\";\n"
                                 "    print(name);\n"
                                 "}\n";
  constexpr const char* kNewer = "fn main() {\n"
                                 "    let width = 80;\n"
                                 "    let name = \"old\";\n"
                                 "    // said twice\n"
                                 "    print(name);\n"
                                 "    print(name);\n"
                                 "}\n";

  LayoutRect wide(LayoutRect at, float width) {
    at.width = width;
    return at;
  }

  // Removed lines come before the added ones, each on its color with the changed words marked more strongly, a sign and
  // the line numbers of its text beside it.
  void showsChangesBelowEachOther(::test::SceneCapture& capture, float scale) {
    Rig rig(capture, kOlder, kNewer, "a.rs");
    rig.scale = scale;
    const auto pixels = rig.settle();
    keep(pixels, "diff-inline", scale);
    TEST_CHECK(rig.rows() == "=0,0 -1 +1 =2,2 +3 +4 =3,5 =4,6");
    TEST_CHECK(rig.view->summary() == (DiffSummary{.changes = 2, .added = 3, .removed = 1}));
    const auto& colors = rig.view->colors();
    const auto count = [&](const LayoutRect& at, const Color& color, int near = 6) {
      return pixelsOf(pixels, at, scale, bytesOf(color), near);
    };
    const auto removed = rig.cell(DiffSide::Older, 1, 16); // the 4 of 40
    const auto added = rig.cell(DiffSide::Newer, 1, 16);
    TEST_CHECK(count(removed, colors.removedWord) > 10 && count(removed, colors.removedLine) == 0);
    TEST_CHECK(count(added, colors.addedWord) > 10 && count(added, colors.addedLine) == 0);
    TEST_CHECK(count(rig.cell(DiffSide::Older, 1, 6), colors.removedLine) > 10);
    TEST_CHECK(count(rig.cell(DiffSide::Newer, 1, 6), colors.addedLine) > 10);
    TEST_CHECK(count(rig.cell(DiffSide::Newer, 0, 3), palette.surfaceContainerLow) > 10);
    // Keywords keep the color of the syntax, on both kinds of line.
    TEST_CHECK(count(wide(rig.cell(DiffSide::Newer, 0, 0), removed.width * 2), palette.primary, 90) > 4);
    // The sign stands left of the text, on the color of its line.
    const auto sign = [&](LayoutRect at, std::uint32_t byte) {
      at.x -= at.width * static_cast<float>(byte + 2);
      return at;
    };
    TEST_CHECK(count(sign(removed, 16), colors.removedSign, 60) > 1);
    TEST_CHECK(count(sign(added, 16), colors.addedSign, 60) > 1);
    TEST_CHECK(count(sign(rig.cell(DiffSide::Newer, 0, 0), 0), palette.surfaceContainerLow) > 20);
    TEST_CHECK(rig.inView == (std::vector<std::optional<std::size_t>>{0}));
  }

  void showsChangesSideBySide(::test::SceneCapture& capture) {
    Rig rig(capture, kOlder, kNewer, "a.rs");
    rig.view->setSideBySide(true);
    const auto pixels = rig.settle();
    keep(pixels, "diff-side-by-side", 1);
    TEST_CHECK(rig.view->sideBySide() && rig.rows().starts_with("=0,0 1|1 =2,2 .|3"));
    const auto older = rig.cell(DiffSide::Older, 1, 16);
    const auto newer = rig.cell(DiffSide::Newer, 1, 16);
    TEST_CHECK(older.y == newer.y);
    TEST_NEAR(newer.x - older.x, 350.0F, 1.0F);
    const auto& colors = rig.view->colors();
    TEST_CHECK(pixelsOf(pixels, older, 1, bytesOf(colors.removedWord), 6) > 10);
    TEST_CHECK(pixelsOf(pixels, newer, 1, bytesOf(colors.addedWord), 6) > 10);
    // Nothing stands beside the added line.
    auto blank = rig.view->rowRect(3);
    blank.width = 340;
    TEST_CHECK(
        pixelsOf(pixels, blank, 1, bytesOf(colors.blank), 6)
        >= static_cast<std::size_t>(blank.height * blank.width) - 400
    );
    // Too narrow for two, the texts go below each other, and come back with the room.
    rig.width = 260;
    (void)rig.settle();
    TEST_CHECK(!rig.view->sideBySide() && !rig.view->sideBySideFits());
    rig.width = 700;
    (void)rig.settle();
    TEST_CHECK(rig.view->sideBySide());
  }

  // The color of a row does not cut what a character of the row above has below its cell: a letter with two dots under
  // it reaches there at some sizes of the text, in fonts whose underscore never does.
  void keepsWhatReachesDown(::test::SceneCapture& capture) {
    const std::string reaching = "g\u0323\u0323\n";
    const auto text = numbered(0, 40);
    const auto with = [&](const std::string& first, const std::string& changed) {
      return first + changed + "\n" + first + "\n" + first + text;
    };
    Rig rig(capture, with(reaching, ""), with(reaching, " "));
    Rig without(capture, with(" \n", ""), with(" \n", " ")); // the same rows with nothing that reaches
    bool below = false;
    for (int tenths = 120; tenths < 160; tenths += 2) {
      rig.view->setTextSize(static_cast<float>(tenths) / 10);
      without.view->setTextSize(static_cast<float>(tenths) / 10);
      const auto pixels = rig.settle();
      const auto bare = without.settle();
      // What the same character puts under its cell, above a changed line, an empty one and a fold.
      const auto under = [&](std::uint32_t line) {
        const auto at = rig.cell(DiffSide::Newer, line, 0);
        std::size_t count = 0;
        for (int y = static_cast<int>(at.y + at.height); y < static_cast<int>(at.y + at.height) + 2; ++y) {
          for (int x = static_cast<int>(at.x); x < static_cast<int>(at.x + at.width); ++x) {
            count += pixels.at(x, y) != bare.at(x, y) ? 1 : 0;
          }
        }
        return count;
      };
      below = below || under(2) > 0;
      TEST_CHECK(under(0) == under(2) && under(4) >= under(2));
    }
    TEST_CHECK(below);
  }

  // Unchanged lines away from every change take one row, which opens a part at a time or all at once.
  void foldsWhatDidNotChange(::test::SceneCapture& capture) {
    const auto text = numbered(0, 100);
    Rig rig(capture, text + "a\n" + text, text + "b\n" + text);
    auto pixels = rig.settle();
    keep(pixels, "diff-folds", 1);
    TEST_CHECK(rig.rows() == "~97 =97,97 =98,98 =99,99 -100 +100 =101,101 =102,102 =103,103 ~97");
    TEST_CHECK(pixelsOf(pixels, rig.view->rowRect(0), 1, bytesOf(rig.view->colors().fold), 6) > 5000);
    const auto press = [&](std::uint32_t row, float x) {
      const auto at = rig.view->rowRect(row);
      rig.click(x, at.y + (at.height / 2));
      (void)rig.settle();
    };
    // At the text's start only the end of the fold can grow toward the change, and what was read stays where it was.
    press(0, 10);
    TEST_CHECK(rig.view->rowLayout().row(0).hidden == 77);
    rig.view->scrollTo(0, rig.view->maxScrollY());
    (void)rig.settle();
    press(rig.view->rowLayout().rows() - 1, 10);
    TEST_CHECK(rig.view->rowLayout().row(rig.view->rowLayout().rows() - 1).hidden == 77);
    rig.view->scrollTo(0, 0);
    (void)rig.settle();
    press(0, 300);
    TEST_CHECK(rig.view->rowLayout().row(0).kind == DiffRowKind::Same);
    TEST_CHECK(rig.view->rowLayout().rowOf(DiffSide::Newer, 100) == 101U);
  }

  // Only the lines in view and a few beside them are held, with the changed words of their changes, whatever the size
  // of the texts.
  void holdsWhatIsInView(::test::SceneCapture& capture) {
    std::string before;
    std::string after;
    for (int i = 0; i < 20'000; ++i) {
      before += std::format("line {}\n", i);
      after += i % 10 == 0 ? std::format("other {}\n", i) : std::format("line {}\n", i);
    }
    Rig rig(capture, before, after);
    (void)rig.settle();
    TEST_CHECK(rig.view->summary()->changes == 2000);
    const auto inView = static_cast<std::size_t>(400 / rig.view->rowRect(0).height);
    std::size_t most = 0;
    const auto changesAtFirst = rig.view->changesHeld();
    std::size_t mostChanges = 0;
    for (const double part : {0.0, 0.3, 0.5, 0.9, 1.0}) {
      rig.view->scrollTo(0, part * rig.view->maxScrollY());
      (void)rig.settle();
      most = std::max(most, rig.view->linesHeld());
      mostChanges = std::max(mostChanges, rig.view->changesHeld());
    }
    TEST_CHECK(most > inView && most < 3 * (inView + 40));
    TEST_CHECK(changesAtFirst > 0 && mostChanges <= 2 * changesAtFirst);
  }

  void ignoresBlanksAndNamesLineBreaks(::test::SceneCapture& capture) {
    Rig rig(capture, "a\nb  c\nd\n", "a\nb c\nd\n");
    (void)rig.settle();
    TEST_CHECK(rig.view->summary()->changes == 1);
    rig.view->setIgnoreBlanks(true);
    Pump::until([&] { return rig.comparisons == 2; });
    (void)rig.settle();
    TEST_CHECK(rig.view->summary()->changes == 0 && rig.inView.back() == std::nullopt);
    rig.view->setIgnoreBlanks(false);
    Pump::until([&] { return rig.comparisons == 3; });
    TEST_CHECK(rig.view->summary()->changes == 1);

    // A choice made while the texts are compared: the answer to the first question is not taken for one to the second.
    Rig early(capture, "a\nb  c\nd\n", "a\nb c\nd\n");
    early.view->setIgnoreBlanks(true);
    (void)early.settle();
    TEST_CHECK(early.comparisons == 1 && early.view->summary()->changes == 0);

    // The words after a line take room that a text without them does not.
    const auto notes = [&](std::string before, std::string after, const char* name) {
      Rig broken(capture, std::move(before), std::move(after));
      const auto pixels = broken.settle();
      keep(pixels, name, 1);
      TEST_CHECK(broken.view->summary()->onlyLineBreaks);
      std::vector<bool> noted;
      for (const auto side : {DiffSide::Older, DiffSide::Newer}) {
        auto at = broken.cell(side, 1, 0);
        at.x += at.width * 3;
        at.width *= 20;
        const auto& colors = broken.view->colors();
        const auto fill = bytesOf(side == DiffSide::Older ? colors.removedLine : colors.addedLine);
        // No word changed, so the lines have the lighter color only.
        TEST_CHECK(
            pixelsOf(pixels, at, 1, bytesOf(side == DiffSide::Older ? colors.removedWord : colors.addedWord), 6) == 0
        );
        noted.push_back(pixelsOf(pixels, at, 1, fill, 6) < static_cast<std::size_t>(at.width * at.height) - 12);
      }
      return noted;
    };
    TEST_CHECK(notes("a\nb\nc\n", "a\nb\r\nc\n", "diff-line-breaks") == (std::vector{true, true}));
    TEST_CHECK(notes("a\nb\n", "a\nb", "diff-no-last-break") == (std::vector{true, true}));
  }

  void showsEmptyTexts(::test::SceneCapture& capture) {
    Rig added(capture, "", "one\ntwo\n");
    (void)added.settle();
    TEST_CHECK(added.rows() == "+0 +1" && added.view->summary()->added == 2);
    TEST_CHECK(added.view->nextChange() && !added.view->nextChange());
    Rig removed(capture, "one\ntwo", "");
    (void)removed.settle();
    TEST_CHECK(removed.rows() == "-0 -1" && removed.view->summary()->removed == 2);
    Rig empty(capture, "", "");
    (void)empty.settle();
    TEST_CHECK(empty.rows().empty() && empty.view->summary()->changes == 0);
    TEST_CHECK(!empty.view->nextChange() && !empty.view->previousChange() && !empty.copied());
    empty.click(50, 50);
    TEST_CHECK(empty.key(XKB_KEY_a, KeyMod::Ctrl) && !empty.copied());
    Rig same(capture, numbered(0, 50), numbered(0, 50));
    (void)same.settle();
    TEST_CHECK(same.rows() == "~50" && same.view->summary()->changes == 0);
  }

  // A byte order mark is in no line, so only the summary tells of it.
  void tellsOfAByteOrderMark(::test::SceneCapture& capture) {
    const std::string mark = "\xEF\xBB\xBF";
    Rig rig(capture, "one\ntwo\n", mark + "one\ntwo\n");
    (void)rig.settle();
    TEST_CHECK(rig.view->summary() == (DiffSummary{.startMark = DiffStartMark::Added}));
    rig.view->replaceNewer("one\nthree\n");
    Pump::until([&] { return rig.view->summary()->changes == 1; });
    TEST_CHECK(rig.view->summary()->startMark == DiffStartMark::Same);
    Rig gone(capture, mark + "one\n", "one\n");
    (void)gone.settle();
    TEST_CHECK(gone.view->summary() == (DiffSummary{.startMark = DiffStartMark::Removed}));
    Rig both(capture, mark + "one\n", mark + "one\n");
    (void)both.settle();
    TEST_CHECK(both.view->summary() == DiffSummary{});
  }

  // The newer text is what it is given to the byte, other line breaks included.
  void takesOverLineBreaks(::test::SceneCapture& capture) {
    Rig rig(capture, "one\ntwo\n", "one\ntwo\n");
    (void)rig.settle();
    rig.view->replaceNewer("one\r\ntwo\r\n");
    Pump::until([&] { return rig.comparisons == 2; });
    TEST_CHECK(rig.view->summary()->changes == 1 && rig.view->summary()->onlyLineBreaks);
  }

  // Another newer text shows its own changes, and what was read stays where it is on the screen.
  void followsANewerText(::test::SceneCapture& capture) {
    const auto before = numbered(0, 400);
    auto after = before;
    for (int line = 20; line < 400; line += 20) {
      const auto old = std::format("line {}\n", line);
      after.replace(after.find(old), old.size(), std::format("line {} changed\n", line));
    }
    Rig rig(capture, before, after);
    (void)rig.settle();
    rig.view->reveal(DiffSide::Newer, 200);
    (void)rig.settle();
    const auto place = rig.cell(DiffSide::Newer, 201, 0).y;
    TEST_CHECK(rig.view->scrollY() > 0);
    rig.view->replaceNewer("added at the start\nand one more\n" + after);
    Pump::until([&] { return rig.comparisons == 2; });
    (void)rig.settle();
    TEST_CHECK(rig.view->summary()->changes == 20 && rig.view->newerLines() == 402);
    TEST_NEAR(rig.cell(DiffSide::Newer, 203, 0).y, place, 0.6F);
    // Texts that come faster than they are compared: the last one counts.
    rig.view->replaceNewer("first\n" + after);
    rig.view->replaceNewer("second\nthird\n" + after);
    rig.view->replaceNewer(before);
    Pump::until([&] { return rig.view->summary()->changes == 0; });
    (void)rig.settle();
    TEST_CHECK(rig.view->newerLines() == 400 && rig.view->rowLayout().rows() == 1);
    // One without what was read, and then none at all.
    rig.view->replaceNewer("short\n");
    Pump::until([&] { return rig.view->summary()->removed == 400; });
    (void)rig.settle();
    rig.view->replaceNewer("");
    Pump::until([&] { return rig.view->newerLines() == 0; });
    (void)rig.settle();
  }

  // Every text reads on every color a line can have, and the colors of the two sides are told apart, in every palette.
  void readsInEveryPalette(::test::SceneCapture& capture) {
    const auto before = palette;
    Rig rig(capture, kOlder, kNewer, "a.rs");
    (void)rig.settle();
    for (const auto& theme : desktop_palette_fixtures::fixtures()) {
      setPalette(theme.palette);
      const auto& colors = rig.view->colors();
      for (const auto& fill : {colors.removedLine, colors.removedWord, colors.addedLine, colors.addedWord}) {
        if (luciole::contrastRatio(palette.onSurface, fill) < 4.5F) {
          std::println("{}: {:.2f}", theme.name, luciole::contrastRatio(palette.onSurface, fill));
        }
        TEST_CHECK(luciole::contrastRatio(palette.onSurface, fill) >= 4.5F);
      }
      TEST_CHECK(luciole::contrastRatio(colors.removedSign, colors.removedLine) >= 4.5F);
      TEST_CHECK(luciole::contrastRatio(colors.addedSign, colors.addedLine) >= 4.5F);
      TEST_CHECK(luciole::oklabDistance(colors.removedWord, colors.removedLine) > 0.015F);
      TEST_CHECK(luciole::oklabDistance(colors.addedWord, colors.addedLine) > 0.015F);
      if (luciole::oklabDistance(colors.removedLine, colors.addedLine) <= 0.01F) {
        std::println("{}: the lines look alike", theme.name);
      }
      TEST_CHECK(luciole::oklabDistance(colors.removedLine, colors.addedLine) > 0.01F);
    }
    setPalette(before);
    (void)rig.settle();
  }

  // Selected text takes the color for text on the selection where its own is lost there, and so do the words after a
  // line and the row of a fold.
  void selectsInReadableColors(::test::SceneCapture& capture) {
    const auto before = palette;
    auto distinct = luciole::test::tiles::testPalette();
    distinct.primaryContainer = rgbHex(0xC07070);   // quiet text is hard to read on it
    distinct.onPrimaryContainer = rgbHex(0x0000A0); // no other role has it
    setPalette(distinct);
    const auto& on = distinct.onPrimaryContainer;
    Color own; // of quiet text here, which is lighter than the palette's so that it is read on every row
    ::test::GlPixels pixels;
    const auto has = [&](const LayoutRect& at, const Color& color) { return pixelsOf(pixels, at, 1, bytesOf(color)); };

    const auto lines = numbered(0, 60);
    Rig rig(capture, "// old note\n" + lines + "// end\n", "// new note\n" + lines + "// END", "a.rs");
    const auto& colors = rig.view->colors();
    luciole::RowPainter painter;
    painter.readPalette(
        std::array{
            distinct.surfaceContainerLow, colors.removedLine, colors.removedWord, colors.addedLine, colors.addedWord,
            colors.fold
        }
    );
    own = painter.quietColor();
    (void)rig.settle();
    const auto fold = rig.view->rowRect(rig.foldRow());
    pixels = rig.settle();
    TEST_CHECK(has(fold, own) > 4 && has(fold, on) == 0);
    rig.view->reveal(DiffSide::Newer, 61);
    (void)rig.settle();
    TEST_CHECK(rig.key(XKB_KEY_a, KeyMod::Ctrl));
    pixels = rig.settle();
    keep(pixels, "diff-selected-colors", 1);
    const auto word = [&](DiffSide side, std::uint32_t line, std::uint32_t from, std::uint32_t to) {
      auto at = rig.cell(side, line, from);
      at.width *= static_cast<float>(to - from);
      return at;
    };
    for (const auto side : {DiffSide::Older, DiffSide::Newer}) {
      TEST_CHECK(has(word(side, 0, 0, 11), on) > 4 && has(word(side, 0, 0, 11), own) == 0);
      TEST_CHECK(has(word(side, 61, 0, 6), on) > 4 && has(word(side, 61, 0, 6), own) == 0);
    }
    TEST_CHECK(has(rig.view->rowRect(rig.foldRow()), on) > 4 && has(rig.view->rowRect(rig.foldRow()), own) == 0);
    // Only a part of one line: what is beside it is as it was.
    rig.dragFrom(rig.placeOf(DiffSide::Newer, 0, 3), rig.placeOf(DiffSide::Newer, 0, 6));
    pixels = rig.settle();
    TEST_CHECK(has(word(DiffSide::Newer, 0, 3, 6), on) > 2 && has(word(DiffSide::Newer, 0, 3, 6), own) == 0);
    TEST_CHECK(has(word(DiffSide::Newer, 0, 7, 11), own) > 2 && has(word(DiffSide::Newer, 0, 7, 11), on) == 0);
    TEST_CHECK(has(rig.view->rowRect(rig.foldRow()), on) == 0);

    // The words that tell of a line's break stand on a selection that goes on past the line, and beside one that ends
    // with it.
    Rig broken(capture, "a\nb\nc\n", "a\nb\r\nc\n");
    (void)broken.settle();
    const auto note = [&] {
      auto at = broken.cell(DiffSide::Newer, 1, 0);
      at.x += at.width * 3;
      at.width *= 6;
      return at;
    };
    broken.dragFrom(broken.placeOf(DiffSide::Newer, 1, 0), broken.placeOf(DiffSide::Newer, 2, 1));
    pixels = broken.settle();
    TEST_CHECK(has(note(), on) > 2 && has(note(), own) == 0);
    broken.dragFrom(broken.placeOf(DiffSide::Newer, 1, 0), broken.placeOf(DiffSide::Newer, 1, 1));
    pixels = broken.settle();
    TEST_CHECK(has(note(), own) > 2 && has(note(), on) == 0);
    setPalette(before);
  }

  void recolors(::test::SceneCapture& capture) {
    const auto before = palette;
    Rig rig(capture, kOlder, kNewer, "a.rs");
    (void)rig.settle();
    const auto asked = rig.framesAsked;
    auto other = palette;
    other.surfaceContainerLow = rgbHex(0xF4F0E8);
    other.onSurface = rgbHex(0x201C18);
    other.error = rgbHex(0xB3261E);
    setPalette(other);
    TEST_CHECK(rig.framesAsked > asked);
    const auto pixels = rig.settle();
    TEST_CHECK(distance(pixels.at(690, 390), bytesOf(other.surfaceContainerLow)) < 6);
    const auto fill = bytesOf(rig.view->colors().removedLine);
    TEST_CHECK(pixelsOf(pixels, rig.cell(DiffSide::Older, 1, 6), 1, fill, 6) > 10);
    TEST_CHECK(fill[0] > 200);
    setPalette(before);
  }

  // One that shows all it has asks for no frame, and one that is hidden holds no mesh and no texture.
  void restsAndHides(::test::SceneCapture& capture) {
    Rig rig(capture, kOlder, kNewer, "a.rs");
    (void)rig.settle();
    const auto asked = rig.framesAsked;
    for (int i = 0; i < 100; ++i) {
      Pump::pump();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    TEST_CHECK(rig.framesAsked == asked && rig.view->quads() > 50 && rig.view->textureBytes() > 0);
    rig.view->setShown(false);
    TEST_CHECK(rig.view->quads() == 0 && rig.view->textureBytes() == 0 && !rig.key(XKB_KEY_F7));
    rig.view->replaceNewer("other\n");
    Pump::until([&] { return rig.comparisons == 2; });
    TEST_CHECK(rig.framesAsked == asked && rig.view->quads() == 0);
    rig.view->setShown(true);
    (void)rig.settle();
    TEST_CHECK(rig.view->quads() > 10 && rig.view->newerLines() == 1);
  }

  void saysThatTheEngineStopped(::test::SceneCapture& capture) {
    Rig rig(capture, kOlder, kNewer);
    (void)rig.settle();
    TEST_CHECK(rig.view->failure().empty());
    (void)::kill(rig.engine->pid(), SIGKILL);
    Pump::until([&] { return !rig.view->failure().empty(); });
    TEST_CHECK(rig.comparisons == 2);
    rig.view->replaceNewer("other\n");
    rig.view->setIgnoreBlanks(true);
    TEST_CHECK(rig.view->nextChange() && !rig.copied());
    (void)rig.settle();
  }

  // More characters than the largest texture holds: the view comes to rest without those that have no place, and draws
  // the lines it is scrolled to whole.
  void restsWithMoreThanATextureHolds(::test::SceneCapture& capture) {
    std::string text;
    const auto add = [&](std::uint32_t character, bool ends) {
      std::string out(6, '\0');
      out.resize(static_cast<std::size_t>(g_unichar_to_utf8(character, out.data())));
      text += out + (ends ? "\n" : "");
    };
    for (std::uint32_t i = 0; i < 2000; ++i) {
      add(0x4E00 + i, (i + 1) % 40 == 0);
    }
    for (std::uint32_t i = 0; i < 50; ++i) {
      add(0xAC00 + i, true);
    }
    Rig rig(capture, "", std::move(text));
    rig.width = 3000;
    rig.height = 2000;
    rig.scale = 2;
    rig.view->setTextSize(DiffView::kMaxTextSize);
    const auto settle = [&] {
      (void)rig.frame();
      Pump::until([&] {
        rig.view->update();
        return rig.view->settled();
      });
      return rig.view->quads();
    };
    settle();
    TEST_CHECK(rig.view->textureBytes() == 2048U * 2048U * 4U);
    const auto asked = rig.framesAsked;
    for (int i = 0; i < 20; ++i) {
      rig.view->update();
    }
    TEST_CHECK(rig.framesAsked == asked && rig.view->settled());
    rig.view->scrollTo(0, rig.view->maxScrollY());
    const auto shown = settle();
    rig.view->setShown(false); // which lets the texture go
    rig.view->setShown(true);
    TEST_CHECK(rig.view->textureBytes() < 2048U * 2048U * 4U && shown > 20 && settle() == shown);
  }
} // namespace

int main() {
  if (!program()) {
    return 0;
  }
  std::string reason;
  const auto capture = ::test::SceneCapture::create(reason);
  if (!capture) {
    std::println("skipped: {}", reason);
    return 77;
  }
  setPalette(luciole::test::tiles::testPalette());
  for (const float scale : {1.0F, 1.5F}) {
    showsChangesBelowEachOther(*capture, scale);
  }
  showsChangesSideBySide(*capture);
  keepsWhatReachesDown(*capture);
  foldsWhatDidNotChange(*capture);
  holdsWhatIsInView(*capture);
  ignoresBlanksAndNamesLineBreaks(*capture);
  showsEmptyTexts(*capture);
  tellsOfAByteOrderMark(*capture);
  takesOverLineBreaks(*capture);
  followsANewerText(*capture);
  readsInEveryPalette(*capture);
  selectsInReadableColors(*capture);
  recolors(*capture);
  restsAndHides(*capture);
  restsWithMoreThanATextureHolds(*capture);
  saysThatTheEngineStopped(*capture);
  return 0;
}
