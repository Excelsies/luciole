#include "core/input/key_modifiers.h"
#include "markdown_view_rig.h"
#include "ui/controls/glyph_batch_node.h"
#include "ui/palette.h"

#include <cmath>
#include <glib.h>
#include <linux/input-event-codes.h>

// A Markdown text as it reads: what stands where, what is asked for and kept, and what a click opens.
using namespace luciole::test::engine;
namespace incant = luciole::incant;

namespace {
  constexpr std::string_view kSample = "# Notes on *Luciole*\n" // 0
                                       "\n"                     // 1
                                       "A paragraph with **strong**, *slanted*, ~~gone~~ and `code` words, a "
                                       "[page](https://example.org/a), a [file](file:///etc/passwd) and enough text "
                                       "that it goes on in a second line.\n"       // 2
                                       "\n"                                        // 3
                                       "- first\n"                                 // 4
                                       "- second\n"                                // 5
                                       "  1. inner\n"                              // 6
                                       "- [x] done\n"                              // 7
                                       "- [ ] open\n"                              // 8
                                       "\n"                                        // 9
                                       "> A quote\n"                               // 10
                                       ">\n"                                       // 11
                                       "> in two parts\n"                          // 12
                                       "\n"                                        // 13
                                       "```rust\n"                                 // 14
                                       "fn main() {\n"                             // 15
                                       "    let x = \"one\"; // two\n"             // 16
                                       "}\n"                                       // 17
                                       "```\n"                                     // 18
                                       "\n"                                        // 19
                                       "| Name | Count | Text |\n"                 // 20
                                       "|:-----|------:|:----:|\n"                 // 21
                                       "| one | 1 | a |\n"                         // 22
                                       "| two | 20000 | longer text |\n"           // 23
                                       "\n"                                        // 24
                                       "---\n"                                     // 25
                                       "\n"                                        // 26
                                       "![A picture](https://example.org/a.png)\n" // 27
                                       "\n"                                        // 28
                                       "The end.\n"                                // 29
      ;

  Pixel pixelOf(ColorRole role) { return luciole::test::tiles::bytesOf(colorForRole(role)); }

  void showsEveryKind(::test::SceneCapture& capture) {
    Shown shown(capture, kSample);
    for (const float scale : {1.0F, 1.5F}) {
      shown.scale = scale;
      const auto pixels = shown.settle();
      keep(pixels, "markdown-view", scale);
      const auto count = [&](LayoutRect at, ColorRole role, int near = 12) {
        return pixelsOf(pixels, at, scale, pixelOf(role), near);
      };

      // One under the other, in the order of the source, with room between them.
      float reached = 0;
      for (const std::uint32_t line :
           {0U, 2U, 4U, 5U, 6U, 7U, 8U, 10U, 12U, 15U, 16U, 17U, 20U, 22U, 23U, 25U, 27U, 29U}) {
        const auto at = shown.at(line);
        TEST_CHECK(at.height > 4 && at.y >= reached - 0.01F);
        reached = at.y + at.height;
      }
      TEST_CHECK(!shown.view->lineRect(1) && !shown.view->lineRect(21));
      // A heading is higher than a text of one line, and the long paragraph took more than one.
      const float line = shown.at(29).height;
      TEST_CHECK(shown.at(0).height > line * 1.3F && shown.at(2).height > line * 1.6F);
      // What a list or a quote holds stands farther in.
      TEST_CHECK(shown.at(4).x > shown.at(2).x && shown.at(6).x > shown.at(5).x && shown.at(10).x > shown.at(2).x);
      // The quote's bar goes on between its two parts; code has its own ground and colors.
      const auto first = shown.at(10);
      const auto second = shown.at(12);
      const LayoutRect gap{
          .x = 0, .y = first.y + first.height, .width = first.x, .height = second.y - first.y - first.height
      };
      TEST_CHECK(count(gap, ColorRole::OutlineVariant) >= static_cast<std::size_t>(gap.height * scale));
      TEST_CHECK(count(shown.at(16), ColorRole::SurfaceContainerHigh) > 1000);
      TEST_CHECK(count(shown.at(15), ColorRole::Primary, 60) > 5 && count(shown.at(16), ColorRole::Tertiary, 60) > 5);
      TEST_CHECK(count(shown.at(29), ColorRole::SurfaceContainerHigh) < 100);
      // The rule is a line across.
      TEST_CHECK(count(shown.at(25), ColorRole::OutlineVariant) > 300);
      // Every sign of a list is there: beside "first", "inner" and the two tasks.
      for (const std::uint32_t item : {4U, 6U, 7U, 8U}) {
        auto beside = shown.at(item);
        beside.width = 18;
        beside.x -= beside.width + 4;
        std::size_t ink = 0;
        for (int y = 0; y < pixels.height; ++y) {
          for (int x = 0; x < pixels.width; ++x) {
            const bool inside = static_cast<float>(x) >= beside.x * scale
                && static_cast<float>(x) < (beside.x + beside.width) * scale
                && static_cast<float>(y) >= beside.y * scale
                && static_cast<float>(y) < (beside.y + beside.height) * scale;
            ink +=
                inside && luciole::test::tiles::distance(pixels.at(x, y), pixelOf(ColorRole::SurfaceContainerLow)) > 60
                ? 1
                : 0;
          }
        }
        TEST_CHECK(ink > 3);
      }
    }
  }

