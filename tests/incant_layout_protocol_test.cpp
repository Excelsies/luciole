#include "incant/protocol.h"
#include "test_check.h"

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <print>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace incant = luciole::incant;
namespace request = luciole::incant::request;

namespace {
  // One frame of the engine's own samples: its bytes without the length in front of them.
  struct Frame {
    std::string title;
    std::string whole;
    std::string_view body() const { return std::string_view(whole).substr(4); }
  };

  std::vector<Frame> sampleFrames() {
    std::ifstream file(LUCIOLE_SOURCE_ROOT "/tests/fixtures/incant_layout_frames.txt");
    TEST_CHECK(file.good());
    std::vector<Frame> out;
    std::string line;
    while (std::getline(file, line)) {
      if (line.starts_with("=== ")) {
        out.push_back({.title = line.substr(4), .whole = {}});
        continue;
      }
      if (out.empty() || line.empty()) {
        continue;
      }
      // Bytes of two digits each up to the column where their meaning starts.
      for (std::size_t at = 0; at + 1 < line.size() && at < 48 && line[at] != ' '; at += 3) {
        unsigned value = 0;
        const auto read = std::from_chars(&line[at], &line[at] + 2, value, 16);
        TEST_CHECK(read.ec == std::errc{} && read.ptr == &line[at] + 2);
        out.back().whole += static_cast<char>(value);
      }
    }
    return out;
  }

  incant::Rows laidOut(const Frame& frame) {
    auto reply = incant::readReply(std::string(frame.body()));
    if (!reply) {
      std::println("{}: {}", frame.title, reply.error());
    }
    TEST_CHECK(reply.has_value());
    return std::get<incant::Rows>(std::move(reply->reply));
  }

  request::Layout sampleLayout() { return {.number = 5, .width = 12, .tab = 4, .hidden = {{2, 2}}, .listed = {0, 1}}; }

  // The frames of a whole conversation, to the byte.
  void writesTheRequests(const std::vector<Frame>& frames) {
    const auto same = [&](std::size_t index, std::uint32_t number, const incant::Request& made) {
      const auto& frame = frames[index];
      const bool good = incant::frameHead(made, number, 1) == frame.whole;
      if (!good) {
        std::println("another frame: {}", frame.title);
      }
      TEST_CHECK(good && frame.title.starts_with("request: "));
    };
    same(4, 3, request::layOut(sampleLayout(), 0, 0, 5));
    same(6, 4, request::look(request::LookFrom::Position, 41, 1, 10));
    same(14, 8, request::layOut({.number = 6, .width = 0, .tab = 4, .hidden = {}, .listed = {}}, 0, 0, 0));
    same(16, 9, request::look(request::LookFrom::Row, 0, 0, 1));
  }

  void readsTheRows(const std::vector<Frame>& frames) {
    const auto plain = laidOut(frames[3]);
    TEST_CHECK(plain.layout == 0 && plain.rowCount == 4 && plain.caretRow == 0 && plain.below.empty());

    const auto first = laidOut(frames[5]);
    TEST_CHECK(first.layout == 5 && first.lineCount == 4 && first.rowCount == 7 && first.caretRow == 0);
    TEST_CHECK(first.firstRow == 0 && first.rows.size() == 5 && first.marks.empty());
    TEST_CHECK((first.below == std::vector<std::uint32_t>{3, 6}));
    const auto& rows = first.rows;
    TEST_CHECK(rows[0].goesOn && !rows[0].goneOn && rows[1].goesOn && rows[1].goneOn && rows[2].goneOn);
    TEST_CHECK(!rows[2].goesOn && rows[2].line == 0 && rows[3].line == 1 && rows[1].position == 11);
    TEST_CHECK(rows[0].colored && !rows[0].cut && rows[0].tokens.size() == 1 && rows[0].characters.empty());
    TEST_CHECK(rows[3].text == "\tx = \"\xE6\x97\xA5" && rows[3].indent == 0 && rows[4].indent == 4);
    TEST_CHECK(rows[3].characters == std::string("\1\4\1\1\1\1\1\1\1\1\1\1\3\2", 14));

    const auto looked = laidOut(frames[7]);
    TEST_CHECK(looked.firstRow == 4 && looked.rows.size() == 3 && looked.rows.back().line == 3);
    TEST_CHECK(looked.rows.back().characters == std::string("\1\1\1\1\1\1\1\1\x8\2", 10));
    TEST_CHECK(looked.marks.size() == 1 && looked.marks[0].id == 9);

    const auto moved = laidOut(frames[9]);
    TEST_CHECK(moved.caretPosition == 27 && moved.caretLine == 1 && moved.caretColumn == 2 && moved.caretRow == 3);
    const auto typed = laidOut(frames[11]);
    TEST_CHECK(typed.modified && typed.caretPosition == 29 && typed.rows[0].position == 32);
    const auto ended = laidOut(frames[15]);
    TEST_CHECK(ended.layout == 0 && ended.rowCount == 4 && ended.caretRow == 1);
  }

