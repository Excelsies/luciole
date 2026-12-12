#include "editing/source_document.h"
#include "formats/file_kind.h"
#include "formats/styled_text.h"
#include "test_check.h"

#include <print>
#include <string>
#include <vector>

// A text's lines as the source colors them, cut at the limits: the document the side pane's text comes from.
namespace {
  using luciole::editing::sourceDocument;
  using luciole::formats::fileKind;
  using luciole::formats::joinedText;
  using luciole::formats::StyledDocument;
  using luciole::formats::StyledTextLimits;
  using luciole::formats::StyleRole;

  const StyledTextLimits kPane{.bytes = 8192, .lines = 200, .columns = 240};

  const luciole::formats::StyledBlock& only(const StyledDocument& document) {
    TEST_CHECK(document.blocks.size() == 1);
    return document.blocks.front();
  }

  void markdownStaysSource() {
    const auto document = sourceDocument("# Title\n\nsome *words*\n", fileKind("a.md"), kPane);
    const auto& block = only(document);
    TEST_CHECK(block.kind == luciole::formats::BlockKind::Code);
    TEST_CHECK(block.lines.size() == 3);
    TEST_CHECK(joinedText(block.lines[0]) == "# Title");
    TEST_CHECK(block.lines[0].runs.front().role == StyleRole::Heading);
    TEST_CHECK(joinedText(block.lines[1]).empty());
    TEST_CHECK(joinedText(block.lines[2]) == "some *words*");
    TEST_CHECK(!document.truncated());
  }

  void jsonStaysAsWritten() {
    const auto document = sourceDocument(R"({"a":1,"b":[true]})", fileKind("a.json"), kPane);
    const auto& block = only(document);
    TEST_CHECK(block.lines.size() == 1);
    TEST_CHECK(joinedText(block.lines[0]) == R"({"a":1,"b":[true]})");
  }

  void lineBreaksOfEveryKind() {
    const auto document = sourceDocument("one\r\ntwo\nthree\rfour", fileKind("a.txt"), kPane);
    const auto& block = only(document);
    TEST_CHECK(block.lines.size() == 4);
    TEST_CHECK(joinedText(block.lines[0]) == "one");
    TEST_CHECK(joinedText(block.lines[1]) == "two");
    TEST_CHECK(joinedText(block.lines[2]) == "three");
    TEST_CHECK(joinedText(block.lines[3]) == "four");
  }

  void controlsAndByteOrderMark() {
    const auto document = sourceDocument(
        "\xEF\xBB\xBF"
        "a\x01"
        "b\n",
        fileKind("a.txt"), kPane
    );
    const auto& block = only(document);
    TEST_CHECK(block.lines.size() == 1);
    TEST_CHECK(
        joinedText(block.lines[0])
        == "a\xE2\x90\x81"
           "b"
    );
  }

  void wideLineIsCut() {
    const auto document = sourceDocument(std::string(300, 'x') + "\nnext\n", fileKind("a.txt"), kPane);
    const auto& block = only(document);
    TEST_CHECK(block.lines.size() == 2);
    TEST_CHECK(joinedText(block.lines[0]).size() == 240);
    TEST_CHECK(block.lines[0].continues);
    TEST_CHECK(!block.lines[1].continues);
    TEST_CHECK(document.widthCapped);
  }

  void manyLinesAreCapped() {
    std::string text;
    for (int i = 0; i < 250; ++i) {
      text += "line " + std::to_string(i) + "\n";
    }
    const auto document = sourceDocument(text, fileKind("a.txt"), kPane);
    TEST_CHECK(only(document).lines.size() == 200);
    TEST_CHECK(joinedText(only(document).lines[199]) == "line 199");
    TEST_CHECK(document.linesCapped);
    TEST_CHECK(!document.bytesCapped);
  }

  void bytesAreCapped() {
    std::string text;
    for (int i = 0; i < 100; ++i) {
      text += std::string(100, 'a') + "\n";
    }
    const auto document = sourceDocument(text, fileKind("a.txt"), kPane);
    TEST_CHECK(document.bytesCapped);
    TEST_CHECK(document.truncated());
    TEST_CHECK(only(document).lines.size() == 82); // 8192 / 101 lines, the last one cut short
  }

  void emptyTextHasNoBlock() {
    TEST_CHECK(sourceDocument("", fileKind("a.txt"), kPane).blocks.empty());
    TEST_CHECK(sourceDocument("\xEF\xBB\xBF", fileKind("a.txt"), kPane).blocks.empty());
  }

  void colorsReplaceTheTokenizerAcrossLines() {
    const std::vector<luciole::formats::ColorSpan> colors{
        {.begin = 4, .end = 5, .role = StyleRole::String}, {.begin = 8, .end = 12, .role = StyleRole::Keyword}
    };
    const auto document = sourceDocument("int x;\r\nlong y\n", fileKind("a.cpp"), kPane, colors);
    const auto& lines = only(document).lines;
    TEST_CHECK(lines.size() == 2);
    TEST_CHECK(lines[0].runs.size() == 3 && lines[0].runs[0].role == StyleRole::Plain);
    TEST_CHECK(lines[0].runs[1].text == "x" && lines[0].runs[1].role == StyleRole::String);
    TEST_CHECK(lines[1].runs[0].text == "long" && lines[1].runs[0].role == StyleRole::Keyword);
    TEST_CHECK(joinedText(lines[1]) == "long y");
  }

  void codeIsColored() {
    const auto document = sourceDocument("int x; // note\n", fileKind("a.cpp"), kPane);
    const auto& runs = only(document).lines[0].runs;
    TEST_CHECK(runs.front().role == StyleRole::Keyword);
    TEST_CHECK(runs.back().role == StyleRole::Comment);
  }
} // namespace

int main() {
  markdownStaysSource();
  jsonStaysAsWritten();
  lineBreaksOfEveryKind();
  controlsAndByteOrderMark();
  wideLineIsCut();
  manyLinesAreCapped();
  bytesAreCapped();
  emptyTextHasNoBlock();
  codeIsColored();
  colorsReplaceTheTokenizerAcrossLines();
  std::println("editing-source-document: ok");
  return 0;
}
