#include "incant/protocol.h"
#include "test_check.h"

#include <cstddef>
#include <cstdint>
#include <print>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace incant = luciole::incant;

namespace {
  // Builds a frame's bytes by hand, apart from the code under test.
  struct Bytes {
    std::string out;
    Bytes& u8(unsigned value) {
      out += static_cast<char>(value);
      return *this;
    }
    Bytes& u32(std::uint32_t value) {
      return u8(value & 255U).u8(value >> 8U & 255U).u8(value >> 16U & 255U).u8(value >> 24U);
    }
    Bytes& text(std::string_view value) {
      u32(static_cast<std::uint32_t>(value.size()));
      out += value;
      return *this;
    }
  };

  Bytes rowsHead(std::uint32_t lineCount, std::uint32_t caretLine, std::uint32_t firstLine, std::uint32_t rows) {
    Bytes bytes;
    bytes.u32(7).u8(2).u32(3).u32(lineCount).u8(1);
    bytes.u32(2).u32(1).u32(4).u32(9).u32(6); // two selections, the second backward
    return bytes.u32(caretLine).u32(2).u32(firstLine).u32(rows);
  }

  std::string twoRows() {
    auto bytes = rowsHead(12, 5, 4, 2);
    bytes.u32(40).text("let x").u8(1).u32(2).u32(0).u32(3).u8(4).u32(4).u32(5).u8(8);
    bytes.u32(46).text("\xC3\xA9").u8(2).u32(0);
    return std::move(bytes.out);
  }

  void readsEveryReply() {
    const auto rows = incant::readReply(twoRows());
    TEST_CHECK(rows.has_value() && rows->request == 7);
    const auto& view = std::get<incant::Rows>(rows->reply);
    TEST_CHECK(view.document == 3 && view.lineCount == 12 && view.modified);
    TEST_CHECK(view.selections.size() == 2 && view.selections[0] == (incant::Selection{.anchor = 1, .head = 4}));
    TEST_CHECK(view.selections[1].start() == 6 && view.selections[1].end() == 9);
    TEST_CHECK(view.caretLine == 5 && view.caretColumn == 2 && view.firstRow == 4 && view.rows.size() == 2);
    TEST_CHECK(
        view.rows[0].position == 40 && view.rows[0].text == "let x" && view.rows[0].colored && !view.rows[0].cut
    );
    TEST_CHECK((view.rows[0].tokens[0] == incant::Token{.start = 0, .end = 3, .kind = incant::TokenKind::Keyword}));
    TEST_CHECK(view.rows[1].text == "\xC3\xA9" && !view.rows[1].colored && view.rows[1].cut);

    const auto failure = [](unsigned reason) {
      return std::get<incant::Failure>(incant::readReply(Bytes{}.u32(1).u8(0).text("no").u8(reason).out)->reply);
    };
    using enum incant::FailureReason;
    TEST_CHECK(failure(0).message == "no" && failure(0).reason == Refused);
    TEST_CHECK(failure(1).reason == Document && failure(2).reason == TextChanged);
    TEST_CHECK(failure(3).reason == Superseded && failure(4).reason == Closed);
    TEST_CHECK(failure(5).reason == Refused && failure(255).reason == Refused); // ones the engine does not send
    TEST_CHECK(!incant::readReply(Bytes{}.u32(1).u8(0).text("no").out));        // every failure has a reason
    const auto opened = incant::readReply(Bytes{}.u32(1).u8(1).text("Rust").u8(1).out);
    TEST_CHECK(opened && std::get<incant::Opened>(opened->reply).language == "Rust");
    TEST_CHECK(std::get<incant::Opened>(opened->reply).crlf);
    const auto places = incant::readReply(
        Bytes{}.u32(1).u8(3).u8(1).text("n").u32(1).u32(4).u32(5).u32(2).u32(1).u8(255).text("n = 1").out
    );
    TEST_CHECK(places.has_value());
    const auto& found = std::get<incant::Places>(places->reply);
    TEST_CHECK(found.of == incant::PlacesOf::Uses && found.name == "n" && found.places.size() == 1);
    TEST_CHECK(
        found.places[0].line == 2 && found.places[0].kind == incant::PlaceKind::Use && found.places[0].text == "n = 1"
    );
    // A content is bytes, not text: a file may start with a byte order mark or end within a character.
    const auto content = incant::readReply(Bytes{}.u32(1).u8(4).u32(6).text("a\xFF").out);
    TEST_CHECK(content && std::get<incant::Content>(content->reply).save == 6);
    TEST_CHECK(std::get<incant::Content>(content->reply).bytes == "a\xFF");
    TEST_CHECK(std::holds_alternative<incant::Done>(incant::readReply(Bytes{}.u32(1).u8(5).out)->reply));
    const auto copied = incant::readReply(Bytes{}.u32(1).u8(6).u8(1).text("a\n").out);
    TEST_CHECK(copied && std::get<incant::Copied>(copied->reply).wholeLines);
  }

