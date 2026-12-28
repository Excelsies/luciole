#include "engine_editor_rig.h"
#include "late_engine.h"
#include "ui/controls/editor_picture.h"

#include <array>
#include <cmath>
#include <cstdlib>
#include <format>
#include <map>
#include <optional>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <utility>

// A click means the character that was drawn under the pointer, also while the answer to an edit is on its way or is
// here and not drawn yet: it goes there, or nowhere.
namespace {
  using namespace luciole::test::engine;
  namespace incant = luciole::incant;
  using Clock = std::chrono::steady_clock;
  using luciole::test::LateEngine;

  constexpr std::uint32_t kCtrl = KeyMod::Ctrl;
  constexpr std::uint32_t kShift = KeyMod::Shift;
  constexpr auto kClicksApart = std::chrono::milliseconds(410);

  std::string selected(Rig& rig) {
    const auto& all = rig.selections();
    TEST_CHECK(all.size() == 1);
    const auto place = all.front();
    return rig.content().substr(place.start(), place.end() - place.start());
  }

  // Every second line is the same.
  std::string lines() {
    std::string out;
    for (int i = 0; i < 60; ++i) {
      out += i % 2 == 1 ? "foo();\n" : std::format("line {} here\n", i);
    }
    return out;
  }

  struct Point {
    float x = 0;
    float y = 0;
  };
  // A little inside the left half of a character, or of what is past the end of its line.
  Point pointOf(const Rig& rig, std::uint32_t line, std::uint32_t byte) {
    const auto cell = rig.view->cellRect(line, byte);
    TEST_CHECK(cell.has_value());
    return {.x = cell->x + (cell->width * 0.3F), .y = cell->y + (cell->height / 2)};
  }

  // An editor with the caret in the first line and the answer to a line break there on its way.
  struct Late {
    const LateEngine& engine;
    Rig rig;
    Point from; // `line 10 here`, before its n
    Point to;   // `line 12 here`, the same
    std::uint32_t at = 0;
    std::uint32_t until = 0;

    Late(::test::SceneCapture& capture, const LateEngine& late) : engine(late), rig(capture, lines()) {
      engine.delay(0, 0, 0);
      rig.focus();
      rig.settle();
      rig.select({caret(0)});
      from = pointOf(rig, 10, 2);
      to = pointOf(rig, 12, 2);
    }
    // The answer comes with the next 120 ms, and is not here yet when this returns.
    void sends(std::uint32_t sym, std::uint32_t modifiers = 0) {
      engine.delay(120, 120, 0);
      rig.key(sym, modifiers);
      rig.frame();
      TEST_CHECK(!rig.text->settled());
    }
    // It is here, and nothing is drawn since.
    void arrives() {
      Rig::until([&] { return rig.text->settled(); });
    }
    // Where these are now.
    void settle() {
      rig.settle();
      engine.delay(0, 0, 0);
      const auto now = rig.content();
      at = static_cast<std::uint32_t>(now.find("line 10 here"));
      until = static_cast<std::uint32_t>(now.find("line 12 here"));
    }
  };

  void clicksWhileLate(::test::SceneCapture& capture, const LateEngine& engine) {
    for (const bool here : {false, true}) {
      const auto clicked = [&](const std::function<void(Late&)>& act) {
        auto late = std::make_unique<Late>(capture, engine);
        late->sends(XKB_KEY_Return);
        if (here) {
          late->arrives();
        }
        act(*late);
        late->settle();
        return late;
      };
      const auto is = [](Late& late, std::uint32_t anchor, std::uint32_t head) {
        TEST_CHECK(late.rig.selections() == std::vector{(Selection{.anchor = anchor, .head = head})});
      };
      auto late = clicked([](Late& late) { late.rig.click(late.from.x, late.from.y); });
      is(*late, late->at + 2, late->at + 2);

      late = clicked([](Late& late) {
        late.rig.held = kShift;
        late.rig.click(late.from.x, late.from.y);
      });
      is(*late, 1, late->at + 2);

      late = clicked([](Late& late) {
        late.rig.click(late.from.x, late.from.y);
        late.rig.click(late.from.x, late.from.y);
      });
      TEST_CHECK(selected(late->rig) == "line");
      is(*late, late->at, late->at + 4);

      late = clicked([](Late& late) {
        late.rig.press(late.from.x, late.from.y);
        late.rig.dispatcher.pointerMotion(late.to.x, late.to.y, ++late.rig.serial);
        late.rig.release(late.to.x, late.to.y);
      });
      is(*late, late->at + 2, late->until + 2);

      // The middle button selects nothing when it is moved, also when the click before it had its turn meanwhile.
      late = clicked([](Late& late) {
        late.rig.click(late.from.x, late.from.y);
        (void)late.rig.dispatcher.pointerButton(late.from.x, late.from.y, BTN_MIDDLE, true, 1, 1, false);
        late.rig.settle();
        late.rig.dispatcher.pointerMotion(late.to.x, late.to.y, ++late.rig.serial);
        (void)late.rig.dispatcher.pointerButton(late.to.x, late.to.y, BTN_MIDDLE, false, 1, 2, false);
      });
      is(*late, late->at + 2, late->at + 2);

      // By words, and by lines.
      for (const int clicks : {2, 3}) {
        late = clicked([&](Late& late) {
          for (int i = 1; i < clicks; ++i) {
            late.rig.click(late.from.x, late.from.y);
          }
          late.rig.press(late.from.x, late.from.y);
          late.rig.dispatcher.pointerMotion(late.to.x, late.to.y, ++late.rig.serial);
          late.rig.release(late.to.x, late.to.y);
        });
        is(*late, late->at, late->until + (clicks == 2 ? 4 : 13));
      }

      // The menu is for the place under it, and puts the caret there.
      std::vector<std::uint32_t> asked;
      std::size_t menus = 0;
      late = clicked([&](Late& late) {
        late.rig.view->hooks.menuWanted = [&](const auto&, auto) { ++menus; };
        (void)late.rig.view->extend({.actions = [&](std::uint32_t position) {
          asked.push_back(position);
          return std::vector<EditorCommand>();
        }});
        (void)late.rig.dispatcher.pointerButton(late.from.x, late.from.y, BTN_RIGHT, true, 1, 1, false);
      });
      is(*late, late->at + 2, late->at + 2);
      TEST_CHECK(menus == 1 && asked == std::vector{late->at + 2});
    }
  }

