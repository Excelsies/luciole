#include "formats/styled_text.h"
#include "i18n/i18n.h"
#include "test_check.h"
#include "thumbnails/highlighter_colors.h"
#include "thumbnails/preview_text.h"

#include <array>
#include <chrono>
#include <expected>
#include <gio/gio.h>
#include <memory>
#include <optional>
#include <print>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

// The pane's text and colors made by the text engine, and the table between style roles and the pane's color slots.
namespace {
  using namespace luciole;
  using namespace std::string_literals;
  using formats::StyleRole;

  std::string sliceOf(const PreviewText& made, std::size_t index) {
    const auto& span = made.highlights->at(index);
    return made.text.substr(span.begin, span.end - span.begin);
  }

  void legacyEncodingIsText() {
    // "café “quoted” € 5" in Windows-1252, twice over.
    const auto made =
        previewText("caf\xE9 \x93quoted\x94 \x80 5\ncaf\xE9 \x93quoted\x94 \x80 5\n", false, "notes.txt", "text/plain");
    TEST_CHECK(made.shown && !made.error);
    TEST_CHECK(made.text == "café “quoted” € 5\ncafé “quoted” € 5\n");
    TEST_CHECK(made.message.empty());
    const auto wide = previewText(
        "\xFF\xFE"
        "h\0i\0\n\0"s,
        false, "wide.txt", "text/plain"
    );
    TEST_CHECK(wide.shown && wide.text == "hi\n");
  }

  void tabsAreFourSpacesAndSpansFollow() {
    const auto made = previewText("\tint x; // note\n", false, "a.cpp", "text/x-c++src");
    TEST_CHECK(made.text == "    int x; // note\n");
    TEST_CHECK(made.highlights != nullptr);
    TEST_CHECK(sliceOf(made, 0) == "int");
    TEST_CHECK(made.highlights->front().begin == 4);
    TEST_CHECK(sliceOf(made, made.highlights->size() - 1) == "// note");
    TEST_CHECK(made.highlights->front().color == 4 && made.highlights->back().color == 0);
  }

  void finalNewlineIsKept() {
    TEST_CHECK(previewText("one\ntwo", false, "a.txt", "text/plain").text == "one\ntwo");
    TEST_CHECK(previewText("one\ntwo\n", false, "a.txt", "text/plain").text == "one\ntwo\n");
    TEST_CHECK(previewText("one\r\ntwo\r\n", false, "a.txt", "text/plain").text == "one\ntwo\n");
  }

  void wideLinesEndInAnEllipsis() {
    const auto made = previewText(std::string(300, 'x') + "\nnext\n", false, "a.txt", "text/plain");
    TEST_CHECK(made.text == std::string(240, 'x') + "…\nnext\n");
    TEST_CHECK(made.message == i18n::tr("preview.status.truncated"));
  }

  void excerptKeepsTheWidgetLimits() {
    std::string many;
    for (int i = 0; i < 300; ++i) {
      many += "l\n";
    }
    const auto lines = previewText(many, false, "a.txt", "text/plain");
    TEST_CHECK(std::ranges::count(lines.text, '\n') == 200);
    TEST_CHECK(lines.message == i18n::tr("preview.status.truncated"));
    const auto bytes = previewText(std::string(20000, 'y'), false, "a.txt", "text/plain");
    TEST_CHECK(bytes.text.size() <= 8192 + 4 && bytes.message == i18n::tr("preview.status.truncated"));
    const auto readCut = previewText("short\n", true, "a.txt", "text/plain");
    TEST_CHECK(readCut.message == i18n::tr("preview.status.truncated") && readCut.text == "short\n");
  }