  void refuses(std::string bytes, std::string_view what) {
    const auto reply = incant::readReply(std::move(bytes));
    if (reply) {
      std::println("accepted: {}", what);
    }
    TEST_CHECK(!reply && !reply.error().empty());
  }

  void refusesWhatIsNoLayout(const std::vector<Frame>& frames) {
    const std::string whole(frames[5].body());
    for (std::size_t length = 0; length < whole.size(); ++length) {
      refuses(whole.substr(0, length), "a frame that ends early");
    }
    refuses(whole + "x", "bytes after the end");
    // One byte of a number changed, by its place in the frame.
    const auto with = [&](std::size_t at, char value) {
      auto out = whole;
      TEST_CHECK(at < out.size());
      out[at] = value;
      return out;
    };
    constexpr std::size_t kCaretLine = 30;
    TEST_CHECK(incant::readReply(with(kCaretLine, 3)).has_value());
    refuses(with(kCaretLine, 4), "a caret below the last line");
    refuses(with(kCaretLine + 8, 0), "rows of no layout");
    refuses(with(kCaretLine + 12, 4), "more rows than there are");
    refuses(with(kCaretLine + 16, 7), "a caret below the last row");
    refuses(with(kCaretLine + 24, 7), "lines that end out of order");
    refuses(with(kCaretLine + 28, 8), "a line that ends below the last row");
    refuses(with(kCaretLine + 32, 3), "a window past the last row");
    constexpr std::size_t kFirst = kCaretLine + 40; // the first row
    refuses(with(kFirst, 1), "a row that goes on in a line above it");
    refuses(with(kFirst + 4, 11), "positions that do not rise");
    refuses(with(kFirst + 9, 4), "a row that is indented too far");
    constexpr std::size_t kFlags = kFirst + 16 + 11;
    TEST_CHECK(whole[kFlags] == 3);
    refuses(with(kFlags, 1), "a row that goes on from one that ends its line");
    constexpr std::size_t kLastText = 3 + 3 + 1;
    const auto text = whole.rfind("\xE6\x9C\xAC\xE8\xAA\x9E ");
    const auto characters = text + kLastText + 1 + 4 + 9 + 4;
    TEST_CHECK(text != std::string::npos && whole[characters] == 3 && whole[characters + 1] == 2);
    refuses(with(characters, 2), "a character that ends inside another");
    auto shifted = with(characters, 2); // and the next one as much longer, so that all of them are the text's
    TEST_CHECK(shifted[characters + 2] == 3);
    shifted[characters + 2] = 4;
    refuses(std::move(shifted), "characters that end inside others and fill the text");
    refuses(with(characters, 0), "a character of no bytes");
    refuses(with(characters + 4, 2), "characters past the text");
    refuses(with(text + kLastText - 1, '\xC3'), "text that is not UTF-8");
    auto none = whole;
    none.erase(characters, 6);
    none[characters - 4] = 0;
    refuses(std::move(none), "wide characters without their cells");
  }
} // namespace

int main() {
  const auto frames = sampleFrames();
  TEST_CHECK(frames.size() == 18);
  writesTheRequests(frames);
  readsTheRows(frames);
  refusesWhatIsNoLayout(frames);
  return 0;
}