  Bytes change(Bytes bytes, std::uint32_t older, std::uint32_t olderCount, std::uint32_t newer, std::uint32_t count) {
    return bytes.u32(older).u32(olderCount).u32(newer).u32(count).u8(0);
  }

  std::string helloReply() {
    return Bytes{}.u32(1).u8(10).text("0.2").u32(3).u8(1).u8(33).u8(200).u32(2).text("rust").u8(3).text("c").u8(2).out;
  }

  // Two parts of a text of 9 lines, the first with a mark on it.
  std::string linesReply() {
    auto bytes = Bytes{}.u32(1).u8(12).u32(9).u32(2);
    bytes.u32(3).u32(2);
    bytes.u32(20).text("let x").u8(1).u32(1).u32(0).u32(3).u8(4);
    bytes.u32(26).text("").u8(0).u32(0);
    bytes.u32(1).u32(5).u32(6).u32(7).u32(8).u8(1);
    return bytes.u32(8).u32(1).u32(60).text("end").u8(2).u32(0).u32(0).out;
  }

  std::string changesReply() {
    auto bytes = change(Bytes{}.u32(1).u8(13).u32(2), 0, 0, 0, 2);
    return bytes.u32(4).u32(1).u32(6).u32(0).u8(2).u8(2).out;
  }

  std::string wordsReply() { return Bytes{}.u32(1).u8(14).u32(2).u32(3).u32(5).u32(5).u32(9).u32(1).u32(7).u32(7).out; }

  std::string namesReply() {
    return Bytes{}.u32(1).u8(15).u32(4).u32(6).u32(2).text("total").u8(8).text("tos").u8(99).out;
  }

  void readsNames() {
    const auto read = incant::readReply(namesReply());
    TEST_CHECK(read.has_value());
    const auto& names = std::get<incant::Names>(read->reply);
    TEST_CHECK(names.start == 4 && names.end == 6 && names.names.size() == 2);
    TEST_CHECK(names.names[0] == (incant::Names::Name{.text = "total", .kind = incant::TokenKind::Name}));
    TEST_CHECK(names.names[1] == (incant::Names::Name{.text = "tos", .kind = incant::TokenKind::Name})); // a later kind
    TEST_CHECK(!incant::readReply(Bytes{}.u32(1).u8(15).u32(6).u32(4).u32(0).out));
    TEST_CHECK(!incant::readReply(Bytes{}.u32(1).u8(15).u32(4).u32(6).u32(0xFFFFFFFF).out));
  }

  void readsWhatComparesTexts() {
    const auto greeting = incant::readReply(helloReply());
    TEST_CHECK(greeting.has_value());
    const auto& hello = std::get<incant::Hello>(greeting->reply);
    TEST_CHECK(hello.version == "0.2" && hello.operations == (std::vector<std::uint8_t>{1, 33, 200}));
    TEST_CHECK(
        hello.languages
        == (std::vector<incant::Language>{
            {.name = "rust", .formats = true, .comments = true}, {.name = "c", .comments = true}
        })
    );

    const auto read = incant::readReply(linesReply());
    TEST_CHECK(read.has_value());
    const auto& lines = std::get<incant::Lines>(read->reply);
    TEST_CHECK(lines.lineCount == 9 && lines.parts.size() == 2);
    TEST_CHECK(lines.parts[0].firstLine == 3 && lines.parts[0].rows.size() == 2);
    TEST_CHECK(lines.parts[0].rows[0].text == "let x" && lines.parts[0].rows[0].tokens.size() == 1);
    TEST_CHECK(lines.parts[0].rows[1].position == 26 && lines.parts[1].firstLine == 8);
    TEST_CHECK(lines.parts[1].rows[0].text == "end" && lines.parts[1].rows[0].cut);

    const auto compared = incant::readReply(changesReply());
    TEST_CHECK(compared.has_value());
    const auto& changes = std::get<incant::Changes>(compared->reply).changes;
    TEST_CHECK(!std::get<incant::Changes>(compared->reply).olderMark);
    TEST_CHECK(std::get<incant::Changes>(compared->reply).newerMark);
    TEST_CHECK(changes.size() == 2 && changes[0] == (incant::Change{.newerCount = 2}));
    TEST_CHECK(changes[1].olderFirst == 4 && changes[1].olderCount == 1 && changes[1].newerFirst == 6);
    TEST_CHECK(changes[1].kind == incant::ChangeKind::LineBreaks);

    const auto within = incant::readReply(wordsReply());
    TEST_CHECK(within.has_value());
    const auto& words = std::get<incant::Words>(within->reply);
    TEST_CHECK(words.older == (std::vector<incant::Span>{{.start = 3, .end = 5}, {.start = 5, .end = 9}}));
    TEST_CHECK(words.newer == (std::vector<incant::Span>{{.start = 7, .end = 7}}));
  }

