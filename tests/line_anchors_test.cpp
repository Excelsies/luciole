#include "engine_editor_rig.h"
#include "incant/line_anchors.h"
#include "incant/line_places.h"

#include <array>
#include <glib.h>
#include <random>
#include <string>
#include <vector>

// Things kept on the lines of a text in the real engine, against the lines their texts are on.
namespace incant = luciole::incant;
namespace request = luciole::incant::request;
using luciole::test::engine::program;
using luciole::test::engine::Rig;
using Anchors = std::vector<incant::LineAnchors::Anchor>;

namespace {
  struct Held {
    std::unique_ptr<incant::EditedText> text;
    std::unique_ptr<incant::LineAnchors> anchors;
    std::size_t moves = 0;
    std::uint64_t answers = 0; // to requests, those of the anchors included

    explicit Held(const std::string& content, incant::LineAnchors::Follow follow = incant::LineAnchors::Follow::Lines) {
      text = std::make_unique<incant::EditedText>(*incant::Engine::shared(program().value()));
      bool opened = false;
      text->open("a.txt", content, [&](const auto& refusal) { opened = !refusal; });
      Rig::until([&] { return opened; });
      text->look(0, 5);
      Rig::until([&] { return text->heard() > 0; });
      anchors = std::make_unique<incant::LineAnchors>(*text, 4, follow);
      anchors->onMoved = [this] { ++moves; };
      text->onRows = [this](auto) {
        if (anchors) {
          anchors->heard();
        }
      };
    }
    void settle() {
      Rig::until([&] { return text->settled() && anchors->settled(); });
    }
    void put(Anchors wanted) {
      anchors->change([&](Anchors& all) { all = std::move(wanted); });
      settle();
    }
    std::uint32_t lineOf(std::uint32_t id) const {
      return std::ranges::find(anchors->anchors(), id, &incant::LineAnchors::Anchor::id)->first;
    }
    std::string content() const {
      std::optional<std::string> bytes;
      text->copy([&](auto given) { bytes = std::move(*given); });
      Rig::until([&] { return bytes.has_value(); });
      return *bytes;
    }
    void caret(std::uint32_t at) const { text->move(request::select({{.anchor = at, .head = at}})); }
  };

  std::string numbered(int count) {
    std::string out;
    for (int i = 0; i < count; ++i) {
      out += std::format("line{}\n", i);
    }
    return out;
  }

  std::vector<std::string> linesOf(const std::string& text) {
    std::vector<std::string> out{""};
    for (const char c : text) {
      if (c == '\n') {
        out.emplace_back();
      } else {
        out.back() += c;
      }
    }
    return out;
  }

  const std::vector<std::string>& numbers() {
    static const auto kLines = linesOf(numbered(60));
    return kLines;
  }

  void followsLines() {
    Held held(numbered(50));
    held.put({{.id = 1, .first = 3, .last = 3}, {.id = 2, .first = 20, .last = 24}});
    TEST_CHECK(held.moves == 1 && held.lineOf(1) == 3 && held.lineOf(2) == 20);
    held.caret(0);
    held.text->edit(request::type("\n"));
    held.settle();
    TEST_CHECK(held.lineOf(1) == 4 && held.lineOf(2) == 21 && held.anchors->anchors()[1].last == 25);
    // An edit between the two moves only the later one, and one in its lines says so.
    const auto between = static_cast<std::uint32_t>(held.content().find("line10"));
    held.caret(between);
    held.text->edit(request::insert("a\nb\n"));
    held.settle();
    TEST_CHECK(held.lineOf(1) == 4 && held.lineOf(2) == 23 && !held.anchors->anchors()[1].changed);
    held.caret(static_cast<std::uint32_t>(held.content().find("line22")));
    held.text->edit(request::insert("a\n"));
    held.settle();
    TEST_CHECK(held.lineOf(2) == 23 && held.anchors->anchors()[1].changed && !held.anchors->anchors()[0].changed);
    held.text->edit(request::undo());
    held.text->edit(request::undo());
    held.settle();
    TEST_CHECK(held.lineOf(2) == 21);
  }

