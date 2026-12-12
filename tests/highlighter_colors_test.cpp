#include "fs/gio_ptr.h"
#include "test_check.h"
#include "thumbnails/highlighter_colors.h"

#include <array>
#include <cstdlib>
#include <optional>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The external highlighter's colors on a text of unknown language, with a real bat when it is installed.
namespace {
  using namespace luciole;
  using formats::StyleRole;
  using Edge = TabMap::Edge;

  void tabsAreExpandedAndMappedBack() {
    const TabMap none("plain\n");
    TEST_CHECK(none.expanded() == "plain\n");
    TEST_CHECK(none.shownOffset(3, Edge::Begin) == 3 && none.shownOffset(3, Edge::End) == 3);
    // "a<tab>b<tab><tab>c": the tabs sit at 1, 3 and 4 and fill 1..5, 6..10 and 10..14 of the expanded text.
    const TabMap tabs("a\tb\t\tc");
    TEST_CHECK(tabs.expanded() == "a    b        c");
    TEST_CHECK(tabs.shownOffset(0, Edge::Begin) == 0);
    TEST_CHECK(tabs.shownOffset(1, Edge::Begin) == 1 && tabs.shownOffset(1, Edge::End) == 1);
    TEST_CHECK(tabs.shownOffset(3, Edge::Begin) == 1); // inside a tab: the start for a begin
    TEST_CHECK(tabs.shownOffset(3, Edge::End) == 2);   // and the end for an end
    TEST_CHECK(tabs.shownOffset(5, Edge::Begin) == 2 && tabs.shownOffset(5, Edge::End) == 2); // the b
    TEST_CHECK(tabs.shownOffset(6, Edge::End) == 3);                                          // just after b
    TEST_CHECK(tabs.shownOffset(14, Edge::Begin) == 5);                                       // the c
    TEST_CHECK(tabs.shownOffset(15, Edge::End) == 6);
  }

  bool batIsInstalled() {
    const luciole::GString bat(g_find_program_in_path("bat"));
    return bat != nullptr;
  }

  TextDocument made(std::string_view bytes, const TextRequest& request) {
    return textDocument(UserFileContent{.bytes = std::string(bytes), .truncated = false, .identity = {}}, request);
  }

  const formats::StyledLine& line(const TextDocument& document, std::size_t index) {
    return document.document->blocks.at(0).lines.at(index);
  }

  bool hasRun(const formats::StyledLine& line, std::string_view text, StyleRole role) {
    for (const auto& run : line.runs) {
      if (run.text == text && run.role == role) {
        return true;
      }
    }
    return false;
  }

  void unknownLanguageGetsColors() {
    const std::string source = "defmodule A do\n  @x \"hello\"\nend\n";
    const TextRequest request{.name = "a.ex", .contentType = "text/plain"};
    const auto plain = made(source, request);
    TEST_CHECK(plain.unknownLanguage && !hasRun(line(plain, 0), "defmodule", StyleRole::Keyword));
    const auto colored = highlighterColors(plain, request, nullptr);
    TEST_CHECK(colored.has_value());
    TEST_CHECK(hasRun(line(*colored, 0), "defmodule", StyleRole::Keyword));
    TEST_CHECK(hasRun(line(*colored, 1), "\"hello\"", StyleRole::String));
    // The block keeps its kind, its lines and the document's facts, so nothing reflows.
    TEST_CHECK(colored->document->blocks.size() == plain.document->blocks.size());
    TEST_CHECK(colored->document->blocks[0].kind == plain.document->blocks[0].kind);
    TEST_CHECK(colored->document->blocks[0].lines.size() == plain.document->blocks[0].lines.size());
    TEST_CHECK(colored->state == plain.state && colored->facts.bytes == plain.facts.bytes);
  }

  void tabsAndCarriageReturnsKeepTheirPlaces() {
    const TextRequest request{.name = "a.ex", .contentType = "text/plain"};
    const auto tabbed = made("\tdefmodule A do\n\tend\n", request);
    const auto colored = highlighterColors(tabbed, request, nullptr);
    TEST_CHECK(colored.has_value());
    TEST_CHECK(line(*colored, 0).runs.front().text == "\t" && line(*colored, 0).runs.front().role == StyleRole::Plain);
    TEST_CHECK(hasRun(line(*colored, 0), "defmodule", StyleRole::Keyword));
    // bat passes CR bytes through, so a CRLF file is colored like an LF one.
    const auto crlf = made("defmodule A do\r\nend\r\n", request);
    const auto crlfColored = highlighterColors(crlf, request, nullptr);
    TEST_CHECK(crlfColored.has_value());
    TEST_CHECK(hasRun(line(*crlfColored, 0), "defmodule", StyleRole::Keyword));
    TEST_CHECK(formats::joinedText(line(*crlfColored, 0)) == "defmodule A do");
  }

  void sourcePresentationIsColoredToo() {
    const TextRequest request{
        .name = "a.ex",
        .contentType = "text/plain",
        .presentation = TextPresentation::Source,
        .limits = {.bytes = 8192, .lines = 200, .columns = 240}
    };
    const auto plain = made("defmodule A do\nend\n", request);
    const auto colored = highlighterColors(plain, request, nullptr);
    TEST_CHECK(colored.has_value() && hasRun(line(*colored, 0), "defmodule", StyleRole::Keyword));
  }