  void readsStyles() {
    const auto style = [](std::uint8_t lineEnds, std::uint8_t textEnd) {
      return incant::readReply(Bytes{}.u32(3).u8(16).u8(2).u32(4).u32(8).u8(1).u8(lineEnds).u8(textEnd).out);
    };
    const auto tidies = [&](std::uint8_t lineEnds, std::uint8_t textEnd) {
      return std::get<incant::Style>(style(lineEnds, textEnd).value().reply).tidies;
    };
    TEST_CHECK(tidies(1, 2).lineEnds && !tidies(1, 2).textEnd);
    TEST_CHECK(!tidies(2, 1).lineEnds && tidies(2, 1).textEnd);
    TEST_CHECK(!tidies(0, 0).lineEnds && !tidies(0, 0).textEnd);
    TEST_CHECK(std::get<incant::Style>(style(0, 0).value().reply).tabWidth == 8);
    TEST_CHECK(!incant::readReply(Bytes{}.u32(3).u8(16).u8(2).u32(4).u32(8).u8(1).u8(1).out));
  }

  void readsMarks() {
    TEST_CHECK(std::get<incant::Rows>(incant::readReply(twoRows())->reply).marks.empty());
    auto rows = twoRows() + Bytes{}.u32(1).u32(3).u32(41).u32(44).u32(9).u8(1).out;
    const auto read = incant::readReply(rows);
    TEST_CHECK(read.has_value());
    const incant::Mark expected{.layer = 3, .start = 41, .end = 44, .id = 9, .changed = true};
    TEST_CHECK(std::get<incant::Rows>(read->reply).marks == std::vector{expected});
    rows.pop_back();
    TEST_CHECK(!incant::readReply(rows));
    const auto marks = incant::readReply(Bytes{}.u32(1).u8(11).u32(1).u32(3).u32(41).u32(44).u32(9).u8(1).out);
    TEST_CHECK(marks && std::get<incant::Marks>(marks->reply).marks == std::vector{expected});
    TEST_CHECK(!incant::readReply(Bytes{}.u32(1).u8(11).u32(1).u32(3).u32(44).u32(41).u32(9).u8(1).out));

    const auto mark = incant::request::mark(3, {{.start = 1, .end = 2, .id = 5}});
    TEST_CHECK(
        incant::frameHead(mark, 1, 2) == Bytes{}.u32(29).u32(1).u8(31).u32(2).u32(3).u32(1).u32(1).u32(2).u32(5).out
    );
    TEST_CHECK(incant::frameHead(incant::request::marks(3), 1, 2) == Bytes{}.u32(13).u32(1).u8(32).u32(2).u32(3).out);
  }

  void readsBrackets() {
    const auto bracket = incant::readReply(Bytes{}.u32(1).u8(8).u8(1).u32(4).u32(9).out);
    TEST_CHECK(bracket.has_value());
    TEST_CHECK(
        (std::get<incant::Bracket>(bracket->reply)
         == incant::Bracket{.state = incant::BracketState::Pair, .position = 4, .partner = 9})
    );
    TEST_CHECK(!incant::readReply(Bytes{}.u32(1).u8(8).u8(4).u32(4).u32(9).out));
    TEST_CHECK(incant::frameHead(incant::request::bracket(7), 1, 2) == Bytes{}.u32(13).u32(1).u8(25).u32(2).u32(7).out);
  }