  // Typing within a line asks the engine nothing.
  void asksOnlyWhenLinesMove() {
    Held held(numbered(50));
    held.put({{.id = 1, .first = 30, .last = 30}});
    const auto moves = held.moves;
    const auto before = held.text->lineMoves();
    held.caret(2);
    for (int i = 0; i < 20; ++i) {
      held.text->edit(request::type("x"));
      Rig::until([&] { return held.text->settled(); });
      TEST_CHECK(held.anchors->settled());
    }
    held.text->edit(request::erase(incant::Direction::Backward, incant::EraseUnit::Character));
    Rig::until([&] { return held.text->settled(); });
    TEST_CHECK(held.text->lineMoves() == before && held.moves == moves);
    // An edit without a line break moves lines when it takes some away, and one that keeps their number may as well.
    held.text->move(request::select({{.anchor = 0, .head = held.text->rows().rows[2].position}}));
    held.text->edit(request::type("x"));
    held.settle();
    TEST_CHECK(held.lineOf(1) == 28);
    held.caret(static_cast<std::uint32_t>(held.content().find("line30")));
    held.text->edit(request::lines(incant::LineAction::MoveDown));
    held.settle();
    TEST_CHECK(held.lineOf(1) == 29);
    // Without them nothing is left in the engine.
    held.anchors.reset();
    held.text->edit(request::type("x"));
    held.caret(static_cast<std::uint32_t>(held.content().find("line30")));
    held.text->look(25, 10);
    held.content();
    TEST_CHECK(held.text->rows().firstLine == 25 && held.text->rows().marks.empty());
  }

  // Many edits of every kind, some while others are on their way, with several carets, against the text itself.
  void agreesWithTheText() {
    const std::vector<std::uint32_t> ids{10, 25, 26, 40};
    for (unsigned round = 0; round < 100; ++round) {
      std::mt19937 random(round);
      Held held(numbered(60));
      Anchors wanted;
      for (const auto id : ids) {
        wanted.push_back({.id = id, .first = id, .last = id});
      }
      held.put(wanted);
      bool duplicated = false;
      for (int step = 0; step < 25; ++step) {
        const auto size = held.content().size();
        std::vector<incant::Selection> carets;
        for (std::uint32_t i = 0; i <= random() % 3; ++i) {
          const auto at = static_cast<std::uint32_t>(random() % size);
          carets.push_back({.anchor = at, .head = at});
        }
        std::ranges::sort(carets, {}, &incant::Selection::anchor);
        const auto last = std::ranges::unique(carets);
        carets.erase(last.begin(), last.end());
        held.text->move(request::select(carets));
        switch (random() % 5) {
        case 0:
          held.text->edit(request::insert("\n\n"));
          break;
        case 1:
          held.text->edit(request::undo());
          break;
        case 2:
          held.text->edit(request::lines(incant::LineAction::MoveDown));
          break;
        case 3:
          held.text->edit(request::lines(incant::LineAction::Duplicate));
          duplicated = true;
          break;
        default:
          held.text->edit(request::insert("z"));
        }
        if (random() % 2 == 0) {
          continue; // the next edit comes while the lines are looked for
        }
        held.settle();
        auto lines = linesOf(held.content());
        for (auto& line : lines) {
          std::erase(line, 'z');
        }
        for (const auto id : ids) {
          const auto name = std::format("line{}", id);
          const auto& shown = lines.at(held.lineOf(id));
          // It may have been split, also while a copy of it was not.
          const bool split = std::ranges::find(lines, name) == lines.end()
              || (duplicated && std::ranges::find(numbers(), shown) == numbers().end());
          if (shown != name && !split) {
            std::println(
                "round {}, step {}: {} is said to be on line {}: {}", round, step, name, held.lineOf(id), shown
            );
          }
          TEST_CHECK(shown == name || split);
        }
      }
    }
  }

  // An edit sent while the marks are still being put moves what is meant to be anchored as well.
  void survivesAnEditMeanwhile() {
    Held held(numbered(50));
    held.caret(0);
    Rig::until([&] { return held.text->settled(); });
    held.anchors->change([](Anchors& all) { all.push_back({.id = 1, .first = 30, .last = 30}); });
    held.text->edit(request::type("\n"));
    held.settle();
    TEST_CHECK(held.lineOf(1) == 31);
    held.caret(0);
    held.text->edit(request::type("\n"));
    held.settle();
    TEST_CHECK(held.lineOf(1) == 32);
    // More than one read holds.
    Anchors many;
    std::string text = numbered(3000);
    Held large(text);
    for (std::uint32_t i = 0; i < 1500; ++i) {
      many.push_back({.id = i, .first = i * 2, .last = (i * 2) + 1});
    }
    large.put(many);
    large.caret(0);
    large.text->edit(request::type("\n"));
    large.settle();
    TEST_CHECK(large.lineOf(0) == 1 && large.lineOf(1499) == 2999 && large.anchors->anchors()[700].last == 1402);
  }