  // A character right behind the caret is found again, also when the key did more there than put something in.
  void behindTheCaret(::test::SceneCapture& capture, const LateEngine& engine) {
    struct Case {
      std::string text;
      Selection from;
      std::string typed; // before, and answered
      std::uint32_t key;
      std::uint32_t at;    // of the click, in the text as it is drawn
      std::string content; // after it
      std::uint32_t is;
    };
    const std::array cases{
        // The blanks behind a line break after a bracket go.
        Case{.text = "(\tcd", .from = caret(1), .typed = "", .key = '\n', .at = 2, .content = "(\n    cd", .is = 6},
        // A closing bracket steps over the one that came with its partner.
        Case{.text = " cd", .from = caret(0), .typed = "(", .key = ')', .at = 3, .content = "() cd", .is = 3},
        Case{.text = " cd", .from = caret(0), .typed = "", .key = '(', .at = 1, .content = "() cd", .is = 3},
        // Around what is selected.
        Case{
            .text = "ab cd",
            .from = {.anchor = 0, .head = 2},
            .typed = "",
            .key = '(',
            .at = 1,
            .content = "(ab) cd",
            .is = 2
        },
        Case{
            .text = "ab cd",
            .from = {.anchor = 0, .head = 2},
            .typed = "",
            .key = '(',
            .at = 3,
            .content = "(ab) cd",
            .is = 5
        },
    };
    for (const auto& [text, from, typed, key, clicked, content, is] : cases) {
      engine.delay(0, 0, 0);
      Rig rig(capture, text);
      rig.focus();
      rig.settle();
      rig.select({from});
      rig.type(typed);
      rig.settle();
      const auto at = pointOf(rig, 0, clicked);
      engine.delay(120, 120, 0);
      rig.key(key == '\n' ? XKB_KEY_Return : key, 0, key == '\n' ? 0 : key);
      TEST_CHECK(!rig.text->settled());
      rig.click(at.x, at.y);
      rig.settle();
      if (rig.content() != content || rig.selections() != std::vector{caret(is)}) {
        const auto place = rig.selections().front();
        std::println(stderr, "'{}' became '{}', {} to {}", text, rig.content(), place.anchor, place.head);
      }
      TEST_CHECK(rig.content() == content && rig.selections() == std::vector{caret(is)});
    }
    engine.delay(0, 0, 0);
  }

  // What the selections tell is held against the text, and what they cannot tell is not guessed.
  void heldAgainstTheText() {
    const auto line = [](std::string text, std::vector<Selection> selections) {
      incant::Rows rows;
      rows.rows.emplace_back().text = std::move(text);
      rows.selections = std::move(selections);
      return rows;
    };
    const incant::TouchedLines first;
    const incant::EditSent insert(request::insert("X"));
    const auto before = line("ab cd", {caret(1)});
    const auto moved = incant::movedBy(before, line("aXb cd", {caret(2)}), insert, first);
    TEST_CHECK(moved.of(0) == 0U && moved.of(1) == 2U && moved.of(3) == 4U && moved.of(5) == 6U);
    const auto other = incant::movedBy(before, line("aXb d ", {caret(2)}), insert, first);
    TEST_CHECK(!other.of(0) && !other.of(3) && !other.of(5));
    // The first caret erased a pair, and of equal brackets nobody can tell which one went.
    const incant::EditSent erase(request::erase(incant::Direction::Backward, incant::EraseUnit::Character));
    const auto pair =
        incant::movedBy(line("()))x", {caret(1), caret(4)}), line(")x", {caret(0), caret(1)}), erase, first);
    TEST_CHECK(!pair.of(1) && !pair.of(2) && !pair.of(3));
    // When something else happened there, the lines above and below are known, and nothing in between.
    const auto three = [](std::string_view middle) {
      incant::Rows rows;
      rows.lineCount = 3;
      std::uint32_t position = 0;
      for (const auto text : {std::string_view("a"), middle, std::string_view("c")}) {
        auto& row = rows.rows.emplace_back();
        row.position = position;
        row.line = static_cast<std::uint32_t>(rows.rows.size()) - 1;
        row.text = text;
        position += static_cast<std::uint32_t>(text.size()) + 1;
      }
      rows.selections = {caret(3)};
      return rows;
    };
    const incant::TouchedLines middle{.first = 1, .last = 1, .moved = 0};
    const auto lines = incant::movedBy(three("b"), three("# b"), insert, middle);
    TEST_CHECK(lines.of(0) == 0U && lines.of(1) == 1U && !lines.of(2) && !lines.of(3) && lines.of(4) == 6U);
    // One below that is another one now tells of something else.
    auto changed = three("# b");
    changed.rows.back().text = "d";
    TEST_CHECK(!incant::movedBy(three("b"), changed, insert, middle).of(4));
  }

  // The rows of a layout: `texts` of the lines from the second of four, a bar where one is broken. A line may begin or
  // end outside of them.
  incant::Rows broken(std::initializer_list<std::string_view> texts, std::uint32_t caretAt, std::uint32_t from = 10) {
    incant::Rows rows;
    rows.layout = 1;
    rows.lineCount = 4;
    std::uint32_t line = 1;
    for (const auto whole : texts) {
      bool goneOn = false;
      for (auto left = whole; !left.empty();) {
        const auto at = std::min(left.find('|'), left.size());
        auto& row = rows.rows.emplace_back();
        row.position = from;
        row.line = line;
        row.goneOn = goneOn;
        row.goesOn = at < left.size();
        row.text = left.substr(0, at);
        from += static_cast<std::uint32_t>(at) + (row.goesOn ? 0 : 1);
        goneOn = true;
        left.remove_prefix(row.goesOn ? at + 1 : at);
      }
      ++line;
    }
    rows.selections = {caret(caretAt)};
    return rows;
  }