  void readsBlocks() {
    using incant::BlockKind;
    using incant::RunStyle;
    const auto start = [] { return Bytes{}.u32(1).u8(7); };
    const auto head = [](Bytes& bytes, BlockKind kind, unsigned depth, std::uint32_t first,
                         std::uint32_t last) -> Bytes& {
      return bytes.u8(static_cast<unsigned>(kind)).u8(depth).u32(first).u32(last);
    };
    auto bytes = start().u32(8);
    head(bytes, BlockKind::Heading, 0, 0, 0).u8(2).u32(1).u8(0).text("Title");
    head(bytes, BlockKind::Quote, 0, 2, 4);
    head(bytes, BlockKind::ListItem, 1, 2, 4).u8(1).u32(7).u8(2);
    head(bytes, BlockKind::Paragraph, 2, 2, 4).u32(2);
    bytes.u8(RunStyle::kLink | RunStyle::kImage).text("pic").u32(1).u32(0).u8(RunStyle::kStrong).text("x");
    head(bytes, BlockKind::Code, 0, 6, 8).text("Rust").u32(7).u32(1).text("let").u32(1).u32(0).u32(3).u8(4);
    head(bytes, BlockKind::Table, 0, 10, 12).u32(2).u8(3).u8(9).u32(2).u32(1).u32(1).u8(0).text("h").u32(0);
    head(bytes, BlockKind::Rule, 0, 14, 14);
    head(bytes, BlockKind::Image, 0, 16, 16).u32(1).u8(RunStyle::kImage).text("").u32(0);
    bytes.u32(2).text("a.png").text("https://a.org");
    const auto read = incant::readReply(bytes.out);
    TEST_CHECK(read.has_value());
    const auto& [blocks, targets] = std::get<incant::Blocks>(read->reply);
    TEST_CHECK(blocks.size() == 8 && targets.size() == 2 && targets[1] == "https://a.org");
    TEST_CHECK(blocks[0].kind == BlockKind::Heading && blocks[0].level == 2 && blocks[0].text[0].text == "Title");
    TEST_CHECK(blocks[1].kind == BlockKind::Quote && blocks[1].firstLine == 2 && blocks[1].lastLine == 4);
    TEST_CHECK(blocks[2].numbered && blocks[2].number == 7 && blocks[2].task == incant::TaskState::Done);
    TEST_CHECK(blocks[2].depth == 1 && blocks[3].depth == 2 && blocks[3].text.size() == 2);
    TEST_CHECK(blocks[3].text[0].link == 1 && blocks[3].text[0].image == 0 && blocks[3].text[1].text == "x");
    TEST_CHECK(blocks[4].language == "Rust" && blocks[4].codeLine == 7 && blocks[4].code[0].text == "let");
    TEST_CHECK(blocks[4].code[0].tokens[0].kind == incant::TokenKind::Keyword);
    TEST_CHECK((blocks[5].alignments == std::vector{incant::CellAlign::Right, incant::CellAlign::None}));
    TEST_CHECK(blocks[5].rows.size() == 2 && blocks[5].rows[0][0][0].text == "h" && blocks[5].rows[1].empty());
    TEST_CHECK(blocks[6].kind == BlockKind::Rule && blocks[7].kind == BlockKind::Image);
    // Cut off anywhere, it is refused.
    for (std::size_t size = 5; size < bytes.out.size(); ++size) {
      TEST_CHECK(!incant::readReply(bytes.out.substr(0, size)));
    }

    const auto two = [&](std::uint32_t first, std::uint32_t last, std::uint32_t next) {
      auto out = start().u32(2);
      head(out, BlockKind::Rule, 0, first, last);
      head(out, BlockKind::Rule, 0, next, 9);
      return incant::readReply(out.u32(0).out).has_value();
    };
    TEST_CHECK(two(2, 2, 2) && two(2, 5, 3) && !two(2, 1, 3) && !two(3, 3, 2));
    auto unknown = start().u32(1).u8(9).u8(0).u32(0).u32(0).u32(0);
    TEST_CHECK(!incant::readReply(unknown.out));
    // A count of more than the bytes can hold, and a token past its text.
    TEST_CHECK(!incant::readReply(start().u32(0xFFFFFFFF).out));
    auto token = start().u32(1);
    head(token, BlockKind::Code, 0, 0, 1).text("").u32(1).u32(1).text("ab").u32(1).u32(0).u32(3).u8(0).u32(0);
    TEST_CHECK(!incant::readReply(token.out));
    TEST_CHECK(
        incant::frameHead(incant::request::blocks(3, 5), 1, 2) == Bytes{}.u32(17).u32(1).u8(24).u32(2).u32(3).u32(5).out
    );
  }