  void opensLinksOnAClickOnly(::test::SceneCapture& capture) {
    Shown shown(capture, kSample);
    shown.settle();
    const auto place = shown.placeOf("https://example.org/a");
    TEST_CHECK(place.has_value());
    // Neither a file nor a picture can be opened.
    TEST_CHECK(!shown.placeOf("file:///etc/passwd") && !shown.placeOf("https://example.org/a.png"));
    TEST_CHECK(shown.links.empty());

    auto& pointer = shown.rig.dispatcher;
    auto& area = shown.view->inputArea();
    const auto [x, y] = *place;
    pointer.pointerMotion(x, y, 1);
    const auto told = area.tooltipContent();
    TEST_CHECK(std::get<std::string>(told) == "https://example.org/a" && shown.links.empty());
    const auto button = [&](float atX, float atY, bool pressed) {
      pointer.pointerMotion(atX, atY, 2);
      (void)pointer.pointerButton(atX, atY, BTN_LEFT, pressed, 2, 10, false);
    };
    button(x, y, true);
    TEST_CHECK(shown.links.empty());
    button(x, y, false);
    TEST_CHECK(shown.links == std::vector<std::string>{"https://example.org/a"});
    // Pressed or let go beside it, it stays closed.
    const auto beside = shown.at(29);
    button(x, y, true);
    button(beside.x + 2, beside.y + 2, false);
    button(beside.x + 2, beside.y + 2, true);
    button(x, y, false);
    TEST_CHECK(shown.links.size() == 1);
    pointer.pointerMotion(beside.x + 2, beside.y + 2, 3);
    TEST_CHECK(!area.hasTooltip());
    // Below the last line of the text, or beside a line's end, there is no link.
    TEST_CHECK(!shown.view->linkAt(static_cast<float>(shown.width) - 14, y));
  }

  // Everywhere on its words a link is one, also where another begins right after it.
  void findsLinksBesideEachOther(::test::SceneCapture& capture) {
    Shown shown(capture, "[one](https://a.org)[two and more](https://b.org) [x](https://c.org) plain\n");
    shown.settle();
    const auto at = shown.at(0);
    std::string found;
    for (float x = at.x + 1; x < at.x + 200; x += 1) {
      const auto link = shown.view->linkAt(x, at.y + (at.height / 2)).value_or("none");
      if (!found.ends_with(link)) {
        found += (found.empty() ? "" : " ") + link;
      }
    }
    TEST_CHECK(found == "https://a.org https://b.org none https://c.org none");
  }

  std::string manyParts(int count) {
    std::string text;
    for (int i = 0; i < count; ++i) {
      text += std::format("Paragraph {} with a few words in it.\n\n", i); // on line 2 * i
    }
    return text;
  }