  // A line break that turns into another character moves lines and no bytes.
  void tellsLinesFromBytes() {
    Held held(numbered(50));
    held.put(
        {{.id = 2, .first = 2, .last = 2},
         {.id = 5, .first = 5, .last = 5},
         {.id = 20, .first = 20, .last = 20},
         {.id = 40, .first = 40, .last = 40}}
    );
    const auto at = static_cast<std::uint32_t>(held.content().find("line9")) - 1;
    held.text->move(request::select({{.anchor = at, .head = at + 1}}));
    held.text->edit(request::type("x"));
    held.settle();
    TEST_CHECK(held.lineOf(2) == 2 && held.lineOf(5) == 5 && held.lineOf(20) == 19 && held.lineOf(40) == 39);
  }

  // Lines between two places that took a break and gave one away have other numbers, those around them do not.
  void tellsWhatMovedBetween() {
    for (const bool atOnce : {false, true}) {
      Held held(numbered(50));
      Anchors wanted;
      for (std::uint32_t line = 0; line < 50; line += 5) {
        wanted.push_back({.id = line, .first = line, .last = line});
      }
      held.put(wanted);
      auto text = held.content();
      const auto joined = static_cast<std::uint32_t>(text.find("line32")) - 1;
      const auto split = static_cast<std::uint32_t>(text.find("line12")) + 2;
      if (atOnce) {
        text[split] = '\n';
        text[joined] = ' ';
        held.text->reload(text);
      } else {
        // The second one comes before the lines are looked for.
        held.text->move(request::select({{.anchor = split, .head = split + 1}}));
        held.text->edit(request::insert("\n"));
        held.text->move(request::select({{.anchor = joined, .head = joined + 1}}));
        held.text->edit(request::insert(" "));
      }
      held.settle();
      for (std::uint32_t line = 0; line < 50; line += 5) {
        TEST_CHECK(held.lineOf(line) == line + (line > 12 && line < 32 ? 1 : 0));
      }
    }
  }

  // One edit at two carets can do that as well.
  void tellsWhatMovedBetweenCarets() {
    std::string text = numbered(30);
    text.insert(text.find("line20"), "\n"); // an empty line
    Held held(text);
    Anchors wanted;
    for (const std::uint32_t line : {0U, 5U, 15U, 18U, 25U, 29U}) {
      wanted.push_back({.id = line, .first = line, .last = line});
    }
    held.put(wanted);
    const auto split = static_cast<std::uint32_t>(text.find("line10")) + 1;
    const auto joined = static_cast<std::uint32_t>(text.find("\n\n"));
    held.text->move(request::select({{.anchor = split, .head = split + 2}, {.anchor = joined, .head = joined + 2}}));
    held.text->edit(request::insert("\nx"));
    held.settle();
    for (const auto& anchor : wanted) {
      TEST_CHECK(held.lineOf(anchor.id) == anchor.id + (anchor.id > 10 && anchor.id < 20 ? 1 : 0));
    }
    // So do its undo, also after an edit at one caret and its undo, and what is done again.
    held.caret(static_cast<std::uint32_t>(held.content().size()));
    held.text->edit(request::insert("\n"));
    held.settle();
    held.text->edit(request::undo());
    held.settle();
    for (const std::uint32_t moved : {0U, 1U, 0U}) {
      held.text->edit(moved == 0 ? request::undo() : request::redo());
      held.settle();
      for (const auto& anchor : wanted) {
        TEST_CHECK(held.lineOf(anchor.id) == anchor.id + (anchor.id > 10 && anchor.id < 20 ? moved : 0));
      }
    }
  }

