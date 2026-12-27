#include "engine_editor_rig.h"
#include "incant/line_anchors.h"
#include "incant/line_places.h"

#include <array>
#include <cstdlib>
#include <glib.h>
#include <map>
#include <random>
#include <source_location>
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
    TEST_CHECK(held.text->rows().firstRow == 25 && held.text->rows().marks.empty());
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
  // Lines that take more than one answer, with one that is cut off as the last of the first answer.
  void findsStretchesInParts() {
    constexpr std::uint32_t kLast = incant::kReadLimit - 2;
    const std::string text = numbered(kLast) + std::string(30'000, 'x') + "\n" + numbered(900);
    const Held held(text);
    std::vector<request::LineRange> lines;
    std::vector<incant::Stretch> wanted;
    std::uint32_t start = 0;
    const auto all = linesOf(text);
    for (std::uint32_t i = 0; i < all.size(); ++i) {
      const auto end = start + static_cast<std::uint32_t>(all[i].size());
      // One after the other, and further on some apart from each other.
      if (i < kLast + 100 || i % 40 == 0) {
        lines.push_back({.firstLine = i, .lineCount = 1});
        wanted.push_back({.start = start, .end = end});
      }
      start = end + 1;
    }
    std::optional<std::vector<incant::Stretch>> out;
    incant::askStretches(*held.text, std::move(lines), [&](auto found) { out = std::move(found); });
    Rig::until([&] { return out.has_value(); });
    TEST_CHECK(*out == wanted);
  }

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
  // What an edit at the selections touched is looked at alone, and everything else follows; a line goes with its anchor
  // whatever is edited. Against the marks in the engine and the text itself, after every step.
  struct Checked {
    std::size_t kept = 0;  // anchors that were looked at while their text was as at first
    std::size_t quick = 0; // steps without a look at all of them
  };
  Checked looksAloneRightly(unsigned seed, int lines, int apart, incant::LineAnchors::Follow follow) {
    std::mt19937 random(seed);
    const auto below = [&](std::size_t count) { return static_cast<std::uint32_t>(random() % count); };
    std::string source;
    for (int i = 0; i < lines; ++i) {
      source += below(5) == 0 ? "" : std::format("{}line {} {{", std::string(below(4), ' '), i);
      source += i + 1 < lines ? "\n" : "";
    }
    Held held(source, follow);
    held.text->look(static_cast<std::uint32_t>(lines / 3), 60);
    std::map<std::uint32_t, std::string> texts; // of the anchors, when their marks were put there last
    std::uint32_t lastId = 0;
    Checked out;
    const auto put = [&] {
      const auto count = held.text->rows().lineCount;
      held.anchors->change([&](Anchors& all) {
        std::erase_if(all, [&](const auto& anchor) { return anchor.changed || below(6) == 0; });
        for (auto line = below(static_cast<std::size_t>(apart)); line + 1 < count;
             line += 1 + below(static_cast<std::size_t>(apart) * 2)) {
          if (all.size() > 400 || below(3) == 0) {
            continue;
          }
          const auto last = std::min(count - 1, line + 1 + below(below(8) == 0 ? 300 : 4));
          all.push_back({.id = ++lastId, .first = line, .last = line});
          all.push_back({.id = ++lastId, .first = line + 1, .last = below(9) == 0 ? count - 1 : last, .joined = true});
        }
      });
      held.settle();
      const auto text = held.content();
      for (std::size_t i = 0; i < held.anchors->anchors().size(); ++i) {
        const auto& place = held.anchors->places()[i];
        texts[held.anchors->anchors()[i].id] = text.substr(place.start, place.end - place.start);
      }
    };
    // Puts a line break for a blank, or the other way round, which leaves all bytes where they are.
    const auto breaksOrJoins = [&](std::uint32_t from) {
      held.settle();
      const auto text = held.content();
      if (const auto found = text.find_first_of("\n ", from); found != std::string::npos) {
        const auto at = static_cast<std::uint32_t>(found);
        held.text->move(request::select({{.anchor = at, .head = at + 1}}));
        held.text->edit(request::insert(text[found] == ' ' ? "\n" : " "));
      }
    };
    put();
    for (int step = 0; step < 40; ++step) {
      if (step % 5 == 4) {
        put();
      }
      const auto looks = held.anchors->wholeLooks();
      const auto edits = 1 + (below(3) == 0 ? below(4) : 0);
      std::string did;
      for (std::uint32_t edit = 0; edit < edits; ++edit) {
        const auto size = source.size();
        std::vector<incant::Selection> wanted;
        // One place, or a few near each other or anywhere.
        const auto near = below(size + 1);
        for (std::uint32_t i = 0; i <= (below(3) == 0 ? below(3) : 0); ++i) {
          const auto from = below(4) == 0 ? below(size + 1) : near + below(80);
          wanted.push_back({.anchor = from, .head = below(4) == 0 ? from + below(60) : from});
        }
        if (below(4) != 0) {
          held.text->move(request::select(wanted));
        }
        const auto direction = below(2) == 0 ? incant::Direction::Backward : incant::Direction::Forward;
        const auto kind = below(20);
        did += std::format("{} ", kind);
        switch (kind) {
        case 0:
        case 1:
          held.text->edit(request::type("\n"));
          break;
        case 2:
          held.text->edit(request::type("x"));
          break;
        case 3:
          held.text->edit(request::type("("));
          break;
        case 4:
          held.text->edit(request::insert("a\nb\n\nc"));
          break;
        case 5:
        case 6:
          held.text->edit(request::erase(direction, incant::EraseUnit::Character));
          break;
        case 7:
          held.text->edit(request::erase(direction, incant::EraseUnit::Word));
          break;
        case 8:
          held.text->edit(request::erase(direction, incant::EraseUnit::Line));
          break;
        case 9:
        case 10:
          held.text->edit(request::undo());
          break;
        case 11:
          held.text->edit(request::redo());
          break;
        case 12:
          held.text->edit(request::replace(std::format("{} {{", below(10)), {}, below(2) == 0 ? "w" : "\n\n", false));
          break;
        case 13:
          held.text->edit(request::lines(below(2) == 0 ? incant::LineAction::MoveDown : incant::LineAction::Delete));
          break;
        case 14:
          held.text->edit(request::insert(""));
          break;
        case 15: // one or a few lines go past others
          for (auto times = 1 + below(6); times > 0; --times) {
            held.text->edit(request::lines(incant::LineAction::MoveDown));
          }
          break;
        case 16:
          breaksOrJoins(near);
          break;
        case 17:
        case 18: { // two blocks of lines change places, and there are edits in them
          held.settle();
          auto lines = linesOf(held.content());
          const auto size = 1 + below(8);
          std::size_t one = 0;
          if (lines.size() > (2 * size) + 1) {
            one = below(lines.size() - (2 * size));
            const auto other = one + size + below(std::min<std::size_t>(lines.size() - one - (2 * size), 40));
            std::swap_ranges(lines.begin() + one, lines.begin() + one + size, lines.begin() + other);
          }
          source.clear();
          std::uint32_t start = 0;
          for (std::size_t i = 0; i < lines.size(); ++i) {
            source += (i == 0 ? "" : "\n") + lines[i];
            start = i < one ? static_cast<std::uint32_t>(source.size()) : start;
          }
          held.text->saved(held.text->revision());
          Rig::until([&] { return !held.text->modified(); });
          held.text->reload(source);
          held.settle();
          held.caret(start + below(80));
          held.text->edit(request::insert("y"));
          breaksOrJoins(start + below(160));
          break;
        }
        default:
          held.settle();
          source = held.content();
          if (const auto at = source.find('\n', below(source.size() + 1)); at != std::string::npos) {
            source.erase(at, 1);
            source.insert(below(source.size() + 1), below(2) == 0 ? "\n" : "\n\nmore");
          }
          held.text->content([](const auto&) {});
          held.text->saved(held.text->revision());
          Rig::until([&] { return !held.text->modified(); });
          held.text->reload(source);
        }
      }
      held.settle();
      source = held.content();
      out.quick += held.anchors->wholeLooks() == looks ? 1 : 0;
      std::vector<std::uint32_t> starts{0};
      for (std::size_t at = 0; (at = source.find('\n', at)) != std::string::npos;) {
        starts.push_back(static_cast<std::uint32_t>(++at));
      }
      std::optional<incant::Reply> reply;
      held.text->ask(request::marks(4), [&](incant::Reply given) { reply = std::move(given); });
      Rig::until([&] { return reply.has_value(); });
      auto marks = std::get<incant::Marks>(*reply).marks;
      const auto place = [](const auto& one) { return std::pair{one.start, one.end}; };
      std::ranges::sort(marks, {}, place);
      const auto& anchors = held.anchors->anchors();
      if (follow == incant::LineAnchors::Follow::Lines) { // it knows no bytes after an edit within a line
        std::vector<std::uint32_t> wanted;
        wanted.reserve(marks.size());
        for (const auto& mark : marks) {
          wanted.push_back(
              static_cast<std::uint32_t>(std::ranges::upper_bound(starts, mark.start) - starts.begin()) - 1
          );
        }
        std::vector<std::uint32_t> found;
        found.reserve(anchors.size());
        for (const auto& anchor : anchors) {
          found.push_back(anchor.first - (anchor.joined ? 1 : 0));
        }
        std::ranges::sort(wanted);
        std::ranges::sort(found);
        if (wanted != found) {
          std::println("seed {}, step {}, edits {}: anchors are on other lines than their marks", seed, step, did);
          TEST_CHECK(false);
        }
        continue;
      }
      for (std::size_t i = 0; i < anchors.size(); ++i) {
        const auto& anchor = anchors[i];
        const auto& at = held.anchors->places()[i];
        const auto same = std::ranges::equal_range(marks, std::pair{at.start, at.end}, {}, place);
        const auto line = static_cast<std::uint32_t>(std::ranges::upper_bound(starts, at.start) - starts.begin()) - 1;
        const auto end = at.toEnd ? source.find('\n', at.end) : std::string::npos;
        const bool right = line + (anchor.joined ? 1 : 0) == anchor.first
            && std::ranges::any_of(same, [&](const auto& mark) { return anchor.changed || !mark.changed; })
            && (anchor.changed
                || (source.substr(at.start, at.end - at.start) == texts.at(anchor.id)
                    && (!at.toEnd || at.end == std::min(end, source.size()))));
        if (!right) {
          std::println(
              "seed {}, step {}, edits {}: anchor {} is on line {} at {} to {}, changed {}, and its text begins in {}",
              seed, step, did, anchor.id, anchor.first, at.start, at.end, anchor.changed, line
          );
          TEST_CHECK(false);
        }
        out.kept += anchor.changed ? 0 : 1;
      }
      if (below(4) != 0) { // as folds do
        held.anchors->change([](Anchors& all) {
          std::erase_if(all, [](const auto& anchor) { return anchor.changed; });
        });
      }
    }
    return out;
  }
  void looksAloneRightly() {
    const char* const more = std::getenv("LUCIOLE_TEST_SEEDS");
    const unsigned seeds = more != nullptr ? static_cast<unsigned>(std::stoul(more)) : 10;
    Checked all;
    for (unsigned seed = 0; seed < seeds; ++seed) {
      // Lines that are near each other for the engine, and some that are not.
      const auto [lines, apart] = seed % 5 == 4 ? std::pair{9000, 300} : std::pair{300, 3};
      const auto one = looksAloneRightly(seed, lines, apart, incant::LineAnchors::Follow::Text);
      (void)looksAloneRightly(seed, lines, apart, incant::LineAnchors::Follow::Lines);
      all.kept += one.kept;
      all.quick += one.quick;
    }
    std::println("{} anchors with their text, {} edits looked at alone", all.kept, all.quick);
    TEST_CHECK(all.kept > std::size_t{seeds} * 500 && all.quick > std::size_t{seeds} * 8);
  }

  // Which edits need no look at all of them.
  void looksWhereTheEditWas() {
    Held held(numbered(200), incant::LineAnchors::Follow::Text);
    Anchors wanted;
    for (std::uint32_t i = 0; i < 40; ++i) {
      wanted.push_back({.id = i, .first = 2 + (i * 4), .last = 3 + (i * 4), .joined = true});
    }
    held.put(wanted);
    const auto text = held.content();
    const auto at = [&](std::string_view line) { return static_cast<std::uint32_t>(text.find(line)); };
    held.caret(at("line101\n"));
    std::string hundred;
    for (int i = 0; i < 100; ++i) {
      hundred += "pasted\n";
    }
    held.text->edit(request::insert("x"));
    held.settle();
    held.text->edit(request::type("\n"));
    held.text->edit(request::type("\n")); // two on their way
    held.settle();
    held.text->edit(request::insert(hundred));
    held.settle();
    held.text->edit(request::erase(incant::Direction::Backward, incant::EraseUnit::Line));
    held.settle();
    // Two carets in lines that are in view.
    held.text->move(request::select({{.anchor = 1, .head = 1}, {.anchor = 14, .head = 14}}));
    held.text->edit(request::type("\n"));
    held.settle();
    TEST_CHECK(held.anchors->wholeLooks() == 0 && held.lineOf(39) > 158 + 100);
    held.text->edit(request::undo());
    held.settle();
    TEST_CHECK(held.anchors->wholeLooks() == 1);
  }

  // When it did not hear of two, the last one is not all there was.
  void looksEverywhereWhenItMissedOne() {
    Held held(numbered(200), incant::LineAnchors::Follow::Text);
    held.put({{.id = 0, .first = 10, .last = 10}, {.id = 1, .first = 100, .last = 100}});
    const auto heard = std::exchange(held.text->onRows, nullptr);
    for (const std::string_view line : {"line50\n", "line0\n"}) {
      held.caret(static_cast<std::uint32_t>(held.content().find(line)));
      held.text->edit(request::insert("a\n"));
    }
    Rig::until([&] { return held.text->settled(); });
    held.text->onRows = heard;
    held.caret(0);
    held.settle();
    TEST_CHECK(held.lineOf(0) == 11 && held.lineOf(1) == 102);
  }

  // Two edits one after the other, in either order of their places.
  void addsWhatWasTouched() {
    using Touched = incant::TouchedLines;
    const auto both = [](Touched one, const Touched& next) {
      one.add(next);
      return std::array<std::int64_t, 3>{one.first, one.last, one.moved};
    };
    // Lines 10 to 12 became 10 to 14, and then 3 to 4 became 3.
    TEST_CHECK(
        (both({.first = 10, .last = 14, .moved = 2}, {.first = 3, .last = 3, .moved = -1})
         == std::array<std::int64_t, 3>{3, 13, 1})
    );
    TEST_CHECK(
        (both({.first = 3, .last = 3, .moved = -1}, {.first = 10, .last = 14, .moved = 2})
         == std::array<std::int64_t, 3>{3, 14, 1})
    );
  }

  // What a change of the anchors leaves as it was is not asked for again, and nothing else is taken for it.
  void knowsWhatStays() {
    const auto marksThere = [](const Held& held) {
      std::optional<std::size_t> count;
      held.text->ask(request::marks(4), [&](incant::Reply reply) {
        count = std::get<incant::Marks>(reply).marks.size();
      });
      Rig::until([&] { return count.has_value(); });
      return *count;
    };
    Held held(numbered(60), incant::LineAnchors::Follow::Text);
    Anchors wanted;
    for (std::uint32_t i = 0; i < 20; ++i) {
      wanted.push_back({.id = i, .first = 2 + (i * 2), .last = 2 + (i * 2)});
    }
    held.put(wanted);
    const auto startsRight = [&] {
      const auto text = held.content();
      const auto lines = linesOf(text);
      for (std::size_t i = 0; i < held.anchors->anchors().size(); ++i) {
        const auto& place = held.anchors->places()[i];
        TEST_CHECK(text.substr(place.start, place.end - place.start) == lines[held.anchors->anchors()[i].first]);
      }
    };
    held.anchors->change([](Anchors& all) { all.erase(all.begin()); });
    held.settle();
    TEST_CHECK(marksThere(held) == 20); // the one more does no harm
    startsRight();
    // One goes to another line, alone and with a new one.
    held.anchors->change([](Anchors& all) { all[3].first = all[3].last = 50; });
    held.settle();
    startsRight();
    held.anchors->change([](Anchors& all) {
      all[4].first = all[4].last = 51;
      all.push_back({.id = 90, .first = 3, .last = 3});
    });
    held.settle();
    startsRight();
    held.anchors->change([](Anchors& all) { all.resize(5); });
    held.settle();
    TEST_CHECK(marksThere(held) == 5);
    startsRight();

    // Letters move no line, so without Follow::Text nothing is known of what they moved.
    Held lines(numbered(60));
    lines.put({{.id = 1, .first = 20, .last = 20}});
    lines.caret(15);
    lines.text->edit(request::insert("many letters in a line"));
    lines.settle();
    lines.anchors->change([](Anchors& all) { all.push_back({.id = 2, .first = 40, .last = 40}); });
    lines.settle();
    lines.text->edit(request::insert("\n"));
    lines.settle();
    TEST_CHECK(lines.lineOf(1) == 21 && lines.lineOf(2) == 41);
  }

  // Anchors keep the order they were added in, and their lines may come in another one.
  void followsThoseInAnotherOrder() {
    using Follow = incant::LineAnchors::Follow;
    const auto startsRight = [](const Held& held, std::string_view after, std::source_location at) {
      const auto lines = linesOf(held.content());
      for (const auto& anchor : held.anchors->anchors()) {
        const auto name = std::format("name{}", anchor.id);
        if (!lines[anchor.first].contains(name)) {
          std::println("{}, line {}: {} is on line {}: {}", after, at.line(), name, anchor.first, lines[anchor.first]);
          TEST_CHECK(false);
        }
      }
    };
    const auto check = [&](const Held& held, std::string_view after,
                           std::source_location at = std::source_location::current()) { startsRight(held, after, at); };
    // The lines of the names change places, and then an edit between them moves lines without moving bytes.
    const auto named = [](const std::vector<int>& names) {
      std::string out = "first\n";
      for (const int name : names) {
        out += std::format("name{}\n  a\n  b\n", name);
      }
      return out + "last\n";
    };
    const auto anchorsOf = [] {
      Anchors out;
      for (std::uint32_t i = 0; i < 5; ++i) {
        out.push_back({.id = i, .first = 1 + (i * 3), .last = 1 + (i * 3)});
      }
      return out;
    };
    const auto put = [](Held& held, std::string_view before, std::uint32_t erased, std::string_view text) {
      const auto found = held.content().find(before);
      TEST_CHECK(found != std::string::npos);
      const auto at = static_cast<std::uint32_t>(found);
      held.text->move(request::select({{.anchor = at, .head = at + erased}}));
      held.text->edit(request::insert(text));
    };
    for (const auto follow : {Follow::Lines, Follow::Text}) {
      for (const bool splits : {false, true}) {
        Held held(named({0, 1, 2, 3, 4}), follow);
        held.put(anchorsOf());
        held.text->reload(named({0, 4, 1, 2, 3}));
        held.settle();
        check(held, "a reload");
        put(held, splits ? " b\nname1" : "\n  b\nname1", 1, splits ? "\n" : " ");
        held.settle();
        check(held, "an edit after a reload");
        held.text->edit(request::undo());
        held.settle();
        check(held, "its undo");
      }
    }
    Held held(named({0, 1, 2, 3, 4}));
    held.put(anchorsOf());
    held.caret(static_cast<std::uint32_t>(held.content().find("name0")));
    for (int i = 0; i < 5; ++i) {
      held.text->edit(request::lines(incant::LineAction::MoveDown));
    }
    held.settle();
    check(held, "moved lines");
    put(held, "\n  a\n  b\nname0", 1, " ");
    held.settle();
    check(held, "an edit after moved lines");
  }

  // A letter before it and text put in its place, which has a byte less, leave the start of a line at the same byte.
  void followsOneInReplacedText() {
    const auto text = numbered(30);
    Held held(text);
    held.put(
        {{.id = 1, .first = 2, .last = 2}, {.id = 2, .first = 10, .last = 10}, {.id = 3, .first = 20, .last = 20}}
    );
    held.caret(static_cast<std::uint32_t>(text.find("line5")));
    held.text->edit(request::insert("x"));
    held.settle();
    const auto at = static_cast<std::uint32_t>(held.content().find("\nline10\n"));
    held.text->move(request::select({{.anchor = at, .head = at + 7}}));
    held.text->edit(request::insert("abcde\n"));
    held.settle();
    const auto start = held.anchors->places()[1].start;
    const auto now = held.content();
    TEST_CHECK(held.lineOf(1) == 2 && held.lineOf(3) == 20);
    TEST_CHECK(held.lineOf(2) == static_cast<std::uint32_t>(std::ranges::count(now.substr(0, start), '\n')));
  }

  // Where the text of one that changed ends is not known from its lines.
  void followsOneThatChanged() {
    Held held(numbered(30), incant::LineAnchors::Follow::Text);
    held.put({{.id = 1, .first = 4, .last = 7, .joined = true}});
    held.caret(static_cast<std::uint32_t>(held.content().find("line5")));
    held.text->edit(request::insert("a\nb\nc\nd\ne\nf\ng\nh\ni\nj\n"));
    held.settle();
    held.caret(static_cast<std::uint32_t>(held.content().find("line7")));
    held.text->edit(request::insert("more\n"));
    held.settle();
    const auto text = held.content();
    const auto& place = held.anchors->places()[0];
    TEST_CHECK(held.lineOf(1) == 4 && held.anchors->anchors()[0].changed);
    TEST_CHECK(text.substr(place.start, place.end - place.start).ends_with("line7\n"));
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
  looksWhereTheEditWas();
  looksEverywhereWhenItMissedOne();
  addsWhatWasTouched();
  knowsWhatStays();
  followsOneThatChanged();
  followsThoseInAnotherOrder();
  followsOneInReplacedText();
  looksAloneRightly();
  findsStretches();
  findsStretchesInParts();
  leavesAStoppedEngine();
  return 0;
}
