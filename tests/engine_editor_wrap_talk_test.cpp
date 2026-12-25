#include "core/input/key_modifiers.h"
#include "core/input/key_symbols.h"
#include "desktop_palette_fixtures.h"
#include "engine_editor_wrap_rig.h"
#include "ui/controls/box.h"

#include <print>
#include <random>
#include <set>

// Long conversations with an editor whose lines are broken: whatever happens, every character stands at one place, and
// that place leads back to it.
using namespace luciole::test::engine;
namespace incant = luciole::incant;

namespace {
  constexpr std::array<std::string_view, 16> kPieces{
      "word ",
      "a",
      "  ",
      "\t",
      "(one, two) ",
      "\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E\xE3\x80\x82",
      "\xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD",
      "\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x91\xA7",
      "e\xCC\x81",
      "\xE0\xB8\x97\xE0\xB8\xB5\xE0\xB9\x88 ",
      "\xD8\xB9\xD8\xB1\xD8\xA8\xD9\x8A ",
      "somewhere_in_a_long_name",
      "\xE2\x91\xA0 ",
      "\xE2\x80\x8B",
      "\xF0\x9F\x87\xB3\xF0\x9F\x87\xB1",
      "\n",
  };

  struct Talk {
    WrapRig rig;
    std::mt19937 random;
    std::uint32_t extension = 0;
    std::vector<std::uint32_t> elements;
    std::string content;
    std::size_t looked = 0;
    std::pair<float, float> clicked;

    Talk(::test::SceneCapture& capture, const std::string& text, unsigned seed)
        : rig(capture, text, "a.cpp"), random(seed) {
      rig.focus();
      rig.settle();
      extension = rig.view->extend({});
    }

    std::uint32_t below(std::uint32_t count) { return static_cast<std::uint32_t>(random() % std::max(1U, count)); }

    void edit() {
      switch (below(5)) {
      case 0:
        rig.text->edit(request::insert(kPieces.at(below(kPieces.size()))));
        break;
      case 1:
        rig.type("abc d");
        break;
      case 2:
        rig.key(below(2) == 0 ? XKB_KEY_BackSpace : XKB_KEY_Delete, below(3) == 0 ? KeyMod::Ctrl : 0);
        break;
      case 3:
        rig.key(XKB_KEY_Return);
        break;
      default:
        rig.key(below(3) == 0 ? 'y' : 'z', KeyMod::Ctrl, 'z');
        break;
      }
    }

    void moveCaret() {
      constexpr std::array<std::uint32_t, 8> kKeys{XKB_KEY_Left, XKB_KEY_Right, XKB_KEY_Up,      XKB_KEY_Down,
                                                   XKB_KEY_Home, XKB_KEY_End,   XKB_KEY_Page_Up, XKB_KEY_Page_Down};
      if (below(5) == 0) {
        rig.view->goTo(below(static_cast<std::uint32_t>(content.size())));
      } else {
        rig.key(kKeys.at(below(kKeys.size())), below(4) == 0 ? KeyMod::Shift : 0);
      }
    }

    void changeElements() {
      if (elements.size() > 3 || (!elements.empty() && below(2) == 0)) {
        const auto at = below(static_cast<std::uint32_t>(elements.size()));
        rig.view->removeElement(elements[at]);
        elements.erase(elements.begin() + at);
        return;
      }
      const auto near = rig.rows().rows.empty() ? 0 : rig.rows().rows.front().line + below(30);
      const auto id = rig.view->addElement(
          extension, {.line = std::min(near, rig.rows().lineCount - 1), .height = 25, .node = std::make_unique<Box>()}
      );
      if (id != 0) {
        elements.push_back(id);
      }
    }