  // An edit below what is put there leaves it, and it is not settled before it is there.
  void waitsForThoseMeanwhile() {
    Held held(numbered(50));
    held.caret(static_cast<std::uint32_t>(held.content().find("line40")));
    Rig::until([&] { return held.text->settled(); });
    std::size_t early = 0;
    held.text->onRows = [&](auto) {
      early += held.anchors->settled() ? 1 : 0;
      held.anchors->heard();
    };
    held.anchors->change([](Anchors& all) { all.push_back({.id = 1, .first = 30, .last = 30}); });
    held.text->edit(request::type("\n"));
    held.settle();
    TEST_CHECK(held.lineOf(1) == 30 && early == 0);
    // What is said of one stays when others come.
    held.caret(static_cast<std::uint32_t>(held.content().find("line30")) + 2);
    held.text->edit(request::insert("x"));
    held.text->edit(request::insert("\n"));
    held.settle();
    TEST_CHECK(held.anchors->anchors()[0].changed);
    held.put({held.anchors->anchors()[0], {.id = 2, .first = 45, .last = 45}});
    held.caret(0);
    held.text->edit(request::type("\n"));
    held.settle();
    TEST_CHECK(held.lineOf(2) == 46 && held.anchors->anchors()[0].changed && !held.anchors->anchors()[1].changed);
  }

