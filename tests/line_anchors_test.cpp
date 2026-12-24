#include "engine_editor_rig.h"
#include "incant/line_anchors.h"
#include "incant/line_places.h"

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

    explicit Held(const std::string& content) {
      text = std::make_unique<incant::EditedText>(*incant::Engine::shared(program().value()));
      bool opened = false;
      text->open("a.txt", content, [&](const auto& refusal) { opened = !refusal; });
      Rig::until([&] { return opened; });
      text->look(0, 5);
      Rig::until([&] { return text->heard() > 0; });
      anchors = std::make_unique<incant::LineAnchors>(*text, 4);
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
  findsStretches();
  leavesAStoppedEngine();
  return 0;
}