  // An edit in a broken line moves what its other rows hold, wherever the breaks are after it.
  void movesBrokenLines() {
    const incant::EditSent insert(request::insert("X"));
    const incant::TouchedLines second{.first = 1, .last = 2, .moved = 0};
    const auto before = broken({"abc |def |ghi", "next", "last"}, 15);
    auto moved = incant::movedBy(before, broken({"abc |dXef |ghi", "next", "last"}, 16), insert, second);
    TEST_CHECK(moved.of(10) == 10U && moved.of(14) == 14U && moved.of(15) == 16U && moved.of(18) == 19U);
    TEST_CHECK(moved.of(21) == 22U && moved.of(22) == 23U && moved.of(27) == 28U);
    moved = incant::movedBy(before, broken({"abc dX|ef ghi", "next", "last"}, 16), insert, second);
    TEST_CHECK(moved.of(14) == 14U && moved.of(18) == 19U && moved.of(27) == 28U);
    // Something else changed in another row of it.
    moved = incant::movedBy(before, broken({"abc |dXef |ghj", "next", "last"}, 16), insert, second);
    TEST_CHECK(!moved.of(14) && !moved.of(18) && moved.of(27) == 28U);
    // The lines below it are hidden, which are looked at no more than drawn. What is drawn still is.
    const auto folded = [](incant::Rows rows) {
      std::erase_if(rows.rows, [](const auto& row) { return row.line == 2; });
      return rows;
    };
    moved = incant::movedBy(folded(before), folded(broken({"abc |dXef |ghi", "next", "last"}, 16)), insert, second);
    TEST_CHECK(moved.of(10) == 10U && moved.of(18) == 19U && moved.of(27) == 28U);
    moved = incant::movedBy(folded(before), folded(broken({"abc |dXef |ghj", "next", "last"}, 16)), insert, second);
    TEST_CHECK(!moved.of(10) && !moved.of(18) && moved.of(27) == 28U);
    // The line begins above the rows, or the last one goes on below them: what is not known is not told.
    const auto late = [](incant::Rows rows) {
      rows.rows.front().goneOn = true;
      return rows;
    };
    const auto cut = [](incant::Rows rows) {
      rows.rows.back().goesOn = true;
      return rows;
    };
    moved = incant::movedBy(late(before), late(broken({"abc |dXef |ghj", "next", "last"}, 16)), insert, second);
    TEST_CHECK(!moved.of(9) && !moved.of(10) && moved.of(27) == 28U);
    const incant::TouchedLines third{.first = 1, .last = 1, .moved = 0};
    moved = incant::movedBy(cut(broken({"ab|cd", "next"}, 11)), cut(broken({"aX|bcd", "nex"}, 12)), insert, third);
    TEST_CHECK(moved.of(10) == 10U && moved.of(13) == 14U && moved.of(15) == 16U);
    moved = incant::movedBy(cut(broken({"ab|cd", "ne|xt"}, 11)), cut(broken({"aX|bcd", "n|ex"}, 12)), insert, third);
    TEST_CHECK(moved.of(10) == 10U && moved.of(13) == 14U && moved.of(15) == 16U);
    // The line the edit was in is above the rows, and with it what became of its text.
    const auto from = [](incant::Rows rows) {
      std::erase_if(rows.rows, [](const auto& row) { return row.line == 1; });
      return rows;
    };
    moved = incant::movedBy(from(before), from(broken({"abc |dXef |ghi", "next", "last"}, 16)), insert, second);
    TEST_CHECK(!moved.of(10) && !moved.of(18) && moved.of(27) == 28U);
    // Rows from the middle of one line look the same a row further on, and the edit was above them.
    const incant::TouchedLines above{.first = 0, .last = 0, .moved = 0};
    moved = incant::movedBy(
        late(cut(broken({"aaa |aaa "}, 5, 14))), late(cut(broken({"aaa |aaa "}, 6, 19))), insert, above
    );
    TEST_CHECK(!moved.of(14) && !moved.of(18));
  }

  // Erasing took the partner behind a caret as well, where the line is not given any further. A line between that caret
  // and the next looks the same one byte aside.
  void movesByAPartnerNotGiven() {
    const auto lines = [](std::vector<incant::Row> rows, std::vector<Selection> selections) {
      incant::Rows out;
      out.lineCount = 5;
      out.rows = std::move(rows);
      out.selections = std::move(selections);
      return out;
    };
    const auto row = [](std::uint32_t position, std::uint32_t line, std::string_view text, bool cut) {
      incant::Row out;
      out.position = position;
      out.line = line;
      out.cut = cut;
      out.text = text;
      return out;
    };
    const auto before = lines(
        {row(10, 1, "a(", true), row(20, 2, "xxxx", true), row(40, 3, "bcd", false), row(44, 4, "last", false)},
        {caret(12), caret(42)}
    );
    const auto after = lines(
        {row(10, 1, "ay", true), row(18, 2, "xxxx", true), row(38, 3, "bd", false), row(41, 4, "last", false)},
        {caret(11), caret(39)}
    );
    const incant::EditSent erase(request::erase(incant::Direction::Backward, incant::EraseUnit::Character));
    const auto moved = incant::movedBy(before, after, erase, incant::TouchedLines{.first = 1, .last = 3, .moved = 0});
    TEST_CHECK(!moved.of(20) && moved.of(9) == 9U && moved.of(44) == 41U);
  }

  // The picture by itself: a character in several bytes, text that is composed, a line that is not known.
  void thePicture() {
    using luciole::EditorPicture;
    const auto moves = [](std::vector<incant::Moved::Stretch> stayed) { return incant::Moved(std::move(stayed)); };
    EditorPicture picture;
    TEST_CHECK(picture.at(0, 0) == nullptr);
    picture.begin({.cellWidth = 10, .cellHeight = 10, .width = 100});
    const std::string wide = "\xE4\xB8\xAD";
    picture.add({.top = 0, .position = 0, .bytes = 5}, luciole::editing::RowCells("a" + wide + "b"));
    picture.add(
        {.top = 10, .position = 6, .bytes = 2, .composedAt = 1, .composed = 2}, luciole::editing::RowCells("axyb")
    );
    picture.addUnknown(20);
    const auto character = picture.at(12, 5);
    TEST_CHECK(character && character->under() == 1U && character->near() == 1U && picture.at(28, 5)->near() == 4U);
    TEST_CHECK(
        picture.at(2, 15)->under() == 6U && picture.at(32, 15)->under() == 7U && picture.at(60, 15)->near() == 8U
    );
    TEST_CHECK(!picture.at(12, 15) && !picture.at(28, 15) && !picture.at(2, 25));
    // Something is put in the middle of it.
    picture.follow(moves({{.first = 0, .last = 2}, {.first = 2, .by = 1}}));
    TEST_CHECK(!character->under() && !picture.at(12, 5)->under() && picture.at(32, 5)->under() == 5U);
    for (std::size_t i = 1; i < EditorPicture::kMostEdits; ++i) {
      picture.follow(moves({{.first = 0}}));
    }
    TEST_CHECK(picture.at(2, 5)->under() == 0U);
    const auto held = picture.at(2, 5);
    picture.follow(moves({{.first = 0}}));
    TEST_CHECK(!picture.at(2, 5)->under() && held->under() == 0U);
  }