  void emptyAndSentences() {
    const auto empty = previewText("", false, "a.txt", "text/plain");
    TEST_CHECK(empty.shown && empty.text.empty() && empty.message == i18n::tr("preview.status.empty"));
    const auto bom = previewText("\xEF\xBB\xBF", false, "a.txt", "text/plain");
    TEST_CHECK(bom.shown && bom.message == i18n::tr("preview.status.empty"));
    const auto notText = previewText("text\0binary\x01\x02\xFF end"s, false, "a.txt", "text/plain");
    // Upstream's own sentence, as its pane showed it for a text-typed file it could not read.
    TEST_CHECK(!notText.shown && !notText.error && notText.message == "Not UTF-8 text");
    const auto unknown = previewText("text\0binary\x01\x02\xFF end"s, false, "blob", "application/octet-stream");
    TEST_CHECK(!unknown.shown && unknown.message.empty());
    const auto key =
        previewText("-----BEGIN RSA PRIVATE KEY-----\nAAAA\n-----END RSA PRIVATE KEY-----\n", false, "k", "text/plain");
    // The sentence is the page's text and the badge a short label, so a narrow pane shows the sentence whole.
    TEST_CHECK(!key.shown && key.text == i18n::tr("preview.private-key.file-not-shown"));
    TEST_CHECK(key.message == i18n::tr("preview.badge.private-key"));
    const auto container = previewText("\x30\x82\x01\x02\x03", false, "k.p12", "application/x-pkcs12");
    TEST_CHECK(!container.shown && container.text == i18n::tr("preview.private-key.container-not-shown"));
    TEST_CHECK(container.message == i18n::tr("preview.badge.not-text"));
  }

  // A document no encoding reads, such as one the engine reports for a chosen encoding, is a refusal, not a throw.
  void aDocumentOutsideItsEncodingIsRefused() {
    auto outside = std::make_shared<TextDocument>();
    outside->state = TextDocumentState::NotInEncoding;
    const auto typed = previewTextOf(outside, "a.txt", "text/plain");
    TEST_CHECK(!typed.shown && !typed.error && typed.message == "Not UTF-8 text");
    const auto untyped = previewTextOf(outside, "blob", "application/octet-stream");
    TEST_CHECK(!untyped.shown && !untyped.error && untyped.message.empty());
  }

  // A read that failed or met a changed file says why in the page and names the problem in the badge.
  void aFailedOrChangedReadSaysWhy() {
    auto failed = std::make_shared<TextDocument>();
    failed->state = TextDocumentState::Unreadable;
    failed->message = "Permission denied";
    const auto unreadable = previewTextOf(failed, "a.txt", "text/plain");
    TEST_CHECK(!unreadable.shown && unreadable.error);
    TEST_CHECK(unreadable.text == i18n::tr("preview.text.read-failed", "reason", "Permission denied"));
    TEST_CHECK(unreadable.message == i18n::tr("preview.status.read-error"));
    auto changed = std::make_shared<TextDocument>();
    changed->state = TextDocumentState::Changed;
    const auto moved = previewTextOf(changed, "a.txt", "text/plain");
    TEST_CHECK(!moved.shown && !moved.error);
    TEST_CHECK(
        moved.text == i18n::tr("preview.text.changed") && moved.message == i18n::tr("preview.status.file-changed")
    );
  }

  // The engine reports a broken invariant by throwing. These stand in for it where the pane's workers call it.
  TextDocument throwingEngine(std::expected<UserFileContent, FileError>, const TextRequest&) {
    throw std::logic_error("a broken engine invariant");
  }

  std::vector<formats::ColorSpan> throwingColors(const TextDocument&, std::string_view, GCancellable*) {
    throw std::logic_error("a broken engine invariant");
  }

