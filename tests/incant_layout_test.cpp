#include "engine_editor_rig.h"

#include <algorithm>
#include <format>
#include <glib.h>
#include <memory>
#include <print>
#include <string>

// A text broken into rows by the real engine, as the text's side knows it.
namespace incant = luciole::incant;
namespace request = luciole::incant::request;
using luciole::test::engine::program;
using luciole::test::engine::Rig;

namespace {
  constexpr auto kLeft = incant::Direction::Backward;

  request::Layout wide(std::uint32_t number, std::uint32_t width) {
    return {.number = number, .width = width, .tab = 4, .hidden = {}, .listed = {}};
  }

  struct Held {
    std::unique_ptr<incant::EditedText> text;
    std::uint32_t lost = 0;
    std::uint32_t refused = 0;

    explicit Held(const std::string& content) {
      text = std::make_unique<incant::EditedText>(*incant::Engine::shared(program().value()));
      text->onLayoutLost = [this] { ++lost; };
      text->onRefused = [this](const auto&) { ++refused; };
      bool opened = false;
      text->open("a.txt", content, [&](const auto& refusal) { opened = !refusal; });
      Rig::until([&] { return opened; });
    }
    const incant::Rows& rows() const { return text->rows(); }
    // The next answer that brings rows.
    void next() const {
      const auto heard = text->heard();
      Rig::until([&] { return text->heard() != heard; });
    }
    void layOut(const request::Layout& layout, std::uint32_t position = 0, std::uint32_t above = 0) const {
      text->layOut(layout, position, above, 60);
      next();
    }
    // Lays out until one is still counted when its first answer is here: a busy machine may bring both at once. That
    // one's number.
    std::uint32_t layOutSlowly(std::uint32_t number, std::uint32_t position) const {
      const auto most = number + 50;
      do {
        TEST_CHECK(number < most);
        ++number;
        layOut(wide(number, 20 + (number % 5)), position);
      } while (!text->laysOut());
      return number;
    }
    void caret(std::uint32_t at) const {
      text->move(request::select({{.anchor = at, .head = at}}));
      next();
    }
  };

  std::string prose(std::size_t lines) {
    std::string out;
    for (std::size_t i = 0; i < lines; ++i) {
      out += std::format("{} the quick brown fox jumps over the lazy dog and does it again\n", i % 10);
    }
    return out;
  }

  void breaksLines() {
    const Held held(prose(20));
    held.layOut(wide(3, 20), 130, 1);
    TEST_CHECK(!held.text->laysOut() && held.rows().layout == 3 && held.rows().lineCount == 21);
    const auto& first = held.rows();
    // The row above the one with the position, which is in the third line.
    TEST_CHECK(first.rows[0].line <= 2 && first.rows[1].position <= 130 && first.rows[2].position > 130);
    TEST_CHECK(first.rowCount > 60 && first.caretRow == 0);
    held.text->look(request::LookFrom::Line, 5, 0, 10);
    TEST_CHECK(held.text->looking());
    held.next();
    TEST_CHECK(!held.text->looking() && held.rows().rows[0].line == 5 && !held.rows().rows[0].goneOn);
    const auto row = held.rows().firstRow;
    held.text->look(request::LookFrom::Row, row + 1, 0, 10);
    held.next();
    TEST_CHECK(held.rows().firstRow == row + 1 && held.rows().rows[0].goneOn);
    // Every answer stays in the layout, and so do the rows after a save.
    held.text->edit(request::type("x"));
    held.next();
    TEST_CHECK(held.rows().layout == 3 && held.rows().firstRow == row + 1);
    bool given = false;
    held.text->content([&](auto) { given = true; });
    Rig::until([&] { return given; });
    held.text->saved(held.text->revision());
    held.next();
    TEST_CHECK(held.rows().layout == 3 && held.rows().firstRow == row + 1 && held.rows().rows.size() == 10);
    TEST_CHECK(!held.text->modified());
    held.text->endLayout(4, 3);
    held.next();
    TEST_CHECK(held.rows().layout == 0 && held.rows().rows.size() == 3 && held.rows().rows[0].line == 4);
    TEST_CHECK(!held.text->laysOut() && held.lost == 0);
  }