  // One that is joined to the lines around it hears of every change that lets another line into it or out of it.
  void hearsOfJoinedLines() {
    struct Edit {
      std::string_view at;
      std::uint32_t past = 0;
      bool erases = false;
      std::string_view text;
      bool changes = false;
    };
    constexpr std::array kEdits{
        Edit{.at = "line3\n", .past = 5, .erases = true, .text = {}, .changes = true},
        Edit{.at = "line7\n", .past = 5, .erases = true, .text = {}, .changes = true},
        Edit{.at = "line4\n", .past = 0, .erases = false, .text = "x", .changes = true},
        Edit{.at = "line7\n", .past = 5, .erases = false, .text = "x", .changes = true},
        Edit{.at = "line5\n", .past = 5, .erases = false, .text = "\n", .changes = true},
        Edit{.at = "line3\n", .past = 5, .erases = false, .text = "x", .changes = false},
        Edit{.at = "line8\n", .past = 0, .erases = false, .text = "x", .changes = false},
        Edit{.at = "line8\n", .past = 0, .erases = false, .text = "\n", .changes = false},
        Edit{.at = "line3\n", .past = 0, .erases = true, .text = {}, .changes = false},
    };
    const Anchors wanted{{.id = 1, .first = 4, .last = 7, .joined = true}};
    for (const auto& edit : kEdits) {
      Held held(numbered(20), incant::LineAnchors::Follow::Text);
      held.put(wanted);
      held.caret(static_cast<std::uint32_t>(held.content().find(edit.at)) + edit.past);
      held.text->edit(
          edit.erases ? request::erase(incant::Direction::Forward, incant::EraseUnit::Character)
                      : request::insert(edit.text)
      );
      held.settle();
      TEST_CHECK(held.anchors->anchors()[0].changed == edit.changes);
      const auto text = held.content();
      const auto& place = held.anchors->places()[0];
      if (!edit.changes) {
        TEST_CHECK(
            held.lineOf(1) == 4 && text.substr(place.start, place.end - place.start) == "\nline4\nline5\nline6\nline7\n"
        );
      }
    }
    // The end of a line that is too long to be given whole is not known, so any edit may have changed it.
    Held lengthy("one\n" + std::string(100'000, 'x'), incant::LineAnchors::Follow::Text);
    lengthy.put({{.id = 1, .first = 1, .last = 1, .joined = true}});
    lengthy.caret(100'000);
    lengthy.text->edit(request::insert("y"));
    lengthy.settle();
    TEST_CHECK(lengthy.anchors->anchors()[0].changed);
    // None is before the first line, and after the last one there may be no break.
    Held held("one\ntwo\nend", incant::LineAnchors::Follow::Text);
    held.put({{.id = 1, .first = 0, .last = 1, .joined = true}, {.id = 2, .first = 1, .last = 2, .joined = true}});
    TEST_CHECK(held.anchors->anchors().size() == 1 && held.anchors->places()[0].toEnd);
    held.caret(11);
    held.text->edit(request::insert("\nx"));
    held.settle();
    TEST_CHECK(!held.anchors->anchors()[0].changed);
    held.caret(11);
    held.text->edit(request::insert("y"));
    held.settle();
    TEST_CHECK(held.anchors->anchors()[0].changed);
  }

  // With an edit that comes while another one is put there, those that were there stay on their text. Nobody saw what
  // the edit did to the new one.
  void keepsThoseItHasMeanwhile() {
    for (const auto follow : {incant::LineAnchors::Follow::Lines, incant::LineAnchors::Follow::Text}) {
      Held held(numbered(50), follow);
      held.put({{.id = 1, .first = 5, .last = 5}, {.id = 2, .first = 20, .last = 20}});
      held.text->move(
          request::select(
              {{.anchor = static_cast<std::uint32_t>(held.content().find("line10")),
                .head = static_cast<std::uint32_t>(held.content().find("line12"))}}
          )
      );
      Rig::until([&] { return held.text->settled(); });
      held.anchors->change([](Anchors& all) { all.push_back({.id = 3, .first = 30, .last = 30}); });
      held.text->edit(request::insert({}));
      held.settle();
      const bool lines = follow == incant::LineAnchors::Follow::Lines;
      TEST_CHECK(held.anchors->anchors().size() == (lines ? 3 : 2));
      TEST_CHECK(held.lineOf(1) == 5 && held.lineOf(2) == 18 && (!lines || held.lineOf(3) == 28));
      // An edit that is refused is an answer as well.
      held.anchors->change([](Anchors& all) { all.push_back({.id = 4, .first = 40, .last = 40}); });
      held.settle();
      held.text->edit(request::replace("(", {.pattern = true}, {}, false));
      held.anchors->change([](Anchors& all) { all.push_back({.id = 5, .first = 41, .last = 41}); });
      held.settle();
      TEST_CHECK(held.lineOf(4) == 40 && held.lineOf(5) == 41);
    }
  }

  // Where lines begin and end, a line too long to be given whole included.
  void findsStretches() {
    const std::string text = "ab\n" + std::string(100'000, 'x') + "\nend";
    const Held held(text);
    using Stretches = std::optional<std::vector<incant::Stretch>>;
    const auto of = [&](std::vector<request::LineRange> lines) {
      std::optional<Stretches> out;
      incant::askStretches(*held.text, std::move(lines), [&](auto found) { out = std::move(found); });
      Rig::until([&] { return out.has_value(); });
      return *out;
    };
    const auto size = static_cast<std::uint32_t>(text.size());
    TEST_CHECK(
        (of({{.firstLine = 0, .lineCount = 1}, {.firstLine = 1, .lineCount = 1}, {.firstLine = 0, .lineCount = 3}})
         == std::vector<incant::Stretch>{
             {.start = 0, .end = 2}, {.start = 3, .end = size - 4}, {.start = 0, .end = size}
         })
    );
    TEST_CHECK(
        (of({{.firstLine = 2, .lineCount = 0}, {.firstLine = 3, .lineCount = 0}})
         == std::vector<incant::Stretch>{{.start = size - 3, .end = size - 3}, {.start = size, .end = size}})
    );
    TEST_CHECK(of({}) == std::vector<incant::Stretch>());
    TEST_CHECK(!of({{.firstLine = 3, .lineCount = 1}}) && !of({{.firstLine = 4, .lineCount = 0}}));
  }

  void leavesAStoppedEngine() {
    Held held(numbered(50));
    held.put({{.id = 1, .first = 30, .last = 30}});
    ::kill(incant::Engine::shared(program().value()).value()->pid(), SIGKILL);
    Rig::until([&] { return held.text->stopped(); });
    held.anchors->change([](Anchors& all) { all.clear(); });
    held.anchors.reset();
  }
} // namespace

int main() {
  if (!program()) {
    return 77;
  }
  followsLines();
  asksOnlyWhenLinesMove();
  agreesWithTheText();
  survivesAnEditMeanwhile();
  tellsLinesFromBytes();
  tellsWhatMovedBetween();
  tellsWhatMovedBetweenCarets();
  waitsForThoseMeanwhile();
  hearsOfJoinedLines();
  keepsThoseItHasMeanwhile();
  findsStretches();
  leavesAStoppedEngine();
  return 0;
}