  // The same with a line in three rows, which start two cells further in after the first.
  void thePictureOfRows() {
    luciole::EditorPicture picture;
    picture.begin({.left = 40, .gutter = 30, .cellWidth = 10, .cellHeight = 10, .width = 200});
    picture.add({.top = 0, .position = 5, .bytes = 4, .line = 5}, luciole::editing::RowCells("abc ", "", 0));
    picture.add(
        {.top = 10, .position = 9, .bytes = 3, .line = 5, .starts = false}, luciole::editing::RowCells("def", "", 2)
    );
    picture.add(
        {.top = 20,
         .position = 12,
         .bytes = 2,
         .line = 5,
         .starts = false,
         .closed = true,
         .composedAt = 1,
         .composed = 2,
         .shift = 20},
        luciole::editing::RowCells("gxyh", "", 2)
    );
    const auto first = picture.at(62, 5);
    TEST_CHECK(first && first->under() == 7U && first->line == 5U && first->starts && !first->closed);
    TEST_CHECK(picture.at(95, 5)->under() == 9U && picture.at(95, 5)->past > 0); // its end is the next one's start
    TEST_CHECK(picture.at(42, 15)->under() == 9U && picture.at(72, 15)->under() == 10U && picture.at(98, 15));
    TEST_CHECK(picture.at(88, 15)->near() == 12U && !picture.at(62, 15)->starts);
    const auto last = picture.at(72, 25);
    TEST_CHECK(last && last->under() == 13U && last->closed && last->line == 5U && !last->starts);
    TEST_CHECK(picture.at(42, 25)->under() == 12U && !picture.at(52, 25) && picture.at(85, 25)->under() == 14U);
  }

  // Where it is not known what became of the character, or it is gone, nothing happens at all.
  void nowhere(::test::SceneCapture& capture, const LateEngine& engine) {
    Late undone(capture, engine);
    undone.rig.key('x', 0, 'x');
    undone.rig.settle();
    undone.sends('z', kCtrl);
    undone.rig.press(undone.from.x, undone.from.y);
    undone.rig.dispatcher.pointerMotion(undone.to.x, undone.to.y, ++undone.rig.serial);
    undone.rig.release(undone.to.x, undone.to.y);
    std::size_t menus = 0;
    undone.rig.view->hooks.menuWanted = [&](const auto&, auto) { ++menus; };
    (void)undone.rig.dispatcher.pointerButton(undone.from.x, undone.from.y, BTN_RIGHT, true, 1, 1, false);
    undone.settle();
    TEST_CHECK(undone.rig.selections() == std::vector{caret(0)} && menus == 0);
    undone.rig.click(undone.from.x, undone.from.y); // it is drawn now
    TEST_CHECK(undone.rig.selections() == std::vector{caret(undone.at + 2)});

    Late erased(capture, engine);
    erased.rig.select({{.anchor = erased.rig.text->rows().rows[10].position, .head = 0}});
    erased.sends(XKB_KEY_Delete);
    const auto [x, y] = pointOf(erased.rig, 3, 2);
    erased.rig.click(x, y);
    erased.settle();
    TEST_CHECK(erased.at == 0 && erased.rig.selections() == std::vector{caret(0)});

    // The end of a line with a new line break at it may mean either line.
    for (const bool last : {false, true}) {
      Late broken(capture, engine);
      if (last) {
        broken.rig.key(XKB_KEY_End, kCtrl);
        broken.rig.type("end");
        broken.rig.settle();
      }
      const auto line = last ? broken.rig.text->rows().lineCount - 1 : 10;
      const auto& row = broken.rig.text->rows().rows[line - broken.rig.text->rows().firstRow];
      const auto start = row.position;
      const auto length = static_cast<std::uint32_t>(row.text.size());
      broken.rig.select({caret(start + length)});
      const auto end = pointOf(broken.rig, line, length);
      broken.sends(XKB_KEY_Return);
      broken.rig.key(XKB_KEY_Up);
      broken.rig.click(end.x + 30, end.y);
      broken.settle();
      TEST_CHECK(broken.rig.selections() == std::vector{caret(start)});
    }

    // What the pointer pressed goes away while the button is held.
    Late gone(capture, engine);
    gone.rig.press(gone.from.x, gone.from.y);
    gone.rig.settle();
    gone.rig.key(XKB_KEY_Delete);
    gone.rig.settle();
    gone.rig.dispatcher.pointerMotion(gone.to.x, gone.to.y, ++gone.rig.serial);
    gone.rig.release(gone.to.x, gone.to.y);
    gone.settle();
    TEST_CHECK(gone.rig.selections().front().empty());
  }

  // A drag goes on from the character it began at, whatever is typed meanwhile, and ends when that is gone.
  void dragsFromThePress(::test::SceneCapture& capture, const LateEngine& engine) {
    enum class Case : std::uint8_t { Typed, WordTyped, Unknown };
    for (const auto what : {Case::Typed, Case::WordTyped, Case::Unknown}) {
      Late late(capture, engine);
      auto& rig = late.rig;
      const auto& [x, y] = late.from;
      if (what == Case::WordTyped) {
        rig.click(x, y);
      }
      rig.press(x, y);
      rig.settle();
      if (what == Case::Unknown) {
        rig.text->edit(request::changePlaces("line", "a longer line", {0})); // somebody else's, above it
      } else {
        rig.type("xy");
      }
      rig.settle();
      const auto before = rig.selections();
      rig.dispatcher.pointerMotion(x + 1, y, ++rig.serial); // it rests
      TEST_CHECK(rig.selections() == before);
      rig.dispatcher.pointerMotion(late.to.x, late.to.y, ++rig.serial);
      rig.release(late.to.x, late.to.y);
      rig.settle();
      const auto after = static_cast<std::uint32_t>(rig.content().find("line 12 here")) + 2;
      if (what == Case::Typed) {
        const auto at = static_cast<std::uint32_t>(rig.content().find("lixyne 10 here"));
        TEST_CHECK(rig.selections() == std::vector{(Selection{.anchor = at + 4, .head = after})});
      } else {
        TEST_CHECK(rig.selections() == before);
      }
    }
  }