    void step() {
      switch (below(14)) {
      case 0:
      case 1:
      case 2:
      case 3:
        edit();
        break;
      case 4:
      case 5:
        moveCaret();
        break;
      case 6:
      case 7:
        rig.width = 180 + static_cast<int>(below(420));
        break;
      case 8:
        below(3) == 0 ? rig.view->unfold() : rig.view->fold();
        break;
      case 9:
        below(2) == 0 ? rig.view->foldAll() : rig.view->unfoldAll();
        break;
      case 10:
        rig.view->scrollTo(0, below(static_cast<std::uint32_t>(rig.view->maxScrollY()) + 100));
        break;
      case 11:
        rig.view->setWrapped(below(2) == 0);
        break;
      case 12:
        if (below(3) == 0) {
          rig.view->setTextSize(static_cast<float>(10 + below(8)));
        } else {
          rig.view->setShown(false);
          (void)rig.frame();
          rig.view->setShown(true);
        }
        break;
      default:
        changeElements();
        break;
      }
    }

    // The rows are those of the text, each once and in order.
    void checkRows() {
      content = rig.content();
      const auto& known = rig.rows();
      TEST_CHECK(known.layout != 0 && !known.rows.empty());
      std::uint32_t line = 0;
      std::size_t counted = 0;
      std::uint32_t end = 0;
      for (const auto& row : known.rows) {
        TEST_CHECK(&row == known.rows.data() || row.position >= end);
        TEST_CHECK(std::string_view(content).substr(row.position, row.text.size()) == row.text);
        line += static_cast<std::uint32_t>(std::count(content.begin() + counted, content.begin() + row.position, '\n'));
        counted = row.position;
        end = row.position + static_cast<std::uint32_t>(row.text.size());
        TEST_CHECK(row.line == line && !rig.view->lineHidden(line));
        TEST_CHECK(row.goneOn == (row.position > 0 && content[row.position - 1] != '\n'));
        TEST_CHECK(row.goesOn == (end < content.size() && content[end] != '\n'));
      }
    }

    // Of the characters in view, or of `most` of them: each leads to its place and back.
    void checkCharacters(std::size_t most) {
      const auto rows = rig.rows().rows;
      std::vector<std::uint32_t> places;
      std::optional<float> before;
      for (const auto& row : rows) {
        const auto first = rig.cellAt(row.position);
        if (!first) {
          continue;
        }
        TEST_CHECK(!before || first->y >= *before + first->height - 0.02F);
        before = first->y;
        if (first->y < 0 || first->y + first->height > static_cast<float>(rig.height)) {
          continue;
        }
        std::uint32_t at = 0;
        for (std::size_t i = 0; at < row.text.size(); ++i) {
          const bool plain = row.characters.empty();
          if (plain || row.characters[(i * 2) + 1] != 0) {
            places.push_back(row.position + at);
          }
          at += plain ? 1 : static_cast<unsigned char>(row.characters[i * 2]);
        }
      }
      if (places.size() > most) {
        std::ranges::shuffle(places, random);
        places.resize(most);
      }
      const float right = static_cast<float>(rig.width) - Style::scrollbarWidth;
      for (const auto place : places) {
        const auto cell = rig.cellAt(place);
        if (!cell || cell->y < 0 || cell->y + cell->height > static_cast<float>(rig.height)) {
          continue; // of a line that starts above the known rows, or scrolled away by a click before
        }
        TEST_CHECK(cell->x + cell->width <= right + 0.01F);
        const std::pair at{cell->x + (cell->width * 0.3F), cell->y + (cell->height / 2)};
        if (std::abs(at.first - clicked.first) < 10 && std::abs(at.second - clicked.second) < 10) {
          continue; // the two would be a double click
        }
        clicked = at;
        rig.click(at.first, at.second);
        if (rig.head() != place) {
          const auto now = rig.cellAt(place);
          std::println(
              stderr, "place {} leads to {}, it was at {}, {} and is at {}, {}, among {:?}", place, rig.head(), cell->x,
              cell->y, now ? now->x : -1, now ? now->y : -1, content.substr(place - std::min(place, 20U), 40)
          );
        }
        TEST_CHECK(rig.head() == place);
        const auto caret = rig.view->caretRect();
        const auto now = rig.cellAt(place); // the click may have scrolled
        TEST_CHECK(caret && now && std::abs(caret->x - now->x) < 0.01F && caret->y == now->y);
        ++looked;
      }
    }