  // An engine error in a worker's answer is answered with the failure, never thrown: through previewText for the
  // pane's text, and through the highlight worker, where an uncaught exception would end the process.
  void anEngineErrorGivesTheFailureInsteadOfThrowing() {
    const auto made = previewText("a line\n", false, "a.txt", "text/plain", throwingEngine);
    TEST_CHECK(made.error && !made.shown);
    TEST_CHECK(made.text == i18n::tr("preview.load.failed"));
    TEST_CHECK(made.message == i18n::tr("preview.status.read-error"));
    TEST_CHECK(made.highlights == nullptr && made.recolor == nullptr);
    const TextRequest request{
        .name = "a.ex", .contentType = "text/plain", .presentation = TextPresentation::Source, .limits = {}
    };
    const auto document = std::make_shared<const TextDocument>(textDocument(
        UserFileContent{.bytes = "defmodule A do\nend\n", .truncated = false, .identity = {}, .place = {}}, request
    ));
    bool answered = false;
    bool noColors = false;
    startPreviewHighlighter(
        document, "a.ex", nullptr,
        [&](const auto& spans) {
          answered = true;
          noColors = spans == nullptr;
        },
        throwingColors
    );
    for (int round = 0; round < 5000 && !answered; ++round) {
      while (g_main_context_iteration(nullptr, FALSE) != FALSE) {
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    TEST_CHECK(answered && noColors);
  }

  // The label's limit counts a tab as four spaces, as upstream's pane did.
  void tabsCountAsFourSpacesAgainstTheByteLimit() {
    std::string bytes;
    while (bytes.size() < 30000) {
      bytes += std::string(40, '\t') + "x\n"; // 42 bytes, 161 in the label
    }
    const auto made = previewText(bytes, false, "a.txt", "text/plain");
    TEST_CHECK(made.shown && made.message == i18n::tr("preview.status.truncated"));
    TEST_CHECK(made.text.size() >= 8192 && made.text.size() < 8192 + 161);
    TEST_CHECK(made.text.ends_with("x\n"));
  }

  void slotTable() {
    // The pane's slot for each role, as the design tables it; roles drawn in the text color have none.
    struct Row {
      StyleRole role;
      std::optional<unsigned> slot;
    };
    constexpr std::array rows{
        Row{StyleRole::Keyword, 4},
        Row{StyleRole::Key, 4},
        Row{StyleRole::DiffHeader, 4},
        Row{StyleRole::Heading, 4},
        Row{StyleRole::Number, 3},
        Row{StyleRole::Literal, 3},
        Row{StyleRole::Tag, 3},
        Row{StyleRole::Hunk, 3},
        Row{StyleRole::Link, 3},
        Row{StyleRole::String, 2},
        Row{StyleRole::Attribute, 2},
        Row{StyleRole::Addition, 2},
        Row{StyleRole::Comment, 0},
        Row{StyleRole::Punctuation, 0},
        Row{StyleRole::Quote, 0},
        Row{StyleRole::Removal, 1},
        Row{StyleRole::Plain, std::nullopt},
        Row{StyleRole::Emphasis, std::nullopt},
        Row{StyleRole::Strong, std::nullopt},
        Row{StyleRole::InlineCode, std::nullopt},
    };
    TEST_CHECK(rows.size() == formats::kStyleRoleCount);
    for (const auto& row : rows) {
      TEST_CHECK(highlighterSlot(row.role) == row.slot);
    }
    constexpr std::array<StyleRole, 8> back{
        StyleRole::Comment, StyleRole::Removal, StyleRole::String,    StyleRole::Number,
        StyleRole::Keyword, StyleRole::Keyword, StyleRole::Attribute, StyleRole::Plain,
    };
    for (unsigned slot = 0; slot < back.size(); ++slot) {
      TEST_CHECK(highlighterRole(slot) == back[slot]);
    }
    bool threw = false;
    try {
      static_cast<void>(highlighterRole(8));
    } catch (const std::out_of_range&) {
      threw = true;
    }
    TEST_CHECK(threw);
  }

  // The pane's excerpt of a file of unknown language that has control characters and runs past 8 KiB keeps the colors
  // of its tail: the colored text is the shown one.
  void aCutTextWithControlCharactersKeepsTheColorsOfItsTail() {
    std::string bytes;
    for (int line = 0; bytes.size() < 20000; ++line) {
      bytes += "word \x1B word " + std::string(80, 'x') + " " + std::to_string(line) + "\n";
    }
    const auto made = previewText(bytes, false, "a.ex", "text/plain");
    TEST_CHECK(made.shown && made.recolor != nullptr);
    TEST_CHECK(made.recolor->shownText->starts_with(made.text)); // no tabs: the label is a prefix of the shown text
    const auto word = made.text.rfind("word", made.text.size() - 2);
    const std::array colors{formats::ColorSpan{.begin = word, .end = word + 4, .role = StyleRole::Keyword}};
    const auto spans = previewHighlights(*made.recolor, colors);
    TEST_CHECK(spans != nullptr && spans->size() == 1);
    if (spans != nullptr && !spans->empty()) {
      TEST_CHECK(made.text.substr(spans->front().begin, 4) == "word");
      TEST_CHECK(spans->front().begin == word); // the last line's word, not an earlier one
    }
  }
} // namespace

int main() {
  tabsCountAsFourSpacesAgainstTheByteLimit();
  aCutTextWithControlCharactersKeepsTheColorsOfItsTail();
  legacyEncodingIsText();
  tabsAreFourSpacesAndSpansFollow();
  finalNewlineIsKept();
  wideLinesEndInAnEllipsis();
  excerptKeepsTheWidgetLimits();
  emptyAndSentences();
  aDocumentOutsideItsEncodingIsRefused();
  aFailedOrChangedReadSaysWhy();
  anEngineErrorGivesTheFailureInsteadOfThrowing();
  slotTable();
  std::println("preview-text: all checks passed");
  return 0;
}