  // The first click shows its line whole and moves the view; the next ones mean the same place, and so does a pointer
  // that rests.
  void clicksOnTheLastLine(::test::SceneCapture& capture, const LateEngine& engine) {
    engine.delay(0, 0, 0);
    std::string text;
    for (int i = 0; i < 200; ++i) {
      text += std::format("word{} other{}\n", i, i);
    }
    int moved = 0;
    for (const int height : {300, 307, 311, 318}) {
      Rig rig(capture, text);
      rig.height = height;
      rig.focus();
      for (std::uint32_t line = 16;; ++line) {
        const auto shows = [&] {
          rig.select({caret(0)});
          rig.view->scrollTo(0, 0);
          rig.settle();
          std::this_thread::sleep_for(kClicksApart);
          const auto cell = rig.view->cellRect(line, 2);
          return cell && cell->y < static_cast<float>(height)
              ? std::optional(
                    Point{.x = cell->x + 2, .y = std::min(cell->y + (cell->height / 2), static_cast<float>(height) - 1)}
                )
              : std::nullopt;
        };
        const auto at = shows();
        if (!at) {
          TEST_CHECK(line > 16);
          break;
        }
        const auto word = std::format("word{}", line);
        const auto start = static_cast<std::uint32_t>(text.find(word));
        rig.click(at->x, at->y);
        rig.settle();
        const bool scrolled = rig.view->scrollY() > 0;
        moved += scrolled ? 1 : 0;
        TEST_CHECK(rig.selections() == std::vector{caret(start + 2)});
        rig.click(at->x, at->y);
        TEST_CHECK(selected(rig) == word);
        rig.press(at->x, at->y);
        TEST_CHECK(selected(rig) == std::format("{} other{}\n", word, line));
        rig.release(at->x, at->y);
        if (!scrolled) {
          continue;
        }
        // A hand that shakes selects nothing, and a drag begins where the press was.
        TEST_CHECK(shows().has_value());
        rig.press(at->x, at->y);
        rig.settle();
        rig.dispatcher.pointerMotion(at->x + 1, at->y, ++rig.serial);
        TEST_CHECK(rig.selections() == std::vector{caret(start + 2)});
        const auto to = pointOf(rig, line - 3, 0);
        rig.dispatcher.pointerMotion(to.x, to.y, ++rig.serial);
        rig.release(to.x, to.y);
        const auto above = static_cast<std::uint32_t>(text.find(std::format("word{}", line - 3)));
        TEST_CHECK(rig.selections() == std::vector{(Selection{.anchor = start + 2, .head = above})});
      }
    }
    TEST_CHECK(moved >= 3);
  }

  // Random chains of edits in a text of equal lines, and a click at some moment. Where the character went tells a twin:
  // the same keys, each waited for, with a mark of the engine on the character.
  struct Twins {
    enum class Way : std::uint8_t { Click, Extend, Double, Triple, Drag };
    struct Key {
      std::string name;
      std::uint32_t sym = 0;
      std::uint32_t modifiers = 0;
      std::uint32_t utf32 = 0;
      std::string pasted = {}; // NOLINT(readability-redundant-member-init)
      bool simple = true;      // must be followed
    };
    // A character that was drawn, in the text after so many edits.
    struct Target {
      std::size_t edits = 0;
      std::uint32_t first = 0;
      std::uint32_t last = 0; // exclusive
      bool after = false;
      bool past = false; // the end of a row that goes on, which a selection ending there takes whole
      Point point;
    };
    struct Count {
      std::size_t right = 0;
      std::size_t gone = 0;    // the character is, and nothing happened
      std::size_t refused = 0; // it is still there, and nothing happened
      std::size_t all() const { return right + gone + refused; }
      void add(const Count& more) {
        right += more.right;
        gone += more.gone;
        refused += more.refused;
      }
    };

    ::test::SceneCapture& capture;
    std::filesystem::path real;
    std::string late;
    const LateEngine& engine;
    std::mt19937 random;
    std::unique_ptr<Rig> rig;
    std::unique_ptr<Rig> twin;
    std::map<std::string, Count> counts; // by the kind of the edits between the picture and the click
    Count alone;                         // after edits that must be followed, at one caret or selection
    Count several;                       // and at more
    std::size_t stalled = 0;    // rounds left out, which took longer than the engine takes for one step of undo
    Clock::duration played{};   // by the twin
    std::vector<bool> followed; // which of the keys must be
    std::size_t caretCount = 1; // the edits of a round began with
    Point lastPress;
    Clock::time_point pressed;

    Twins(::test::SceneCapture& scene, std::filesystem::path program, const LateEngine& lateness, unsigned seed)
        : capture(scene), real(std::move(program)), late(std::getenv("INCANT_ENGINE")), engine(lateness), random(seed) {
    }

    std::size_t below(std::size_t count) { return random() % count; }

    std::string content() {
      constexpr std::array<std::string_view, 9> kLines{
          "",
          "a b a b",
          "a b a b",
          "    x = (1);",
          "    x = (1);",
          "}",
          "if (a) {",
          "\taa aa",
          "\u00e4\u00e4 \u4e2d\u4e2d e\u0301",
      };
      // Rows of about 14 cells, where lines are broken.
      constexpr std::array<std::string_view, 4> kLong{
          "aa b aa b aa b aa b aa b aa b aa b",
          "    if (aaaa) { aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa(b); }",
          "\u00e4\u00e4 \u4e2d\u4e2d\u4e2d\u4e2d\u4e2d\u4e2d\u4e2d\u4e2d e\u0301e\u0301\taa\taa",
          "a b a b a b a b a b a b a b a b a b",
      };
      std::string out;
      for (std::size_t left = 14 + below(50); left > 0; --left) {
        out += wrapsAll() && below(2) == 0 ? kLong[below(kLong.size())] : kLines[below(kLines.size())];
        out += '\n';
      }
      return out + "end";
    }