    // Where the row at the top starts and ends; none when its line starts above the known rows, so that nobody but the
    // view can tell where it stands.
    std::optional<std::pair<std::size_t, std::size_t>> topRow() {
      const auto& row = rig.rowOf(rig.top());
      if (rig.cellAt(row.position)->y > 0 && rig.numberOf(row) > 0) {
        return std::nullopt;
      }
      return std::pair(row.position, row.position + std::max<std::size_t>(row.text.size(), 1));
    }

    void check(std::size_t most) {
      rig.view->setWrapped(true);
      rig.settle();
      checkRows();
      const auto top = topRow();
      const auto scrolled = rig.view->scrollY();
      const int width = std::exchange(rig.width, rig.width + 77);
      rig.settle();
      // The place it keeps may be anywhere in the row that was at the top.
      const auto now = topRow();
      const bool atEnd = rig.view->scrollY() >= rig.view->maxScrollY() - 1 || scrolled >= rig.view->maxScrollY() - 1;
      TEST_CHECK(atEnd || !top || !now || (now->first < top->second && top->first < now->second));
      rig.width = width;
      rig.settle();
      const auto again = topRow();
      TEST_CHECK(atEnd || (rig.view->scrollY() == scrolled && (!top || !again || *again == *top)));
      checkCharacters(most);
    }
  };

  std::string source(std::mt19937& random) {
    std::string out;
    for (int i = 0; i < 40; ++i) {
      out += std::format("int f{}(int a) {{\n\t// ", i);
      const auto pieces = random() % 60;
      for (std::size_t j = 0; j < pieces; ++j) {
        out += kPieces.at(random() % (kPieces.size() - 1));
      }
      out += "\n\tif (a) {\n\t\treturn call(a, \"" + std::string(random() % 90, 'x') + "\");\n\t}\n}\n";
    }
    return out;
  }

  void talks(::test::SceneCapture& capture, unsigned seed) {
    std::mt19937 random(seed);
    Talk talk(capture, source(random), seed);
    talk.check(20);
    for (int round = 0; round < 60; ++round) {
      const auto steps = 1 + talk.below(5);
      for (std::uint32_t i = 0; i < steps; ++i) {
        talk.step();
        if (talk.below(2) == 0) {
          (void)talk.rig.frame();
        }
      }
      talk.check(8);
    }
    TEST_CHECK(talk.looked > 200);
  }

  // One line of 100,000 characters of every kind, at its start, inside it and at its end.
  void readsALongLine(::test::SceneCapture& capture) {
    std::mt19937 random(3);
    std::string text;
    std::size_t characters = 0;
    while (characters < 100'000) {
      text += kPieces.at(random() % (kPieces.size() - 1));
      characters += 4;
    }
    text += "\nend\n";
    Talk talk(capture, text, 5);
    talk.check(10'000);
    for (const std::size_t to : {text.size() / 3, text.size() / 2, text.size() - 10}) {
      auto position = static_cast<std::uint32_t>(to);
      while ((static_cast<unsigned char>(text[position]) & 0xC0U) == 0x80U) {
        --position;
      }
      talk.rig.view->goTo(position);
      talk.rig.settle();
      talk.check(250);
      talk.rig.text->edit(request::insert("more of it "));
      talk.check(50);
      talk.rig.key('z', KeyMod::Ctrl, 'z');
    }
    TEST_CHECK(talk.looked > 1000);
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
  if (const Rig rig(*capture, "a"); !rig.view->mayWrap()) {
    std::println("skipped, as this engine breaks no lines");
    return 77;
  }
  const char* const more = std::getenv("LUCIOLE_TEST_SEEDS");
  const unsigned seeds = more != nullptr ? static_cast<unsigned>(std::stoul(more)) : 3;
  for (unsigned seed = 0; seed < seeds; ++seed) {
    std::println(stderr, "seed {}", seed);
    talks(*capture, seed);
  }
  readsALongLine(*capture);
  return 0;
}
