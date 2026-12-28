#include "cursor-shape-v1-client-protocol.h"
#include "markdown_view_rig.h"

#include <cstdlib>
#include <functional>
#include <linux/input-event-codes.h>

// What the formatted view costs depends on what is in view, not on how long the file is or any one thing in it: each
// shape is shown in one size and in twice that. Counted are nodes, parts and bytes, which do not depend on how busy the
// computer is. A table that is too wide for the view is shown a few columns at a time, and every one can be reached.
using namespace luciole::test::engine;

namespace {
  std::string repeated(std::string_view text, std::size_t times) {
    std::string out;
    out.reserve(text.size() * times);
    for (std::size_t i = 0; i < times; ++i) {
      out += text;
    }
    return out;
  }
  std::string table(std::size_t columns, std::size_t rows, std::string_view cell) {
    std::string out;
    for (std::size_t row = 0; row < rows + 2; ++row) {
      out += "|";
      for (std::size_t column = 0; column < columns; ++column) {
        out += row == 1 ? "---|" : std::format("{}{}|", cell, (row * columns) + column);
      }
      out += "\n";
    }
    return out;
  }

  struct Shape {
    std::string_view name;
    std::size_t size;
    std::function<std::string(std::size_t)> make;
  };
  const std::vector<Shape>& shapes() {
    static const std::vector<Shape> all{
        {"name", 100'000, [](std::size_t n) { return "![](" + repeated("a", n) + ")\n"; }},
        {"data", 100'000, [](std::size_t n) { return "![](data:image/png;base64," + repeated("A", n) + ")\n"; }},
        {"names", 500,
         [](std::size_t n) { return "[a]: " + repeated("b", 100'000) + "\n\n" + repeated("![][a] ", n) + "\n"; }},
        {"names in a table", 20,
         [](std::size_t n) {
           return "[a]: " + repeated("b", 100'000) + "\n\n|a|\n|-|\n|" + repeated("![][a] ", n) + "|\n";
         }},
        {"unnamed", 5000, [](std::size_t n) { return repeated("![](a.png)", n) + "\n"; }},
        {"description", 100'000, [](std::size_t n) { return "![" + repeated("word ", n) + "](a.png)\n"; }},
        {"styles", 20'000, [](std::size_t n) { return repeated("**a**`b`*c* ", n) + "\n"; }},
        {"links", 20'000, [](std::size_t n) { return repeated("[a](https://a.org/b)", n) + "\n"; }},
        {"entities", 50'000, [](std::size_t n) { return repeated("&lt;", n) + "\n"; }},
        {"paragraph", 100'000, [](std::size_t n) { return repeated("word ", n) + "\n"; }},
        {"heading", 100'000, [](std::size_t n) { return "# " + repeated("word ", n) + "\n"; }},
        {"letters", 300'000, [](std::size_t n) { return repeated("w", n) + "\n"; }},
        {"marks", 300'000, [](std::size_t n) { return "a" + repeated("\xCC\x81", n) + "\n"; }},
        {"code", 500'000, [](std::size_t n) { return "```c\n" + repeated("x", n) + "\n```\n"; }},
        {"code with tokens", 50'000, [](std::size_t n) { return "```c\n" + repeated("int a; ", n) + "\n```\n"; }},
        {"code with marks", 50'000,
         [](std::size_t n) { return "```c\n" + repeated("e\xCC\x81\xE6\x97\xA5\t", n) + "\n```\n"; }},
        {"columns", 2000, [](std::size_t n) { return table(n, 40, "c"); }},
        {"columns of words", 500, [](std::size_t n) { return table(n, 40, "some words to read "); }},
        {"cell", 20'000, [](std::size_t n) { return "|a|b|\n|-|-|\n|" + repeated("word ", n) + "|x|\n"; }},
        {"word in a cell", 100'000, [](std::size_t n) { return "|a|b|\n|-|-|\n|" + repeated("w", n) + "|x|\n"; }},
        {"quotes", 20'000, [](std::size_t n) { return repeated(">", n) + " x\n"; }},
        {"lists", 10'000, [](std::size_t n) { return repeated("- ", n) + "x\n"; }},
        {"html", 50'000, [](std::size_t n) { return "<div>\n" + repeated("<b>x</b>\n", n) + "</div>\n"; }},
        {"remarks", 50'000, [](std::size_t n) { return "a " + repeated("<!-- c --> ", n) + "end\n"; }},
    };
    return all;
  }

  struct Cost {
    std::size_t nodes = 0;
    std::size_t bytes = 0;    // laid out
    std::size_t measured = 0; // until it was shown and scrolled
  };

  Cost costOf(::test::SceneCapture& capture, const std::string& text) {
    Shown shown(capture, text);
    shown.width = 600;
    Cost out;
    const auto take = [&] {
      shown.settle();
      out.nodes = std::max(out.nodes, shown.view->shownNodes());
      out.bytes = std::max(out.bytes, shown.view->laidOutBytes());
      out.measured = shown.view->measuredBytes();
    };
    take();
    // A frame in which nothing moved lays out nothing.
    shown.view->markLayoutDirty();
    const auto before = shown.view->measuredBytes();
    shown.settle();
    TEST_CHECK(shown.view->measuredBytes() == before);
    for (int i = 0; i < 3; ++i) {
      shown.view->scrollBy(150);
      take();
    }
    (void)shown.offer(XKB_KEY_End);
    take();
    return out;
  }

  void costsWhatIsInView(::test::SceneCapture& capture) {
    const auto* const only = std::getenv("ONE");
    for (const auto& [name, size, make] : shapes()) {
      if (only != nullptr && name != only) {
        continue;
      }
      std::array<Cost, 2> costs;
      for (std::size_t i = 0; i < costs.size(); ++i) {
        const auto from = std::chrono::steady_clock::now();
        costs.at(i) = costOf(capture, make(size * (i + 1)));
        const std::chrono::duration<double> took = std::chrono::steady_clock::now() - from;
        const auto& [nodes, bytes, measured] = costs.at(i);
        std::println(
            "{} {}: {} nodes, {} bytes, {} measured, {:.2f} s", name, size * (i + 1), nodes, bytes, measured,
            took.count()
        );
        TEST_CHECK(nodes < 400 && bytes < 200'000 && measured < 600'000);
      }
      TEST_CHECK(costs[1].nodes <= costs[0].nodes + 20 && costs[1].bytes <= (costs[0].bytes * 5 / 4) + 5000);
      TEST_CHECK(costs[1].measured <= (costs[0].measured * 5 / 4) + 10'000);
    }
  }

  // The columns of the table on a line, checked to be some of those there are.
  std::pair<std::uint32_t, std::uint32_t> columns(const Shown& shown, std::uint32_t line = 0) {
    const auto found = shown.view->shownColumns(line);
    TEST_CHECK(found.has_value() && found->second > found->first);
    return *found;
  }
  // Clicks the words above a table that lead to other columns: the last ones there, or the first.
  std::pair<float, float> placeOfWords(Shown& shown, bool last) {
    const auto row = shown.at(0);
    std::optional<std::pair<float, float>> place;
    for (float y = row.y; y < row.y + 14; y += 2) {
      for (float x = 1; x < static_cast<float>(shown.width); x += 2) {
        shown.rig.dispatcher.pointerMotion(x, y, 1);
        if (shown.view->inputArea().cursorShape() == WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_POINTER && (last || !place)) {
          place = std::pair{x, y};
        }
      }
    }
    TEST_CHECK(place.has_value());
    return *place;
  }
  void clickWords(Shown& shown, bool last) {
    const auto [x, y] = placeOfWords(shown, last);
    shown.rig.click(x, y);
    shown.settle();
  }

  void reachesEveryColumn(::test::SceneCapture& capture) {
    constexpr std::uint32_t kColumns = 8;
    const std::string text =
        "| Setting | Default | Module | Milliseconds | Introduced | Responsible | Condition | Last |\n"
        "|---|---|---|---|---|---|---|---|\n"
        "| interval | 250 | lamps | steps | release | keeper | experimental | [END](https://end.org) |\n\n"
        "after\n";
    Shown shown(capture, text);
    shown.settle();
    keep(shown.frame(), "markdown-view-columns", 1);
    const auto line = shown.at(4).height;
    const auto whole = [&] {
      // No word is broken, so every row is one line high; and what is shown fits.
      TEST_CHECK(shown.at(2).height < line * 1.9F);
      TEST_CHECK(shown.view->shownNodes() <= 20);
    };
    TEST_CHECK(columns(shown).first == 0 && columns(shown).second < kColumns);
    whole();
    // By the words: on to the end without leaving one out, and back.
    std::uint32_t pages = 0;
    while (columns(shown).second < kColumns) {
      const auto before = columns(shown);
      clickWords(shown, true);
      TEST_CHECK(columns(shown).first <= before.second && columns(shown).second > before.second);
      whole();
      TEST_CHECK(++pages < kColumns);
    }
    const auto end = columns(shown);
    while (columns(shown).first > 0) {
      const auto before = columns(shown);
      clickWords(shown, false);
      TEST_CHECK(columns(shown).second >= before.first && columns(shown).first < before.first);
      whole();
    }
    // By the keys, one at a time, and no farther than the start and the end.
    TEST_CHECK(shown.offer(XKB_KEY_Left));
    shown.settle();
    TEST_CHECK(columns(shown).first == 0);
    TEST_CHECK(shown.offer(XKB_KEY_Right));
    shown.settle();
    TEST_CHECK(columns(shown).first == 1);
    TEST_CHECK(shown.offer(XKB_KEY_Left));
    shown.settle();
    TEST_CHECK(columns(shown).first == 0);
    for (std::uint32_t i = 0; i < kColumns; ++i) {
      TEST_CHECK(shown.offer(XKB_KEY_Right));
      shown.settle();
      whole();
    }
    TEST_CHECK(columns(shown) == end); // which is as full as any other place
    keep(shown.frame(), "markdown-view-last-columns", 1);
    TEST_CHECK(shown.offer(XKB_KEY_Left));
    shown.settle();
    // Pressed on one of the two words and let go on the other, neither is followed.
    const auto between = columns(shown);
    TEST_CHECK(between.first > 0 && between.second < kColumns);
    const auto [backX, backY] = placeOfWords(shown, false);
    const auto [moreX, moreY] = placeOfWords(shown, true);
    shown.rig.dispatcher.pointerMotion(backX, backY, 1);
    shown.rig.press(backX, backY);
    shown.rig.dispatcher.pointerMotion(moreX, moreY, 1);
    shown.rig.release(moreX, moreY);
    shown.settle();
    TEST_CHECK(columns(shown) == between);
    // The place is kept through another size of the text, and the wheel goes sideways over the table only.
    const auto first = between.first;
    shown.view->setTextSize(18);
    shown.settle();
    TEST_CHECK(columns(shown).first == first);
    const auto row = shown.at(2);
    // The rig's wheel goes 10 pixels a notch: nothing moves until they add up to one of a real one.
    TEST_CHECK(shown.rig.wheel(60, row.y + 5, false, -3));
    shown.settle();
    TEST_CHECK(columns(shown).first == first);
    TEST_CHECK(shown.rig.wheel(60, row.y + 5, false, -3));
    shown.settle();
    TEST_CHECK(columns(shown).first == first - 1);
    const auto below = shown.at(4);
    TEST_CHECK(!shown.rig.wheel(60, below.y + 5, false, -2));
    // With room for all there is nothing to move, and nothing said.
    shown.view->setTextSize(14);
    shown.width = 1200;
    shown.settle();
    TEST_CHECK((columns(shown) == std::pair{0U, kColumns}) && shown.view->shownNodes() == (2 * kColumns) + 1);
    TEST_CHECK(shown.offer(XKB_KEY_Right));
    shown.settle();
    TEST_CHECK((columns(shown) == std::pair{0U, kColumns}));
    // Nor is it known any more which came first before.
    shown.width = 420;
    shown.settle();
    TEST_CHECK(columns(shown).first == 0 && columns(shown).second < kColumns);
    shown.width = 1200;
    shown.settle();
    const auto table = shown.at(2);
    TEST_CHECK(!shown.rig.wheel(60, table.y + 5, false, -6));
    // Whatever room there is, no word is broken, and the last column shown ends where the view does or before.
    for (shown.width = 200; shown.width < 800; shown.width += 10) {
      shown.settle();
      whole();
      if (columns(shown).second == kColumns) {
        const auto cell = shown.at(2);
        float reached = 0;
        for (float x = 0; x < static_cast<float>(shown.width) + 200; x += 2) {
          reached = shown.view->linkAt(x, cell.y + (cell.height / 2)) ? x : reached;
        }
        TEST_CHECK(reached > 0 && reached < static_cast<float>(shown.width) - 20);
      }
    }
  }

  // Where columns are left out, the table has no line at that side.
  void isOpenWhereItGoesOn(::test::SceneCapture& capture) {
    Shown shown(capture, table(14, 3, "value "));
    const auto lines = [&] {
      const auto pixels = shown.settle();
      const auto row = shown.at(3);
      const auto outline = luciole::test::tiles::bytesOf(colorForRole(ColorRole::OutlineVariant));
      // Below the line of the row above, and above its own.
      const auto at = [&](float x) {
        const LayoutRect beside{.x = x - 2, .y = row.y + 4, .width = 4, .height = row.height - 8};
        return pixelsOf(pixels, beside, 1, outline, 4) >= static_cast<std::size_t>(row.height) - 8;
      };
      return std::pair{at(row.x), at(static_cast<float>(shown.width) - row.x - Style::scrollbarWidth)};
    };
    TEST_CHECK((lines() == std::pair{true, false}));
    clickWords(shown, true);
    TEST_CHECK((lines() == std::pair{false, false}));
    clickWords(shown, true);
    TEST_CHECK(columns(shown).second == 14 && (lines() == std::pair{false, true}));
  }

  // The row at the top stays there when other columns make it lower.
  void keepsTheRow(::test::SceneCapture& capture) {
    std::string text = "| Words | Keepers | Lamps | Harbors | Signals |\n|---|---|---|---|---|\n";
    for (int i = 0; i < 100; ++i) {
      text += "| " + repeated("some words ", 40) + "| experimental | experimental | experimental | experimental |\n";
    }
    Shown shown(capture, text);
    shown.width = 412; // one column is left out
    shown.view->scrollToLine(50);
    shown.settle();
    const auto high = shown.at(50).height;
    shown.view->scrollBy(high * 0.8);
    shown.settle();
    TEST_CHECK(columns(shown).first == 0 && shown.view->topLine() == 50);
    TEST_CHECK(shown.offer(XKB_KEY_Right));
    shown.settle();
    TEST_CHECK(columns(shown).first == 1 && shown.at(50).height < high / 4 && shown.view->topLine() == 50);
  }

  // The first rows say how wide the columns are; one far below them does not.
  void measuresTheFirstRows(::test::SceneCapture& capture) {
    const auto all = [&](int wide) {
      std::string text = table(8, 0, "");
      for (int i = 0; i < 200; ++i) {
        text += i == wide ? repeated("|experimental", 8) + "|\n" : repeated("|x", 8) + "|\n";
      }
      Shown shown(capture, text);
      shown.settle();
      return columns(shown).second == 8;
    };
    TEST_CHECK(!all(40) && all(60));
  }

  // The sign of a list stands beside the first row, not beside the words over the table.
  void putsTheSignBesideTheRow(::test::SceneCapture& capture) {
    Shown shown(
        capture, "- | Setting | Responsible | Milliseconds | Condition |\n  |---|---|---|---|\n  | a | b | c | d |\n"
    );
    shown.width = 300;
    shown.settle();
    TEST_CHECK(columns(shown).second < 4);
    std::optional<float> sign;
    std::optional<float> head;
    for (const auto& node : shown.view->children()[1]->children()) {
      if (const auto* const text = dynamic_cast<const TextNode*>(node.get())) {
        if (text->text() == "•") {
          sign = text->y();
        } else if (text->text() == "Setting") {
          head = text->y();
        }
      }
    }
    TEST_CHECK(sign && head && std::abs(*sign - *head) < 2);
  }

  // Back shows as many as fit before those there were, and the first of them stays when fewer fit.
  void goesBackByAView(::test::SceneCapture& capture) {
    Shown shown(capture, table(14, 3, "value "));
    shown.settle();
    const auto start = columns(shown);
    clickWords(shown, true);
    clickWords(shown, true);
    const auto end = columns(shown);
    clickWords(shown, false);
    const auto back = columns(shown);
    TEST_CHECK(end.second == 14 && back.second == end.first && back.first > 0);
    TEST_CHECK(back.second - back.first == start.second - start.first);
    shown.view->setTextSize(20);
    shown.settle();
    TEST_CHECK(columns(shown).first == back.first && columns(shown).second < back.second);
  }

  // A column that is wider than the view by itself is shown on its own, broken where it must be.
  void showsAColumnThatIsTooWide(::test::SceneCapture& capture) {
    Shown shown(capture, "| " + repeated("w", 300) + " | b |\n|---|---|\n| x | y |\n");
    shown.width = 120;
    shown.settle();
    TEST_CHECK((columns(shown) == std::pair{0U, 1U}));
    TEST_CHECK(shown.offer(XKB_KEY_Right));
    shown.settle();
    TEST_CHECK(columns(shown).second == 2);
    Shown single(capture, "| " + repeated("w", 300) + " |\n|---|\n| x |\n");
    single.width = 120;
    single.settle();
    TEST_CHECK((columns(single) == std::pair{0U, 1U}) && single.view->shownNodes() == 2);
  }

  // Where the engine gives fewer cells than the head has, or a table deep in a quote, nothing is missed.
  void takesOddTables(::test::SceneCapture& capture) {
    Shown shown(capture, "| a | b | c |\n|---|---|---|\n| x |\n| 1 | 2 | 3 | 4 |\n\n> | a |\n> |---|\n");
    shown.settle();
    TEST_CHECK((columns(shown) == std::pair{0U, 3U}) && columns(shown, 5).second == 1);
  }

  // What is longer than a cell shows says so.
  void saysThatACellIsCut(::test::SceneCapture& capture) {
    const auto nodes = [&](std::size_t words) {
      Shown shown(capture, "| a |\n|---|\n| " + repeated("word ", words) + "|\n");
      shown.settle();
      return shown.view->laidOutBytes();
    };
    const auto whole = nodes(600);
    TEST_CHECK(whole >= 2999 && whole < 3010);
    const auto cut = nodes(3000);
    TEST_CHECK(cut > 4000 && cut < 4100 && nodes(6000) == cut);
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
  costsWhatIsInView(*capture);
  reachesEveryColumn(*capture);
  isOpenWhereItGoesOn(*capture);
  keepsTheRow(*capture);
  measuresTheFirstRows(*capture);
  putsTheSignBesideTheRow(*capture);
  goesBackByAView(*capture);
  showsAColumnThatIsTooWide(*capture);
  takesOddTables(*capture);
  saysThatACellIsCut(*capture);
  std::println("markdown view limits: all checks passed");
  return 0;
}