  // The lines an edit touched go by the lines of the rows, not by their numbers.
  void knowsTheLinesOfRows() {
    const Held held(prose(20));
    auto layout = wide(1, 20);
    layout.hidden = {{6, 9}};
    held.layOut(layout);
    const auto& rows = held.rows().rows;
    const auto in = std::ranges::find(rows, 4U, &incant::Row::line);
    TEST_CHECK(in != rows.end() && in->goesOn);
    const auto at = std::next(in)->position + 3;
    held.text->move(request::select({{.anchor = at, .head = at}, {.anchor = at + 2, .head = at + 2}}));
    held.next();
    held.text->edit(request::type("x"));
    held.next();
    TEST_CHECK(held.text->touched() && held.text->touched()->first == 3 && held.text->touched()->last == 5);
    // One end in lines that are hidden: which one is not known.
    const auto header = std::ranges::find(held.rows().rows, 10U, &incant::Row::line)->position - 100;
    held.text->move(request::select({{.anchor = header, .head = 5}}));
    held.next();
    held.text->edit(request::type("x"));
    held.next();
    TEST_CHECK(!held.text->touched());
  }

  // One that takes long to count: the text is edited meanwhile, and no answer of the new layout is missed.
  void comesLater() {
    const Held held(prose(150'000));
    held.text->look(0, 5);
    held.next();
    const auto at = held.rows().rows[3].position + 25;
    // Two more letters here give the line no other row, so nothing below moves whichever of the two comes first.
    held.caret(static_cast<std::uint32_t>(held.rows().rows[0].text.find("over") + 4));
    auto number = held.layOutSlowly(0, at);
    TEST_CHECK(held.rows().layout == number - 1);
    held.text->edit(request::insert("ab"));
    held.next();
    Rig::until([&] { return !held.text->laysOut(); });
    // The place follows the edit above it.
    TEST_CHECK(held.rows().layout == number && held.rows().rows[0].line == 3 && held.rows().rows[0].goneOn);
    TEST_CHECK(held.rows().rows[0].position <= at + 2 && held.rows().rows[1].position > at + 2);

    // The one before stays until a new one is there, also when an answer is owed each time that turns out a refusal.
    number = held.layOutSlowly(number, 0);
    TEST_CHECK(held.rows().layout == number - 1);
    const incant::Request wrong{.operation = 15, .fields = "\x09", .content = {}};
    while (held.text->laysOut()) {
      const auto refused = held.refused;
      held.text->move(wrong);
      Rig::until([&] { return held.refused > refused; });
    }
    TEST_CHECK(held.rows().layout == number && held.text->settled());

    // Of two, only the later one comes.
    held.text->layOut(wide(number + 1, 33), 0, 0, 5);
    held.layOut(wide(number + 2, 35));
    Rig::until([&] { return !held.text->laysOut(); });
    TEST_CHECK(held.rows().layout == number + 2 && held.lost == 0);
    held.text->edit(request::erase(kLeft, incant::EraseUnit::Character));
    held.next();
    TEST_CHECK(held.rows().layout == number + 2);
  }

  void isLost() {
    Held held(prose(5));
    held.text->layOut(wide(1, 5), 0, 0, 5); // too narrow
    Rig::until([&] { return held.lost > 0; });
    TEST_CHECK(held.lost == 1 && !held.text->laysOut());
    held.layOut(wide(2, 50));
    TEST_CHECK(held.rows().layout == 2);
    // A refusal of one that a newer one replaced says nothing.
    held.text->layOut(wide(3, 5), 0, 0, 5);
    held.layOut(wide(4, 40));
    TEST_CHECK(held.rows().layout == 4 && held.lost == 1);
  }

  void staysInALargeText() {
    constexpr std::size_t kMost = 32UL * 1024 * 1024;
    std::string large;
    large.reserve(kMost);
    const std::string line = std::string(999, 'a') + "\n";
    while (large.size() + line.size() <= kMost) {
      large += line;
    }
    Held grows(large);
    grows.layOut(wide(1, 80));
    Rig::until([&] { return !grows.text->laysOut(); });
    TEST_CHECK(grows.rows().layout == 1 && grows.lost == 0);
    const auto rows = grows.rows().rowCount;
    grows.text->edit(request::insert(line));
    grows.next();
    TEST_CHECK(grows.rows().layout == 1 && grows.lost == 0 && grows.rows().rowCount > rows);
  }
} // namespace

int main() {
  if (!program()) {
    std::println("no engine, nothing is tested");
    return 77;
  }
  if (Held held("a"); !held.text->offers(request::kLayOut)) {
    std::println("an engine that breaks no lines, nothing is tested");
    return 77;
  }
  breaksLines();
  knowsTheLinesOfRows();
  comesLater();
  isLost();
  staysInALargeText();
  return 0;
}