  void readsFolds() {
    const auto folds = [](std::uint32_t first, std::uint32_t last, std::uint32_t next) {
      return incant::readReply(
          Bytes{}.u32(1).u8(9).u32(2).u32(first).u32(last).u8(1).u32(next).u32(next + 1).u8(3).out
      );
    };
    const auto read = folds(2, 8, 3);
    TEST_CHECK(read.has_value());
    TEST_CHECK(
        (std::get<incant::Folds>(read->reply).folds
         == std::vector<incant::Fold>{
             {.firstLine = 2, .lastLine = 8, .kind = incant::FoldKind::Comment},
             {.firstLine = 3, .lastLine = 4, .kind = incant::FoldKind::Section},
         })
    );
    TEST_CHECK(!folds(2, 8, 2) && !folds(2, 1, 3));
    TEST_CHECK(!incant::readReply(Bytes{}.u32(1).u8(9).u32(0xFFFFFFFF).out));
    TEST_CHECK(
        incant::frameHead(incant::request::go(3, 5), 1, 2) == Bytes{}.u32(17).u32(1).u8(38).u32(2).u32(3).u32(5).out
    );
    TEST_CHECK(
        incant::frameHead(incant::request::occurrence(), 1, 2) == Bytes{}.u32(10).u32(1).u8(37).u32(2).u8(0).out
    );
    const incant::Change change{.olderFirst = 4, .olderCount = 5, .newerFirst = 6, .newerCount = 0};
    TEST_CHECK(
        incant::frameHead(incant::request::take(3, change), 1, 2)
        == Bytes{}.u32(29).u32(1).u8(43).u32(2).u32(3).u32(4).u32(5).u32(6).u32(0).out
    );
    TEST_CHECK(incant::frameHead(incant::request::outline(), 1, 2) == Bytes{}.u32(9).u32(1).u8(12).u32(2).out);
    TEST_CHECK(incant::frameHead(incant::request::folds(), 1, 2) == Bytes{}.u32(9).u32(1).u8(26).u32(2).out);
  }

  void refuses(std::string bytes, std::string_view what) {
    const auto reply = incant::readReply(std::move(bytes));
    if (reply) {
      std::println("accepted: {}", what);
    }
    TEST_CHECK(!reply && !reply.error().empty());
  }

  void refusesWhatIsNotThere() {
    const auto whole = twoRows();
    for (std::size_t length = 0; length < whole.size(); ++length) {
      refuses(whole.substr(0, length), "a frame that ends early");
    }
    refuses(whole + "x", "bytes after the end");
    refuses(Bytes{}.u32(1).u8(9).out, "an unknown kind");
    refuses(Bytes{}.u32(1).u8(0).text("\xFF").u8(0).out, "text that is not UTF-8");
    refuses(Bytes{}.u32(1).u8(0).text("no").out, "an error without its reason");
    refuses(Bytes{}.u32(1).u8(3).u8(4).text("").u32(0).out, "places of an unknown kind");
    refuses(Bytes{}.u32(1).u8(3).u8(1).text("").u32(0xFFFFFFFF).out, "a count of places nothing backs");
    refuses(
        Bytes{}.u32(1).u8(3).u8(1).text("").u32(1).u32(5).u32(4).u32(0).u32(0).u8(1).text("").out, "a reversed place"
    );
    refuses(rowsHead(12, 5, 4, 0xFFFFFFFF).out, "a count of rows nothing backs");
    refuses(rowsHead(5, 5, 4, 0).out, "a caret below the last line");
    refuses(rowsHead(5, 0, 6, 0).out, "a first line below the last");
    refuses(Bytes{}.u32(1).u8(2).u32(3).u32(1).u8(0).u32(0).u32(0).u32(0).u32(0).u32(0).out, "no selection");
    refuses(rowsHead(5, 0, 5, 1).u32(0).text("").u8(0).u32(0).out, "a row below the last line");
    refuses(
        rowsHead(12, 0, 0, 2).u32(5).text("").u8(1).u32(0).u32(5).text("").u8(1).u32(0).out, "two rows at one position"
    );
    const auto token = [](std::uint32_t start, std::uint32_t end, std::uint32_t after) {
      return rowsHead(12, 0, 0, 1)
          .u32(0)
          .text("abcd")
          .u8(1)
          .u32(2)
          .u32(start)
          .u32(end)
          .u8(1)
          .u32(after)
          .u32(4)
          .u8(1)
          .out;
    };
    TEST_CHECK(incant::readReply(token(0, 2, 2)).has_value());
    refuses(rowsHead(12, 0, 0, 1).u32(0).text("abcd").u8(1).u32(1).u32(0).u32(5).u8(1).out, "a token past its row");
    refuses(token(2, 1, 3), "a reversed token");
    refuses(token(0, 3, 2), "tokens that overlap");
  }