    void start() {
      const auto text = content();
      twin.reset();
      TEST_CHECK(::setenv("INCANT_ENGINE", real.c_str(), 1) == 0);
      twin = std::make_unique<Rig>(capture, text, "a.c");
      TEST_CHECK(::setenv("INCANT_ENGINE", late.c_str(), 1) == 0);
      rig.reset();
      rig = std::make_unique<Rig>(capture, text, "a.c");
      if (wrapsAll()) {
        rig->width = 190;
        twin->width = 190;
      }
      twin->focus();
      twin->settle();
      rig->focus();
      rig->settle();
    }

    // Until all keys are done and answered.
    static void calm(Rig& one) {
      Rig::until([&] { return one.view->line().idle() && one.text->settled(); });
    }

    void press(Rig& one, const Key& key) const {
      if (!key.pasted.empty()) {
        one.clipboard.each.push_back(key.pasted); // a paste that waits still means this one
      }
      one.key(key.sym, key.modifiers, key.utf32);
    }

    Key key(bool simple) {
      const auto letter = [](char c) {
        const auto code = static_cast<std::uint32_t>(static_cast<unsigned char>(c));
        return Key{.name = std::string(1, c), .sym = code, .utf32 = code};
      };
      const auto paste = [](std::string text) {
        return Key{.name = "paste", .sym = 'v', .modifiers = kCtrl, .pasted = std::move(text)};
      };
      if (!simple) {
        const std::array others{
            Key{.name = "undo", .sym = 'z', .modifiers = kCtrl, .simple = false},
            Key{.name = "redo", .sym = 'y', .modifiers = kCtrl, .simple = false},
            Key{.name = "comment", .sym = XKB_KEY_slash, .modifiers = kCtrl, .simple = false},
            Key{.name = "outdent", .sym = XKB_KEY_ISO_Left_Tab, .modifiers = kShift, .simple = false},
        };
        return others[below(others.size())];
      }
      const std::array keys{
          letter('a'),
          letter('b'),
          letter(' '),
          letter('('),
          letter(')'),
          letter('{'),
          letter('}'),
          letter('"'),
          Key{.name = "Enter", .sym = XKB_KEY_Return},
          Key{.name = "Enter", .sym = XKB_KEY_Return},
          Key{.name = "Backspace", .sym = XKB_KEY_BackSpace},
          Key{.name = "Backspace", .sym = XKB_KEY_BackSpace},
          Key{.name = "Delete", .sym = XKB_KEY_Delete},
          Key{.name = "Ctrl+Backspace", .sym = XKB_KEY_BackSpace, .modifiers = kCtrl},
          Key{.name = "Ctrl+Delete", .sym = XKB_KEY_Delete, .modifiers = kCtrl},
          Key{.name = "Tab", .sym = XKB_KEY_Tab},
          paste("ab"),
          paste("a b a b\n"),
          paste("}\n\na"),
          Key{.name = "Left", .sym = XKB_KEY_Left},
          Key{.name = "Down", .sym = XKB_KEY_Down},
      };
      return keys[below(keys.size())];
    }

    std::vector<luciole::editing::RowCell> cellsOf(const incant::Row& row) const {
      const auto cells = rig->text->rows().layout != 0
          ? luciole::editing::RowCells(row.text, row.characters, row.indent)
          : luciole::editing::RowCells(row.text);
      return cells.between(0, UINT32_MAX);
    }

    // Some character or line end in view, as it is drawn now.
    std::optional<Target> target() {
      const auto& rows = rig->text->rows();
      const bool beside = below(2) == 0; // where the edits are
      for (int tries = 0; tries < 50; ++tries) {
        auto index = below(rows.rows.size());
        const bool atCaret = tries < 10 && beside && rows.caretRow - rows.firstRow < rows.rows.size();
        if (atCaret) {
          index = rows.caretRow - rows.firstRow;
        }
        const auto& row = rows.rows[index];
        const auto line = row.line;
        auto start = index; // of the line
        while (start > 0 && rows.rows[start].goneOn) {
          --start;
        }
        if (rows.rows[start].goneOn) {
          continue;
        }
        const auto before = row.position - rows.rows[start].position;
        const auto cells = cellsOf(row);
        auto which = below(cells.size() + 1);
        if (atCaret && tries < 5) { // at most two characters from it
          const auto caretByte = rows.layout != 0 ? rows.caretPosition - row.position : rows.caretColumn;
          const auto next = std::ranges::lower_bound(cells, caretByte, {}, &luciole::editing::RowCell::byte);
          const auto near = static_cast<std::size_t>(next - cells.begin()) + below(4);
          which = std::min(near - std::min<std::size_t>(near, 2), cells.size());
        }
        const bool end = which == cells.size();
        if (end && line + 1 == rows.lineCount) {
          continue; // no mark holds the end of the text
        }
        // Past the end of a row whose line goes on is before its last character, which is where End goes.
        const bool wrapsHere = end && row.goesOn;
        const auto byte = wrapsHere ? cells.back().byte
            : end                   ? static_cast<std::uint32_t>(row.text.size())
                                    : cells[which].byte;
        const auto last = wrapsHere ? cells.back().end : end ? byte + 1 : cells[which].end;
        auto rect = rig->view->cellRect(line, before + byte);
        if (wrapsHere && rect) {
          rect->x += rect->width * static_cast<float>(cells.back().cells);
        }
        if (!rect || rect->y < 0 || rect->y + rect->height > static_cast<float>(rig->height)) {
          continue;
        }
        const bool after = !end && below(2) == 1;
        const float width = rect->width * (end ? 2.0F : static_cast<float>(cells[which].cells));
        const Point point{.x = rect->x + (width * (after ? 0.8F : 0.2F)), .y = rect->y + (rect->height / 2)};
        if (point.x >= static_cast<float>(rig->width)) {
          continue;
        }
        return Target{
            .edits = rig->text->answeredEdits(),
            .first = row.position + byte,
            .last = row.position + last,
            .after = after,
            .past = wrapsHere,
            .point = point
        };
      }
      return std::nullopt;
    }

