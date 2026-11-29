#include "formats/document_text.h"
#include "test_check.h"

#include <cstddef>
#include <print>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {
  using namespace luciole::formats;

  DocumentLimits limitsWith(std::size_t styles, std::size_t bytes, std::size_t lines) {
    DocumentLimits limits;
    limits.maxStyles = styles;
    limits.maxTextBytes = bytes;
    limits.maxLines = lines;
    return limits;
  }
  DocumentLimits byteLimit(std::size_t bytes) { return limitsWith(10'000, bytes, kStyledTextLines); }
  DocumentLimits lineLimit(std::size_t lines) { return limitsWith(10'000, kStyledTextBytes, lines); }

  constexpr TextFace kPlain{};

  std::string lineText(const StyledBlock& block, std::size_t line) { return joinedText(block.lines.at(line)); }

  void paragraph(DocumentTextBuilder& builder, std::string_view text, const ParagraphSpec& spec = {}) {
    builder.beginParagraph(spec);
    builder.addText(text, kPlain);
    builder.endParagraph();
  }

  bool throwsLogicError(const auto& misuse) {
    try {
      misuse();
    } catch (const std::logic_error&) {
      return true;
    }
    return false;
  }

  void paragraphsAndFaces() {
    StyledDocument document;
    DocumentTextBuilder builder(document, {});
    paragraph(builder, "Title", {.heading = 1, .indent = 0, .marker = {}});
    builder.beginParagraph({.indent = 2, .marker = "3."});
    builder.addText("plain ", kPlain);
    builder.addText("bold", {.bold = true});
    builder.addText(" ", kPlain);
    builder.addText("both", {.bold = true, .italic = true});
    builder.addText("slant", {.italic = true});
    builder.addText("site", {.link = true});
    builder.endParagraph();

    TEST_CHECK(document.blocks.size() == 2);
    TEST_CHECK(!document.truncated());
    const auto& title = document.blocks[0];
    TEST_CHECK(title.kind == BlockKind::Prose && title.heading == 1 && title.indent == 0 && title.marker.empty());
    TEST_CHECK(title.lines.size() == 1 && title.lines[0].runs.size() == 1);
    TEST_CHECK(title.lines[0].runs[0].role == StyleRole::Heading);

    const auto& item = document.blocks[1];
    TEST_CHECK(item.heading == 0 && item.indent == 2 && item.marker == "3.");
    const auto& runs = item.lines.at(0).runs;
    TEST_CHECK(runs.size() == 6);
    TEST_CHECK(runs[0].text == "plain " && runs[0].role == StyleRole::Plain && !runs[0].bold && !runs[0].italic);
    TEST_CHECK(runs[1].text == "bold" && runs[1].role == StyleRole::Strong && runs[1].bold && !runs[1].italic);
    TEST_CHECK(runs[2].text == " " && runs[2].role == StyleRole::Plain);
    TEST_CHECK(runs[3].text == "both" && runs[3].role == StyleRole::Strong && runs[3].bold && runs[3].italic);
    TEST_CHECK(runs[4].text == "slant" && runs[4].role == StyleRole::Emphasis && runs[4].italic && !runs[4].bold);
    TEST_CHECK(runs[5].text == "site" && runs[5].role == StyleRole::Link);
  }

  void facesInHeadingsAndLinks() {
    StyledDocument document;
    DocumentTextBuilder builder(document, {});
    builder.beginParagraph({.heading = 2, .indent = 0, .marker = {}});
    builder.addText("a", {.bold = true});
    builder.addText("b", {.link = true});
    builder.endParagraph();
    const auto& runs = document.blocks.at(0).lines.at(0).runs;
    TEST_CHECK(runs.size() == 2);
    TEST_CHECK(runs[0].role == StyleRole::Heading && runs[0].bold);
    TEST_CHECK(runs[1].role == StyleRole::Link);

    StyledDocument other;
    DocumentTextBuilder second(other, {});
    second.beginParagraph({});
    second.addText("i", {.italic = true});
    second.addText("b", {.bold = true});
    second.addText("x", {.bold = true, .italic = true});
    second.endParagraph();
    const auto& body = other.blocks.at(0).lines.at(0).runs;
    TEST_CHECK(body.size() == 3);
    TEST_CHECK(body[0].role == StyleRole::Emphasis && body[0].italic && !body[0].bold);
    TEST_CHECK(body[1].role == StyleRole::Strong && body[1].bold && !body[1].italic);
    TEST_CHECK(body[2].role == StyleRole::Strong && body[2].bold && body[2].italic);
  }

  void emptyParagraphsAddNothing() {
    StyledDocument document;
    DocumentTextBuilder builder(document, {});
    builder.beginParagraph({});
    builder.endParagraph();
    builder.beginParagraph({.heading = 0, .indent = 1, .marker = {}});
    builder.addText("", kPlain);
    builder.endParagraph();
    TEST_CHECK(document.blocks.empty());
    // An empty list item keeps its marker.
    builder.beginParagraph({.indent = 1, .marker = "•"});
    builder.endParagraph();
    TEST_CHECK(document.blocks.size() == 1);
    TEST_CHECK(document.blocks[0].marker == "•" && document.blocks[0].lines.size() == 1);
    TEST_CHECK(document.blocks[0].lines[0].runs.empty());
  }

  void breaksStartNewLines() {
    StyledDocument document;
    DocumentTextBuilder builder(document, {});
    builder.beginParagraph({});
    builder.addText("one", kPlain);
    builder.addBreak();
    builder.addText("two\tcols", kPlain);
    builder.endParagraph();
    TEST_CHECK(document.blocks.size() == 1 && document.blocks[0].lines.size() == 2);
    TEST_CHECK(lineText(document.blocks[0], 0) == "one");
    TEST_CHECK(lineText(document.blocks[0], 1) == "two\tcols");
  }

  void textIsCleaned() {
    StyledDocument document;
    DocumentTextBuilder builder(document, {});
    paragraph(builder, std::string("a\x01") + "b\nc\r\nd\xFF" + "e");
    // The control character becomes its picture, line breaks read as spaces and a bad byte as U+FFFD.
    TEST_CHECK(
        lineText(document.blocks.at(0), 0)
        == "a\xE2\x90\x81"
           "b c  d\xEF\xBF\xBD"
           "e"
    );
  }

  void longProseIsSegmented() {
    StyledDocument document;
    DocumentTextBuilder builder(document, {});
    paragraph(builder, std::string(kStyledProseSegment * 2 + 5, 'x'));
    TEST_CHECK(document.blocks.at(0).lines.size() == 3);
    TEST_CHECK(!document.truncated());
  }

  void tables() {
    StyledDocument document;
    DocumentTextBuilder builder(document, {});
    builder.beginTable();
    // Row 1: two cells, the second holding two paragraphs and a break.
    builder.beginCell();
    builder.beginParagraph({});
    builder.addText("A1", kPlain);
    builder.endParagraph();
    builder.endCell();
    builder.beginCell();
    builder.beginParagraph({});
    builder.addText("first", {.bold = true});
    builder.addBreak();
    builder.addText("second", kPlain);
    builder.endParagraph();
    builder.beginParagraph({.indent = 3, .marker = "•"});
    builder.addText("third", kPlain);
    builder.endParagraph();
    builder.endCell();
    builder.endRow();
    // Row 2: a cell that spans three columns.
    builder.beginCell();
    builder.beginParagraph({});
    builder.addText("wide", kPlain);
    builder.endParagraph();
    builder.endCell(2);
    builder.endRow();
    // Row 3: no cells.
    builder.endRow();
    builder.endTable();

    TEST_CHECK(document.blocks.size() == 1);
    const auto& table = document.blocks[0];
    TEST_CHECK(table.kind == BlockKind::Table && table.columns == 3);
    TEST_CHECK(table.alignments.size() == 3);
    TEST_CHECK(table.lines.size() == 6);
    TEST_CHECK(lineText(table, 0) == "A1");
    TEST_CHECK(lineText(table, 1) == "first second third");
    TEST_CHECK(lineText(table, 2).empty());
    TEST_CHECK(lineText(table, 3) == "wide");
    TEST_CHECK(lineText(table, 4).empty() && lineText(table, 5).empty());
    TEST_CHECK(table.lines[1].runs.at(0).bold);
    TEST_CHECK(!document.truncated());
  }

  void wideRowsAreCut() {
    StyledDocument document;
    DocumentTextBuilder builder(document, {});
    builder.beginTable();
    for (std::size_t column = 0; column < kMaxDocumentColumns + 3; ++column) {
      builder.beginCell();
      builder.beginParagraph({});
      builder.addText(std::to_string(column), kPlain);
      builder.endParagraph();
      builder.endCell();
    }
    builder.endRow();
    builder.endTable();
    const auto& table = document.blocks.at(0);
    TEST_CHECK(table.columns == kMaxDocumentColumns && table.lines.size() == kMaxDocumentColumns);
    TEST_CHECK(lineText(table, kMaxDocumentColumns - 1) == std::to_string(kMaxDocumentColumns - 1));
    TEST_CHECK(document.parserCapped && document.truncated());
    TEST_CHECK(!document.linesCapped && !document.bytesCapped);
  }

  void emptyTablesAddNothing() {
    StyledDocument document;
    DocumentTextBuilder builder(document, {});
    builder.beginTable();
    builder.endRow();
    builder.endTable();
    TEST_CHECK(document.blocks.empty() && !document.truncated());
  }

  void textBytesAreLimited() {
    StyledDocument document;
    DocumentTextBuilder builder(document, byteLimit(10));
    TEST_CHECK(!builder.full());
    // 4 two-byte characters are 8 bytes; the next would end at 10 and the one after at 12.
    paragraph(builder, "\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9");
    TEST_CHECK(!document.bytesCapped);
    builder.beginParagraph({});
    builder.addText("\xC3\xA9\xC3\xA9\xC3\xA9", kPlain);
    builder.endParagraph();
    TEST_CHECK(document.bytesCapped && builder.full() && document.truncated());
    TEST_CHECK(lineText(document.blocks.at(1), 0) == "\xC3\xA9");
    // A cut never splits a character: 9 bytes of room hold four whole two-byte characters.
    StyledDocument odd;
    DocumentTextBuilder second(odd, byteLimit(9));
    paragraph(second, "\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9");
    TEST_CHECK(lineText(odd.blocks.at(0), 0) == "\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9");
    TEST_CHECK(odd.bytesCapped);
    // Once the limit has cut text, further text adds nothing.
    paragraph(second, "more");
    TEST_CHECK(odd.blocks.size() == 1);
  }

  void numberMarkers() {
    using F = NumberFormat;
    TEST_CHECK(numberMarker(F::Decimal, 7) == "7.");
    TEST_CHECK(numberMarker(F::Decimal, 0) == "0.");
    TEST_CHECK(numberMarker(F::Decimal, -3) == "-3.");
    // Positional letters count a ... z, aa, ab ... az, ba ...
    TEST_CHECK(numberMarker(F::LowerLetter, 1) == "a." && numberMarker(F::LowerLetter, 26) == "z.");
    TEST_CHECK(numberMarker(F::LowerLetter, 27) == "aa." && numberMarker(F::LowerLetter, 28) == "ab.");
    TEST_CHECK(numberMarker(F::LowerLetter, 52) == "az." && numberMarker(F::LowerLetter, 53) == "ba.");
    TEST_CHECK(numberMarker(F::LowerLetter, 702) == "zz." && numberMarker(F::LowerLetter, 703) == "aaa.");
    TEST_CHECK(numberMarker(F::UpperLetter, 28) == "AB.");
    // Repeated letters, Word's, write the letter again: a ... z, aa, bb ... zz, aaa, bbb ...
    using L = LetterCount;
    TEST_CHECK(
        numberMarker(F::LowerLetter, 1, L::Repeated) == "a." && numberMarker(F::LowerLetter, 26, L::Repeated) == "z."
    );
    TEST_CHECK(
        numberMarker(F::LowerLetter, 27, L::Repeated) == "aa." && numberMarker(F::LowerLetter, 28, L::Repeated) == "bb."
    );
    TEST_CHECK(
        numberMarker(F::LowerLetter, 52, L::Repeated) == "zz."
        && numberMarker(F::LowerLetter, 53, L::Repeated) == "aaa."
    );
    TEST_CHECK(numberMarker(F::LowerLetter, 54, L::Repeated) == "bbb.");
    TEST_CHECK(numberMarker(F::UpperLetter, 28, L::Repeated) == "BB.");
    // Fifteen letters and the dot are the most: 390 repeated, and the same bound for the positional count.
    TEST_CHECK(numberMarker(F::LowerLetter, 390, L::Repeated) == std::string(15, 'z') + ".");
    TEST_CHECK(numberMarker(F::LowerLetter, 391, L::Repeated) == "391.");
    TEST_CHECK(numberMarker(F::LowerLetter, 1'000'000'000, L::Repeated) == "1000000000.");
    TEST_CHECK(numberMarker(F::LowerLetter, 1'000'000'000) == "cfdgsxl.");
    TEST_CHECK(numberMarker(F::LowerLetter, 1'000'000'000'000'000'000) == "jlktwhmjdbnin.");
    TEST_CHECK(numberMarker(F::LowerRoman, 4) == "iv." && numberMarker(F::LowerRoman, 9) == "ix.");
    TEST_CHECK(numberMarker(F::LowerRoman, 14) == "xiv." && numberMarker(F::LowerRoman, 1994) == "mcmxciv.");
    TEST_CHECK(numberMarker(F::LowerRoman, 3999) == "mmmcmxcix.");
    TEST_CHECK(numberMarker(F::UpperRoman, 2024) == "MMXXIV.");
    // What a format cannot express is decimal.
    TEST_CHECK(numberMarker(F::LowerRoman, 4000) == "4000." && numberMarker(F::UpperRoman, 5000) == "5000.");
    TEST_CHECK(numberMarker(F::LowerRoman, 0) == "0." && numberMarker(F::UpperLetter, 0) == "0.");
    TEST_CHECK(numberMarker(F::LowerLetter, -1) == "-1.");
    for (const auto format : {F::Decimal, F::LowerLetter, F::UpperLetter, F::LowerRoman, F::UpperRoman}) {
      for (const auto count : {L::Positional, L::Repeated}) {
        TEST_CHECK(numberMarker(format, kMaxListStart, count).size() <= kMaxDocumentMarkerBytes);
        for (std::int64_t value = 0; value <= 4100; ++value) {
          TEST_CHECK(numberMarker(format, value, count).size() <= kMaxDocumentMarkerBytes);
        }
      }
    }
  }

  std::size_t textBytesOf(const StyledDocument& document) {
    std::size_t bytes = 0;
    for (const auto& block : document.blocks) {
      for (const auto& line : block.lines) {
        bytes += joinedText(line).size();
      }
    }
    return bytes;
  }

  // The separators that join a cell's paragraphs are text: they count toward the byte limit, so a document the
  // builder accepts never holds more text than the limit.
  void cellSeparatorsAreCharged() {
    for (std::size_t limit = 1; limit <= 40; ++limit) {
      StyledDocument document;
      DocumentTextBuilder builder(document, byteLimit(limit));
      builder.beginTable();
      for (int cell = 0; cell < 3; ++cell) {
        builder.beginCell();
        for (int paragraphIndex = 0; paragraphIndex < 30; ++paragraphIndex) {
          paragraph(builder, "a");
        }
        builder.endCell();
      }
      builder.endRow();
      builder.endTable();
      TEST_CHECK(textBytesOf(document) <= limit);
      TEST_CHECK(document.bytesCapped);
    }
    // Within the limit nothing is cut: 2 letters and their separator are 3 bytes.
    StyledDocument whole;
    DocumentTextBuilder builder(whole, byteLimit(3));
    builder.beginTable();
    builder.beginCell();
    paragraph(builder, "a");
    paragraph(builder, "b");
    builder.endCell();
    builder.endRow();
    builder.endTable();
    TEST_CHECK(!whole.truncated() && textBytesOf(whole) == 3);
  }

  void linesAreLimited() {
    StyledDocument document;
    DocumentTextBuilder builder(document, lineLimit(3));
    for (int i = 0; i < 5; ++i) {
      paragraph(builder, "line");
    }
    TEST_CHECK(document.blocks.size() == 3);
    TEST_CHECK(document.linesCapped && builder.full());
  }

  void breaksAreBounded() {
    StyledDocument document;
    DocumentTextBuilder builder(document, lineLimit(4));
    builder.beginParagraph({});
    for (int i = 0; i < 100'000; ++i) {
      builder.addBreak();
    }
    builder.addText("x", kPlain);
    builder.endParagraph();
    TEST_CHECK(document.linesCapped);
    TEST_CHECK(document.blocks.size() == 1 && document.blocks[0].lines.size() == 4);
  }

  void tablesTakeWholeRowsWithinTheLineLimit() {
    StyledDocument document;
    DocumentTextBuilder builder(document, lineLimit(7));
    builder.beginTable();
    for (int row = 0; row < 5; ++row) {
      for (int column = 0; column < 3; ++column) {
        builder.beginCell();
        builder.beginParagraph({});
        builder.addText("c", kPlain);
        builder.endParagraph();
        builder.endCell();
      }
      builder.endRow();
    }
    builder.endTable();
    // 7 lines hold two whole rows of three cells.
    const auto& table = document.blocks.at(0);
    TEST_CHECK(table.columns == 3 && table.lines.size() == 6);
    TEST_CHECK(document.linesCapped);
  }

  void cellStorageIsBounded() {
    StyledDocument document;
    DocumentTextBuilder builder(document, lineLimit(10));
    builder.beginTable();
    for (int i = 0; i < 100'000; ++i) {
      builder.beginCell();
      builder.endCell(0);
      builder.endRow();
    }
    builder.endTable();
    TEST_CHECK(document.linesCapped);
    const auto& table = document.blocks.at(0);
    TEST_CHECK(table.columns == 1 && table.lines.size() == 10);
  }

  void misuseThrows() {
    StyledDocument document;
    DocumentTextBuilder builder(document, {});
    TEST_CHECK(throwsLogicError([&] { builder.addText("x", kPlain); }));
    TEST_CHECK(throwsLogicError([&] { builder.addBreak(); }));
    TEST_CHECK(throwsLogicError([&] { builder.endParagraph(); }));
    TEST_CHECK(throwsLogicError([&] { builder.beginCell(); }));
    TEST_CHECK(throwsLogicError([&] { builder.endCell(); }));
    TEST_CHECK(throwsLogicError([&] { builder.endRow(); }));
    TEST_CHECK(throwsLogicError([&] { builder.endTable(); }));
    builder.beginParagraph({});
    TEST_CHECK(throwsLogicError([&] { builder.beginParagraph({}); }));
    TEST_CHECK(throwsLogicError([&] { builder.beginTable(); }));
    builder.endParagraph();
    builder.beginTable();
    TEST_CHECK(throwsLogicError([&] { builder.beginTable(); }));
    builder.beginCell();
    TEST_CHECK(throwsLogicError([&] { builder.beginCell(); }));
    TEST_CHECK(throwsLogicError([&] { builder.endRow(); }));
  }

  void visitsEventsWithDepths() {
    std::vector<std::string> seen;
    const auto done = visitDocumentXml("<a><b/>x</a>", {}, [&](const XmlEvent& event, std::size_t depth) {
      if (event.kind == XmlEventKind::StartElement || event.kind == XmlEventKind::EndElement) {
        seen.push_back(
            std::string(event.kind == XmlEventKind::StartElement ? "+" : "-")
            + std::string(event.name)
            + std::to_string(depth)
        );
      }
      return true;
    });
    TEST_CHECK(done.has_value());
    TEST_CHECK((seen == std::vector<std::string>{"+a1", "+b2", "-b2", "-a1"}));

    std::size_t calls = 0;
    TEST_CHECK(visitDocumentXml("<a><b/></a>", {}, [&](const XmlEvent&, std::size_t) { return ++calls < 2; }));
    TEST_CHECK(calls == 2);

    TEST_CHECK(
        visitDocumentXml("<a>", {}, [](const XmlEvent&, std::size_t) { return true; }).error() == DocumentError::Xml
    );
    // The event limit ends a read that never reaches the end.
    const XmlLimits tight{.maxEvents = 3};
    TEST_CHECK(
        visitDocumentXml("<a><b/><b/><b/></a>", tight, [](const XmlEvent&, std::size_t) { return true; }).error()
        == DocumentError::Xml
    );
  }
} // namespace

int main() {
  paragraphsAndFaces();
  facesInHeadingsAndLinks();
  emptyParagraphsAddNothing();
  breaksStartNewLines();
  textIsCleaned();
  longProseIsSegmented();
  tables();
  wideRowsAreCut();
  emptyTablesAddNothing();
  textBytesAreLimited();
  numberMarkers();
  cellSeparatorsAreCharged();
  linesAreLimited();
  breaksAreBounded();
  tablesTakeWholeRowsWithinTheLineLimit();
  cellStorageIsBounded();
  misuseThrows();
  visitsEventsWithDepths();
  std::println("formats-document-text: all checks passed");
  return 0;
}