  void refusesComparisonsThatAreWrong() {
    for (const auto& whole : {helloReply(), linesReply(), changesReply(), wordsReply(), namesReply()}) {
      for (std::size_t length = 0; length < whole.size(); ++length) {
        refuses(whole.substr(0, length), "a frame that ends early");
      }
      refuses(whole + "x", "bytes after the end");
    }
    const auto head = [](unsigned kind) { return Bytes{}.u32(1).u8(kind); };
    refuses(head(10).text("").u32(0xFFFFFFFF).out, "a count of operations nothing backs");
    refuses(head(12).u32(9).u32(0xFFFFFFFF).out, "a count of parts nothing backs");
    refuses(head(12).u32(9).u32(1).u32(9).u32(0).u32(0).out, "a part below the last line");
    refuses(
        head(12).u32(9).u32(1).u32(8).u32(2).u32(0).text("").u8(0).u32(0).u32(1).text("").u8(0).u32(0).u32(0).out,
        "more lines than there are"
    );
    refuses(
        head(12).u32(9).u32(1).u32(0).u32(2).u32(4).text("").u8(0).u32(0).u32(4).text("").u8(0).u32(0).u32(0).out,
        "two lines at one position"
    );
    refuses(head(13).u32(0xFFFFFFFF).out, "a count of changes nothing backs");
    refuses(change(head(13).u32(1), 3, 0, 3, 0).u8(0).out, "a change of nothing");
    refuses(change(head(13).u32(1), 3, 1, 4, 1).u8(0).out, "a gap of two lengths");
    refuses(change(change(head(13).u32(2), 3, 1, 3, 1), 4, 1, 4, 1).u8(0).out, "two changes that touch");
    refuses(change(change(head(13).u32(2), 3, 1, 3, 1), 1, 1, 1, 1).u8(0).out, "changes in the wrong order");
    refuses(head(14).u32(2).u32(3).u32(6).u32(5).u32(9).u32(0).out, "words that overlap");
    refuses(head(14).u32(0).u32(1).u32(3).u32(2).out, "reversed words");
  }