    // Some carets or selections, the same in both.
    void carets() {
      const auto& rows = rig->text->rows();
      std::vector<Selection> wanted;
      const std::size_t count = below(3) == 0 ? 2 + below(3) : 1;
      for (std::size_t i = 0; i < count; ++i) {
        const auto& row = rows.rows[below(rows.rows.size())];
        const auto cells = cellsOf(row);
        const auto place = [&] {
          const auto which = below(cells.size() + 1);
          return row.position
              + (which == cells.size() ? static_cast<std::uint32_t>(row.text.size()) : cells[which].byte);
        };
        const auto anchor = place();
        wanted.push_back({.anchor = anchor, .head = below(4) == 0 ? place() : anchor});
      }
      // The engine remembers the brackets it closed while a caret is in them, which may have left them in one of the
      // two only. At the start of the text it is in none.
      const auto top = rig->view->scrollY();
      rig->select({caret(0)});
      rig->view->scrollTo(0, top);
      rig->select(wanted);
      twin->text->move(request::select({caret(0)}));
      twin->select(wanted);
      calm(*twin);
      TEST_CHECK(twin->text->rows().selections == rig->text->rows().selections);
    }

    std::vector<incant::Mark> marks() const {
      std::optional<std::vector<incant::Mark>> found;
      twin->text->ask(request::marks(9), [&](incant::Reply reply) {
        const auto* const given = std::get_if<incant::Marks>(&reply);
        TEST_CHECK(given != nullptr);
        found = given->marks;
      });
      Rig::until([&] { return found.has_value(); });
      std::ranges::sort(*found, {}, &incant::Mark::id);
      return *found;
    }

    void act(Way way, const Target& from, const Target& to) {
      const auto& [x, y] = from.point;
      rig->held = way == Way::Extend ? kShift : 0;
      rig->press(x, y);
      if (way == Way::Double || way == Way::Triple) {
        rig->release(x, y);
        rig->press(x, y);
      }
      if (way == Way::Triple) {
        rig->release(x, y);
        rig->press(x, y);
      }
      if (way == Way::Drag) {
        rig->dispatcher.pointerMotion(to.point.x, to.point.y, ++rig->serial);
        rig->release(to.point.x, to.point.y);
      } else {
        rig->release(x, y);
      }
      rig->held = 0;
      lastPress = from.point;
      pressed = Clock::now();
    }

    void round(int most, int pause, bool simple) {
      const std::size_t length = 1 + below(5);
      std::vector<Key> keys;
      keys.reserve(length);
      for (std::size_t i = 0; i < length; ++i) {
        keys.push_back(key(simple || below(3) > 0));
      }
      carets();
      const auto way = static_cast<Way>(below(5));
      const auto began = rig->text->answeredEdits();
      std::vector<std::optional<Target>> seen;
      const auto look = [&] {
        rig->frame();
        seen = {target(), target()};
      };
      look();
      engine.delay(0, most, static_cast<unsigned>(random()));
      const auto started = Clock::now();
      for (const auto& key : keys) {
        press(*rig, key);
        if (pause > 0) {
          std::this_thread::sleep_for(std::chrono::milliseconds(below(static_cast<std::size_t>(pause))));
          Rig::pump();
        }
        if (below(3) == 0) {
          look();
        }
      }
      if (!seen[0] || !seen[1]) {
        calm(*rig);
        const auto took = Clock::now() - started;
        engine.delay(0, 0, 0);
        play(keys, {}, 0);
        (void)same(keys, took);
        return;
      }
      const auto from = *seen[0];
      const auto to = *seen[1];
      const bool again = std::abs(from.point.x - lastPress.x) <= 6 && std::abs(from.point.y - lastPress.y) <= 6;
      const auto typed = Clock::now() - started;
      if (again) {
        std::this_thread::sleep_until(pressed + kClicksApart);
      }
      act(way, from, to);
      const auto acted = Clock::now();
      calm(*rig);
      const auto took = typed + (Clock::now() - acted);
      engine.delay(0, 0, 0);
      const auto given = rig->text->rows().selections;

      const auto version = from.edits - began;
      const auto after = play(keys, {from, to}, version);
      if (!same(keys, took)) {
        return;
      }
      const auto untouched = twin->text->rows().selections;
      std::optional<std::vector<Selection>> half; // a drag whose end was not followed is the press alone
      const auto wanted = [&] -> std::optional<std::vector<Selection>> {
        const auto gone = [](const incant::Mark& mark) { return mark.end <= mark.start; };
        if (gone(after[0])) {
          return std::nullopt;
        }
        const auto near = [](const Target& target, const incant::Mark& mark) {
          return target.after ? mark.end : mark.start;
        };
        const auto at = near(from, after[0]);
        // Where a selection from `anchor` to the point of a target ends.
        const auto headAt = [&](std::uint32_t anchor, const Target& target, const incant::Mark& mark) {
          const auto there = near(target, mark);
          return target.past && there >= anchor ? mark.end : there;
        };
        if (way == Way::Drag) {
          half = std::vector{caret(at)};
          if (gone(after[1])) {
            return half;
          }
        }
        switch (way) {
        case Way::Click:
          twin->text->move(request::select({caret(at)}));
          break;
        case Way::Extend:
          twin->text->move(
              request::select(
                  {{.anchor = untouched.front().anchor, .head = headAt(untouched.front().anchor, from, after[0])}}
              )
          );
          break;
        case Way::Double:
          twin->text->move(request::pick(after[0].start, incant::PickUnit::Word, false));
          break;
        case Way::Triple:
          twin->text->move(request::pick(after[0].start, incant::PickUnit::Line, false));
          break;
        case Way::Drag:
          // Pressed past a row's end, going back takes the last character, and staying there takes nothing.
          const auto head = near(to, after[1]);
          if (from.past && head < after[0].end) {
            const bool stays = to.past && head == at;
            twin->text->move(request::select({{.anchor = stays ? at : after[0].end, .head = head}}));
          } else {
            twin->text->move(request::select({{.anchor = at, .head = headAt(at, to, after[1])}}));
          }
          break;
        }
        calm(*twin);
        return twin->text->rows().selections;
      }();
      tell(keys, version, way, from, given, half.value_or(untouched), untouched, wanted);
    }

    // Both have the same text. The engine undoes in one step what was typed within a second of the letter before, so a
    // round that took as long on a busy machine is left out when they have not; anything else is an error.
    bool same(const std::vector<Key>& keys, Clock::duration took) {
      const auto one = rig->content();
      const auto other = twin->content();
      if (one == other) {
        return true;
      }
      const bool undoes =
          std::ranges::any_of(keys, [](const Key& key) { return key.name == "undo" || key.name == "redo"; });
      if (!undoes || std::max(took, played) < std::chrono::seconds(1)) {
        std::string all;
        for (const auto& key : keys) {
          all += key.name + " ";
        }
        std::println("after {}the text is\n<<{}>>\nand each waited for\n<<{}>>", all, one, other);
        TEST_CHECK(false);
      }
      ++stalled;
      start();
      return false;
    }