  void nothingToColorGivesNone() {
    const TextRequest known{.name = "a.rs", .contentType = "text/plain"};
    TEST_CHECK(!highlighterColors(made("fn main() {}\n", known), known, nullptr));
    const TextRequest words{.name = "notes", .contentType = "text/plain"};
    TEST_CHECK(!highlighterColors(made("just some words\n", words), words, nullptr));
    const TextRequest blob{.name = "a.ex", .contentType = "text/plain"};
    TEST_CHECK(!highlighterColors(made(std::string("a\0b\0\xFF\x01 text", 11), blob), blob, nullptr));
    const TextRequest ex{.name = "a.ex", .contentType = "text/plain"};
    const GioPtr<GCancellable> cancelled(g_cancellable_new());
    g_cancellable_cancel(cancelled.get());
    TEST_CHECK(!highlighterColors(made("defmodule A do\nend\n", ex), ex, cancelled.get()));
  }

  void missingHighlighterGivesNone() {
    const TextRequest request{.name = "a.ex", .contentType = "text/plain"};
    const auto plain = made("defmodule A do\nend\n", request);
    TEST_CHECK(plain.unknownLanguage);
    const std::string path = std::getenv("PATH") ? std::getenv("PATH") : "";
    TEST_CHECK(setenv("PATH", "/nonexistent", 1) == 0);
    const auto none = highlighterColors(plain, request, nullptr);
    TEST_CHECK(setenv("PATH", path.c_str(), 1) == 0);
    TEST_CHECK(!none.has_value());
  }

  // Lines of words, `bytes` long, with the byte at `at` (when there is one) replaced by an ESC.
  std::string wordsOf(std::size_t bytes, std::optional<std::size_t> at = std::nullopt) {
    std::string out;
    while (out.size() < bytes) {
      out += std::string(299, 'w') + "\n";
    }
    out.resize(bytes);
    if (at) {
      out[*at] = '\x1B';
    }
    return out;
  }

  std::vector<std::string> linesOfDocument(const TextDocument& document) {
    std::vector<std::string> lines;
    for (const auto& block : document.document->blocks) {
      for (const auto& line : block.lines) {
        lines.push_back(formats::joinedText(line));
      }
    }
    return lines;
  }

  // The last three bytes of the text a document was styled from, as a keyword color.
  formats::ColorSpan tailColor(const TextDocument& document) {
    const auto end = document.shownText->size();
    return {.begin = end - 3, .end = end, .role = StyleRole::Keyword};
  }

  void sameLinesAndTailColor(const TextDocument& plain, const std::optional<TextDocument>& colored) {
    TEST_CHECK(colored.has_value());
    if (!colored) {
      return;
    }
    TEST_CHECK(linesOfDocument(*colored) == linesOfDocument(plain));
    const auto& last = colored->document->blocks.back().lines.back();
    TEST_CHECK(!last.runs.empty() && last.runs.back().role == StyleRole::Keyword);
  }

  // A text of exactly the byte limit holding one control character grows by two bytes when the character becomes its
  // 3-byte picture; the colored document still has every line of the shown one.
  void aTextAtTheByteLimitWithAControlCharacterKeepsItsLines() {
    const TextRequest request{.name = "a.ex", .contentType = "text/plain"};
    const auto plain = made(wordsOf(request.limits.bytes, 100), request);
    TEST_CHECK(plain.unknownLanguage && plain.state == TextDocumentState::Shown);
    TEST_CHECK(plain.shownText->size() == request.limits.bytes + 2);
    const std::array colors{tailColor(plain)};
    sameLinesAndTailColor(plain, coloredDocument(plain, request, colors));
  }

  void aTextPastTheByteLimitKeepsItsLines() {
    const TextRequest request{.name = "a.ex", .contentType = "text/plain", .limits = {.bytes = 1000}};
    const auto plain = made(wordsOf(5000, 200), request);
    TEST_CHECK(plain.state == TextDocumentState::Cut);
    const std::array colors{tailColor(plain)};
    sameLinesAndTailColor(plain, coloredDocument(plain, request, colors));
  }

  void aLeadingByteOrderMarkDoesNotShiftTheCut() {
    const TextRequest request{.name = "a.ex", .contentType = "text/plain", .limits = {.bytes = 1000}};
    const auto plain = made("\xEF\xBB\xBF" + wordsOf(5000), request);
    TEST_CHECK(plain.state == TextDocumentState::Cut);
    const std::array colors{tailColor(plain)};
    sameLinesAndTailColor(plain, coloredDocument(plain, request, colors));
  }

  void aShownTextThatIsNotTheDocumentsGivesNone() {
    const TextRequest request{.name = "a.ex", .contentType = "text/plain"};
    auto plain = made("alpha beta\ngamma delta\n", request);
    plain.shownText = std::make_shared<const std::string>("alpha beta\n");
    const std::array colors{formats::ColorSpan{.begin = 0, .end = 5, .role = StyleRole::Keyword}};
    TEST_CHECK(!coloredDocument(plain, request, colors).has_value());
  }
} // namespace

int main() {
  tabsAreExpandedAndMappedBack();
  aTextAtTheByteLimitWithAControlCharacterKeepsItsLines();
  aTextPastTheByteLimitKeepsItsLines();
  aLeadingByteOrderMarkDoesNotShiftTheCut();
  aShownTextThatIsNotTheDocumentsGivesNone();
  missingHighlighterGivesNone();
  if (batIsInstalled()) {
    unknownLanguageGetsColors();
    tabsAndCarriageReturnsKeepTheirPlaces();
    sourcePresentationIsColoredToo();
    nothingToColorGivesNone();
  } else {
    std::println("highlighter-colors: bat is not installed here, its rows are not checked");
  }
  std::println("highlighter-colors: all checks passed");
  return 0;
}