  void writesRequests() {
    auto open = incant::request::open("a.rs", "fn");
    TEST_CHECK(open.content == "fn");
    TEST_CHECK(incant::frameHead(open, 258, 5) == Bytes{}.u32(23).u32(258).u8(1).u32(5).text("a.rs").u32(2).out);
    auto scan = incant::request::scan("f", "a.rs", "f()");
    TEST_CHECK(scan.operation == 20 && scan.content == "f()");
    TEST_CHECK(scan.fields == std::string("\1\0\0\0f\4\0\0\0a.rs\3\0\0\0", 17));
    // A name is any bytes, and goes to the engine as a text.
    TEST_CHECK(incant::request::open("caf\xE9.py", "").fields.starts_with(Bytes{}.text("caf\uFFFD.py").out));
    TEST_CHECK(incant::request::scan("f", "\xE9", "").fields == Bytes{}.text("f").text("\uFFFD").u32(0).out);
    const auto find = incant::request::find("ab", {.matchCase = true, .wholeWords = false, .pattern = true});
    TEST_CHECK(incant::frameHead(find, 1, 1) == Bytes{}.u32(16).u32(1).u8(18).u32(1).text("ab").u8(5).out);
    const auto replace = incant::request::replace("a", {.wholeWords = true}, "b", true);
    TEST_CHECK(
        incant::frameHead(replace, 1, 1) == Bytes{}.u32(21).u32(1).u8(28).u32(1).text("a").u8(2).text("b").u8(1).out
    );
    const auto move = incant::request::move(incant::Direction::Forward, incant::MoveUnit::LineEdge, 3, true);
    TEST_CHECK(incant::frameHead(move, 1, 1) == Bytes{}.u32(16).u32(1).u8(15).u32(1).u8(1).u8(2).u32(3).u8(1).out);
    const auto pick = incant::request::pick(9, incant::PickUnit::Document, false);
    TEST_CHECK(incant::frameHead(pick, 1, 1) == Bytes{}.u32(15).u32(1).u8(16).u32(1).u32(9).u8(4).u8(0).out);
    const auto erase = incant::request::erase(incant::Direction::Backward, incant::EraseUnit::Word);
    TEST_CHECK(incant::frameHead(erase, 1, 1) == Bytes{}.u32(11).u32(1).u8(7).u32(1).u8(0).u8(1).out);
    const auto select = incant::request::select({{.anchor = 1, .head = 2}});
    TEST_CHECK(incant::frameHead(select, 1, 1) == Bytes{}.u32(21).u32(1).u8(4).u32(1).u32(1).u32(1).u32(2).out);
    TEST_CHECK(
        incant::frameHead(incant::request::complete(7), 1, 2) == Bytes{}.u32(13).u32(1).u8(39).u32(2).u32(7).out
    );
    const auto put = incant::request::putChosen("ab");
    TEST_CHECK(incant::frameHead(put, 1, 2) == Bytes{}.u32(15).u32(1).u8(40).u32(2).text("ab").out);
    const auto change = incant::request::changePlaces("a", "bc", {5, 2});
    const auto places = Bytes{}.text("a").text("bc").u32(2).u32(5).u32(2).out;
    TEST_CHECK(change.operation == 41 && change.fields == places && change.content.empty());
    const auto rewrite = incant::request::rewrite("a", "bc", {5, 2}, "a file");
    TEST_CHECK(rewrite.operation == 42 && rewrite.content == "a file");
    TEST_CHECK(rewrite.fields == places + Bytes{}.u32(6).out);
    TEST_CHECK(incant::request::format().operation == 22 && incant::request::format().fields.empty());
    TEST_CHECK(incant::request::replaceAll("ab").operation == 23);
    TEST_CHECK(incant::request::replaceAll("ab").fields == Bytes{}.text("ab").out);
    TEST_CHECK(incant::request::tidy({.lineEnds = true}).fields == Bytes{}.u8(1).out);
    TEST_CHECK(incant::request::tidy({.textEnd = true}).fields == Bytes{}.u8(2).out);
    const auto configure =
        incant::request::configure({{.path = "a/b.rs", .content = "[*]"}, {.path = "b", .content = ""}});
    TEST_CHECK(configure.operation == 45);
    TEST_CHECK(configure.fields == Bytes{}.u32(2).text("a/b.rs").text("[*]").text("b").text("").out);
    const auto reload = incant::request::reload("new");
    TEST_CHECK(reload.content == "new");
    TEST_CHECK(incant::frameHead(reload, 1, 2) == Bytes{}.u32(16).u32(1).u8(36).u32(2).u32(3).out);
    TEST_CHECK(incant::frameHead(incant::request::hello(), 1, 0) == Bytes{}.u32(9).u32(1).u8(30).u32(0).out);
    const auto read = incant::request::read({{.firstLine = 4, .lineCount = 6}, {.firstLine = 20, .lineCount = 1}});
    TEST_CHECK(
        incant::frameHead(read, 1, 2) == Bytes{}.u32(29).u32(1).u8(33).u32(2).u32(2).u32(4).u32(6).u32(20).u32(1).out
    );
    const auto compare = incant::request::compare(3, true);
    TEST_CHECK(incant::frameHead(compare, 1, 2) == Bytes{}.u32(14).u32(1).u8(34).u32(2).u32(3).u8(1).out);
    const incant::Change lines{.olderFirst = 5, .olderCount = 1, .newerFirst = 7, .newerCount = 2};
    const auto words = incant::request::changedWords(3, lines, false);
    TEST_CHECK(
        incant::frameHead(words, 1, 2)
        == Bytes{}.u32(30).u32(1).u8(35).u32(2).u32(3).u32(5).u32(1).u32(7).u32(2).u8(0).out
    );
  }
} // namespace

int main() {
  readsEveryReply();
  readsWhatComparesTexts();
  readsNames();
  readsStyles();
  readsMarks();
  readsBrackets();
  readsFolds();
  readsBlocks();
  refusesWhatIsNotThere();
  refusesComparisonsThatAreWrong();
  writesRequests();
  return 0;
}