    // The keys, each waited for. Marks are put on these characters when so many edits are done, and given back as they
    // are in the end.
    std::vector<incant::Mark>
    play(const std::vector<Key>& keys, const std::vector<Target>& targets, std::size_t version) {
      const auto started = Clock::now();
      const auto began = twin->text->answeredEdits();
      caretCount = twin->text->rows().selections.size();
      bool marked = targets.empty();
      const auto mark = [&] {
        if (!marked && twin->text->answeredEdits() - began == version) {
          std::vector<incant::Mark> wanted;
          wanted.reserve(targets.size());
          for (const auto& target : targets) {
            wanted.push_back({
                .layer = 9,
                .start = target.first,
                .end = target.last,
                .id = static_cast<std::uint32_t>(wanted.size()),
            });
          }
          twin->text->ask(request::mark(9, wanted), [](const incant::Reply&) {});
          marked = true;
        }
      };
      mark();
      followed.clear();
      for (const auto& key : keys) {
        const bool plain = std::ranges::all_of(twin->text->rows().selections, &Selection::empty);
        followed.push_back(key.simple && (plain || key.name != "Tab")); // which moves the lines selected
        press(*twin, key);
        calm(*twin);
        twin->settle(); // what a bracket brings hangs on the colors, which are read for what is drawn
        mark();
      }
      TEST_CHECK(marked);
      played = Clock::now() - started;
      return targets.empty() ? std::vector<incant::Mark>() : marks();
    }

    void tell(
        const std::vector<Key>& keys, std::size_t version, Way way, const Target& from,
        const std::vector<Selection>& given, const std::vector<Selection>& half,
        const std::vector<Selection>& untouched, const std::optional<std::vector<Selection>>& wanted
    ) {
      // Motions are no edits; the rest of the keys counts from the picture on.
      std::vector<std::string> since;
      bool simple = true;
      std::size_t edits = 0;
      for (std::size_t i = 0; i < keys.size(); ++i) {
        const bool motion = keys[i].name == "Left" || keys[i].name == "Down";
        edits += motion ? 0 : 1;
        if (!motion && edits > version) {
          simple = simple && followed[i];
          since.push_back(keys[i].name);
        }
      }
      const auto kind = since.empty() ? std::string("nothing")
          : !simple                   ? std::string("undo, comment and the like")
          : since.size() == 1         ? since.front()
                                      : std::string("several");
      Count count;
      if (wanted && given == *wanted) {
        count.right = 1;
      } else if (given == untouched || given == half) {
        count.refused = wanted ? 1 : 0;
        count.gone = wanted ? 0 : 1;
        TEST_CHECK(!since.empty());
      } else {
        std::string all;
        for (const auto& key : keys) {
          all += key.name + " ";
        }
        std::println(
            "after {}(the picture was that after {} edits) way {} at byte {}{}: {}-{}, and not {}", all, version,
            static_cast<int>(way), from.first, from.after ? " behind it" : "", given.front().anchor, given.front().head,
            wanted ? std::format("{}-{}", wanted->front().anchor, wanted->front().head) : "nothing"
        );
        TEST_CHECK(false);
      }
      counts[kind].add(count);
      if (simple && !since.empty()) {
        (caretCount == 1 ? alone : several).add(count);
      }
    }
  };

  void twins(::test::SceneCapture& capture, const std::filesystem::path& real, const LateEngine& engine) {
    unsigned first = 1;
    unsigned texts = 6;
    unsigned rounds = 60;
    int most = 12; // milliseconds an answer takes
    int pause = 8; // and there are between two keys
    if (const auto* const wish = std::getenv("LUCIOLE_RANDOM_CLICKS")) {
      std::istringstream(wish) >> first >> texts >> rounds >> most >> pause;
    }
    std::map<std::string, Twins::Count> counts;
    Twins::Count alone;
    Twins::Count several;
    std::size_t stalled = 0;
    for (unsigned i = 0; i < texts; ++i) {
      Twins run(capture, real, engine, first + i);
      run.start();
      for (unsigned j = 0; j < rounds; ++j) {
        if (run.rig->text->rows().lineCount < 8 || run.rig->text->rows().lineCount > 90) {
          run.start();
        }
        run.round(most, pause, i % 3 != 2);
      }
      stalled += run.stalled;
      alone.add(run.alone);
      several.add(run.several);
      for (const auto& [kind, count] : run.counts) {
        counts[kind].add(count);
      }
    }
    std::size_t all = 0;
    const auto say = [](const std::string& kind, const Twins::Count& count) {
      std::println(
          "clicks after {}: {}, right {}, on what is gone {}, not followed {}", kind, count.all(), count.right,
          count.gone, count.refused
      );
    };
    for (const auto& [kind, count] : counts) {
      say(kind, count);
      all += count.all();
    }
    say("edits that are followed at one caret", alone);
    say("the same at several", several);
    std::println("{} clicks, {} rounds left out, as the machine was busy", all, stalled);
    TEST_CHECK(stalled * 20 <= all);
    // Several carets are often partly in lines that are not known, and then it is not known what they changed.
    TEST_CHECK(alone.refused * 10 <= alone.right && several.refused <= several.right);
  }
} // namespace

int main() {
  const auto real = program();
  if (!real) {
    return 77;
  }
  std::string reason;
  const auto capture = ::test::SceneCapture::create(reason);
  if (!capture) {
    std::println("skipped: {}", reason);
    return 77;
  }
  setPalette(luciole::test::tiles::testPalette());
  const LateEngine engine;
  if (std::getenv("LUCIOLE_RANDOM_CLICKS") == nullptr) {
    clicksWhileLate(*capture, engine);
    behindTheCaret(*capture, engine);
    heldAgainstTheText();
    movesBrokenLines();
    movesByAPartnerNotGiven();
    thePicture();
    thePictureOfRows();
    nowhere(*capture, engine);
    dragsFromThePress(*capture, engine);
    clicksOnTheLastLine(*capture, engine);
  }
  twins(*capture, *real, engine);
  return 0;
}