  // Only what is around the view is asked for, and only what is in view has nodes.
  void staysSmall(::test::SceneCapture& capture) {
    constexpr int kParts = 40'000;
    Shown shown(capture, manyParts(kParts));
    const auto last = static_cast<std::uint32_t>((kParts - 1) * 2);
    const auto small = [&] {
      TEST_CHECK(shown.view->itemCount() < 400 && shown.view->shownNodes() > 10 && shown.view->shownNodes() < 60);
    };
    shown.settle();
    TEST_CHECK(shown.view->topLine() == 0 && shown.view->lineRect(0) && !shown.view->moved());
    small();
    TEST_CHECK(shown.offer(XKB_KEY_End, KeyMod::Ctrl));
    shown.settle();
    const auto end = shown.at(last);
    TEST_CHECK(
        end.y + end.height < static_cast<float>(shown.height)
        && end.y + end.height > static_cast<float>(shown.height) - 40
    );
    small();
    shown.view->scrollToLine(30'000);
    shown.settle();
    TEST_CHECK(std::abs(shown.at(30'000).y) < 20 && shown.view->topLine() >= 29'999 && shown.view->topLine() <= 30'001);
    small();

    // By the wheel over many windows, both ways, nothing is left out.
    for (const int way : {1, -1}) {
      std::uint32_t top = shown.view->topLine();
      for (int step = 0; step < 60; ++step) {
        const auto below = way > 0 ? top + 10 : top - 10;
        const auto before = shown.view->lineRect(below - (below % 2));
        shown.view->scrollBy(way * 120.0);
        shown.settle();
        const auto after = shown.view->lineRect(below - (below % 2));
        if (before && after) {
          TEST_CHECK(std::abs(before->y - after->y - (static_cast<float>(way) * 120)) < 1);
        }
        const auto now = shown.view->topLine();
        TEST_CHECK(way > 0 ? now > top && now < top + 20 : now < top && now + 20 > top);
        top = now;
      }
    }
    small();
    TEST_CHECK(shown.offer(XKB_KEY_Home));
    shown.settle();
    const auto start = shown.at(0);
    TEST_CHECK(start.y > 0 && start.y < 30);
    // A scroll past the start leaves nothing to take back.
    shown.view->scrollBy(-5000);
    shown.settle();
    shown.view->scrollBy(100);
    shown.settle();
    TEST_CHECK(!shown.view->lineRect(0) || shown.at(0).y < start.y - 90);

    // Hidden, it holds no nodes, and shown again it is where it was.
    const auto top = shown.view->topLine();
    shown.view->setShown(false);
    TEST_CHECK(shown.view->shownNodes() == 0 && !shown.offer(XKB_KEY_End));
    const auto asked = shown.frames;
    shown.view->scrollBy(1);
    TEST_CHECK(shown.frames == asked);
    shown.view->setShown(true);
    shown.settle();
    TEST_CHECK(shown.view->topLine() - top <= 1 && shown.view->shownNodes() > 10);
  }

  // Lines that take no room, a table and code that are longer than any view, and the end reached from a jump.
  void crossesLongParts(::test::SceneCapture& capture) {
    std::string text = "first\n" + std::string(3000, '\n') + "after the gap\n\n| a | b |\n|---|---|\n";
    const std::uint32_t table = 3003;
    for (int i = 0; i < 5000; ++i) {
      text += std::format("| cell {} | x |\n", i);
    }
    text += "\n```c\n";
    const std::uint32_t code = table + 2 + 5000 + 2;
    for (int i = 0; i < 5000; ++i) {
      text += std::format("int v{} = {};\n", i, i);
    }
    text += "```\n\nlast\n";
    Shown shown(capture, text);
    shown.settle();
    const auto first = shown.at(0);
    const auto after = shown.at(3001);
    TEST_CHECK(after.y > first.y && after.y < first.y + 60);
    for (const auto line : {table + 2 + 2500, code + 2500}) {
      shown.view->scrollToLine(line);
      shown.settle();
      TEST_CHECK(std::abs(shown.at(line).y) < 30 && shown.view->shownNodes() < 200);
      shown.view->scrollBy(-300);
      shown.settle();
      TEST_CHECK(std::abs(shown.at(line).y - 300) < 30);
    }
    // The code around the view is held as a whole, so another place in it is there with the next frame.
    shown.make(code + 2500);
    shown.settle();
    shown.view->scrollToLine(code + 4500);
    shown.view->update();
    (void)shown.rig.capture.capture(*shown.view, shown.width, shown.height, 1);
    TEST_CHECK(shown.view->lineRect(code + 4500).has_value());
    TEST_CHECK(shown.offer(XKB_KEY_End));
    shown.settle();
    TEST_CHECK(shown.view->lineRect(code + 5000 + 2).has_value());
    // Up again over lines that show nothing.
    shown.view->scrollToLine(3001);
    shown.settle();
    shown.view->scrollBy(-200);
    shown.settle();
    TEST_CHECK(std::abs(shown.at(0).y - first.y) < 1);
  }

  // A last paragraph of many parts: its end is reached, and any place in it is found again.
  void findsPlacesInALongParagraph(::test::SceneCapture& capture) {
    std::string words;
    for (int i = 0; i < 6000; ++i) {
      words += std::format("w{} ", i);
    }
    std::string lines;
    for (int i = 0; i < 1500; ++i) {
      lines += std::format("line {} of a paragraph of many lines\n", i);
    }
    for (const auto& text : {"# T\n\n" + words + "\n", "# T\n\n" + lines}) {
      Shown shown(capture, text);
      shown.settle();
      TEST_CHECK(shown.view->itemCount() > 5 && shown.offer(XKB_KEY_End));
      const auto end = shown.settle();
      shown.view->scrollBy(500);
      TEST_CHECK(shown.settle().rgba == end.rgba); // there is nothing below
      shown.view->scrollBy(-300);
      TEST_CHECK(shown.settle().rgba != end.rgba);
    }
    // From a line of the source to the view and back.
    Shown shown(capture, "# T\n\n" + lines + "\nlast\n", 1000);
    shown.settle();
    TEST_CHECK(shown.view->topLine() == 1000);
    for (std::uint32_t line = 3; line < 80; ++line) {
      shown.view->scrollToLine(line);
      shown.settle();
      TEST_CHECK(shown.view->topLine() == line);
    }
    shown.view->scrollToLine(1000);
    shown.settle();
    std::uint32_t top = shown.view->topLine();
    for (int i = 0; i < 20; ++i) {
      shown.view->scrollBy(300);
      shown.settle();
      TEST_CHECK(shown.view->topLine() >= top);
      top = shown.view->topLine();
    }
    TEST_CHECK(top > 1050);
  }

  // A line of code in two parts has its colors where they belong in the second as well. The engine colors the first
  // 4000 bytes of a line, and the cut is a little before that, as a letter with ten marks on it stays whole.
  void colorsALongLineOfCode(::test::SceneCapture& capture) {
    std::string line = "let x = ";
    while (line.size() < 3920) {
      line += "a + ";
    }
    line += '"';
    for (int i = 0; i < 10; ++i) {
      line += 'e';
      for (int mark = 0; mark < 10; ++mark) {
        line += "\xCC\x81";
      }
    }
    Shown shown(capture, "```rust\n" + line + "\"\n```\n");
    shown.width = 1000;
    const auto pixels = shown.settle();
    TEST_CHECK(shown.view->itemCount() == 2);
    const auto first = shown.at(1);
    const LayoutRect second{.x = first.x, .y = first.y + first.height, .width = 14, .height = 14};
    auto after = second;
    after.x += 22; // not where the marks of the first one reach
    after.width = 900;
    const auto strings = [&](const LayoutRect& at) {
      return pixelsOf(pixels, at, 1, pixelOf(ColorRole::Tertiary), 60);
    };
    TEST_CHECK(strings(second) > 5 && strings(after) == 0);
  }

  // The text changed: a reload while it is shown, and an edit whose answer is still on its way when it opens.
  void followsTheText(::test::SceneCapture& capture) {
    Shown shown(capture, manyParts(500));
    shown.view->scrollToLine(400);
    shown.settle();
    const auto before = shown.at(410);
    shown.rig.text->reload("New first\n\n" + manyParts(500));
    shown.view->textChanged();
    TEST_CHECK(!shown.view->settled());
    shown.settle();
    TEST_CHECK(std::abs(shown.at(410).y - before.y) < 1);
    shown.view->scrollToLine(0);
    shown.settle();
    TEST_CHECK(shown.at(2).y > shown.at(0).y);

    shown.rig.text->reload("");
    shown.view->textChanged();
    shown.settle();
    TEST_CHECK(
        shown.view->itemCount() == 0 && shown.view->message().visible() && !shown.view->message().text().empty()
    );
    const auto empty = shown.view->message().text();
    // Something is in the file, and none of it is to be seen.
    for (const std::string text : {"<!-- a remark -->\n", "\n\n\n", "[a]: https://example.org\n", "  "}) {
      shown.rig.text->reload(text);
      shown.view->textChanged();
      shown.settle();
      const auto& message = shown.view->message();
      TEST_CHECK(message.visible() && !message.text().empty() && message.text() != empty);
    }
    shown.rig.text->reload("back");
    shown.view->textChanged();
    shown.settle();
    TEST_CHECK(shown.view->itemCount() == 1 && !shown.view->message().visible());

    shown.rig.text->edit(request::insert("one\n\ntwo"));
    shown.make(0);
    shown.settle();
    TEST_CHECK(shown.view->itemCount() == 2);
  }

  // A text the engine gives no blocks of says so, once.
  void saysWhyNot(::test::SceneCapture& capture) {
    Shown shown(capture, "plain\n", 0, "a.txt");
    shown.settle();
    TEST_CHECK(shown.view->message().visible() && !shown.view->message().text().empty());
    const auto frames = shown.frames;
    for (int i = 0; i < 20; ++i) {
      shown.frame();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    TEST_CHECK(shown.frames == frames && shown.view->settled());
  }

  void takesKeys(::test::SceneCapture& capture) {
    Shown shown(capture, manyParts(200));
    shown.settle();
    TEST_CHECK(shown.offer('s', KeyMod::Ctrl) && shown.saves == 1);
    TEST_CHECK(shown.offer(XKB_KEY_Escape) && shown.closes == 1);
    TEST_CHECK(shown.offer('M', KeyMod::Ctrl | KeyMod::Shift) && shown.closes == 2);
    TEST_CHECK(shown.offer(XKB_KEY_Page_Down) && shown.offer(XKB_KEY_Down));
    shown.settle();
    const auto top = shown.view->topLine();
    TEST_CHECK(top > 10 && shown.view->moved());
    TEST_CHECK(shown.offer(XKB_KEY_space, KeyMod::Shift));
    shown.settle();
    TEST_CHECK(shown.view->topLine() < 5);
    // What would edit goes nowhere, and what belongs to the page is left to it.
    const auto revision = shown.rig.text->revision();
    TEST_CHECK(shown.offer('a') && shown.offer(XKB_KEY_Delete) && shown.offer('v', KeyMod::Ctrl));
    TEST_CHECK(shown.offer(XKB_KEY_Return) && shown.offer('f', KeyMod::Ctrl) && shown.offer('z', KeyMod::Ctrl));
    TEST_CHECK(shown.rig.text->revision() == revision);
    TEST_CHECK(
        !shown.offer('t', KeyMod::Ctrl) && !shown.offer(XKB_KEY_Left, KeyMod::Alt) && !shown.offer(XKB_KEY_Control_L)
    );
  }

  // The same part of the text, here from within a paragraph, stays at the top through another width, size and palette.
  void keepsItsPlace(::test::SceneCapture& capture) {
    std::string text;
    for (int i = 0; i < 300; ++i) {
      text += std::format("Paragraph {} {}\n\n", i, std::string(300, 'x').replace(100, 1, " ").replace(200, 1, " "));
    }
    Shown shown(capture, text);
    shown.view->scrollToLine(200);
    shown.settle();
    const auto top = shown.at(200);
    shown.view->scrollBy(top.y + (top.height * 0.7));
    shown.settle();
    const auto holds = [&] { return shown.view->topLine() == 201; };
    TEST_CHECK(holds());
    shown.width = 250;
    shown.settle();
    TEST_CHECK(holds());
    shown.view->setTextSize(20);
    shown.settle();
    TEST_CHECK(holds());
    const auto before = shown.settle();
    auto palette = luciole::test::tiles::testPalette();
    palette.onSurface = rgbHex(0xFF0000);
    setPalette(palette);
    const auto after = shown.settle();
    setPalette(luciole::test::tiles::testPalette());
    const LayoutRect all{.x = 0, .y = 0, .width = 250, .height = 700};
    TEST_CHECK(
        holds() && pixelsOf(before, all, 1, {255, 0, 0}, 60) == 0 && pixelsOf(after, all, 1, {255, 0, 0}, 60) > 100
    );
  }

  // Code with more characters than the largest texture holds: the view comes to rest without those that have no place,
  // and draws all of what is shown next.
  void restsWithMoreThanATextureHolds(::test::SceneCapture& capture) {
    const auto put = [](std::string& out, std::uint32_t character) {
      std::string bytes(6, '\0');
      bytes.resize(static_cast<std::size_t>(g_unichar_to_utf8(character, bytes.data())));
      out += bytes;
    };
    std::string text = "```\n";
    for (std::uint32_t i = 0; i < 1100; ++i) {
      put(text, 0x4E00 + i);
      text += (i + 1) % 44 == 0 ? "\n" : "";
    }
    text += "```\n\n```\n";
    for (std::uint32_t i = 0; i < 40; ++i) {
      put(text, 0xAC00 + i);
      text += '\n';
    }
    text += "```\n";
    Shown shown(capture, text);
    shown.view->setTextSize(EngineEditorView::kMaxTextSize);
    shown.width = 1500;
    shown.height = 1600;
    shown.scale = 2;
    (void)shown.frame();
    const auto lay = [&] { // without the drawing, which takes long at this size
      Rig::pump();
      shown.view->update();
      shown.view->arrange(
          shown.rig.capture.renderer(),
          {.x = 0, .y = 0, .width = static_cast<float>(shown.width), .height = static_cast<float>(shown.height)}
      );
    };
    const auto rests = [&] {
      Rig::until([&] {
        lay();
        return shown.view->settled();
      });
      const auto asked = shown.frames;
      for (int i = 0; i < 20; ++i) {
        lay();
      }
      return shown.frames == asked && shown.view->settled();
    };
    TEST_CHECK(rests());
    const auto quads = [&] {
      std::size_t count = 0;
      for (const auto& child : shown.view->children()[1]->children()) {
        const auto* const batch = dynamic_cast<const GlyphBatchNode*>(child.get());
        count += batch != nullptr ? batch->quads() : 0;
      }
      return count;
    };
    // Two rows of the view for each line, of which 14 are in it as a whole.
    TEST_CHECK(shown.view->lineRect(14).has_value() && quads() > 200 && quads() < std::size_t{14} * 44);
    shown.height = 600; // which leaves less to compare
    shown.view->scrollToLine(shown.rig.text->rows().lineCount);
    TEST_CHECK(rests());
    const auto pixels = shown.settle();
    std::size_t blank = 0;
    for (std::uint32_t line = 40; line < 80; ++line) {
      const auto at = shown.view->lineRect(line);
      if (!at || at->y < 0) {
        continue;
      }
      const auto behind = colorForRole(ColorRole::SurfaceContainerHigh);
      const auto part = [](float value) { return static_cast<std::uint8_t>(std::lround(value * 255)); };
      const LayoutRect all{.x = at->x, .y = at->y, .width = 120, .height = at->height};
      const auto empty = pixelsOf(pixels, all, 2, {part(behind.r), part(behind.g), part(behind.b)}, 30);
      blank += static_cast<std::size_t>(all.width * all.height * 4) - empty < 300 ? 1 : 0;
    }
    TEST_CHECK(blank == 0 && quads() > 9);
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
  showsEveryKind(*capture);
  opensLinksOnAClickOnly(*capture);
  findsLinksBesideEachOther(*capture);
  staysSmall(*capture);
  crossesLongParts(*capture);
  findsPlacesInALongParagraph(*capture);
  colorsALongLineOfCode(*capture);
  followsTheText(*capture);
  saysWhyNot(*capture);
  takesKeys(*capture);
  keepsItsPlace(*capture);
  restsWithMoreThanATextureHolds(*capture);
  std::println("markdown view: all checks passed");
  return 0;
}
