#include "formats/styled_text.h"
#include "i18n/i18n.h"
#include "test_check.h"
#include "thumbnails/highlighter_colors.h"
#include "thumbnails/preview_text.h"

#include <array>
#include <optional>
#include <print>
#include <string>
#include <string_view>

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
    TEST_CHECK(!notText.shown && !notText.error && notText.message == i18n::tr("preview.text.not-text"));
    TEST_CHECK(notText.message == "This file is not text in any encoding the preview reads.");
    const auto unknown = previewText("text\0binary\x01\x02\xFF end"s, false, "blob", "application/octet-stream");
    TEST_CHECK(!unknown.shown && unknown.message.empty());
    const auto key =
        previewText("-----BEGIN RSA PRIVATE KEY-----\nAAAA\n-----END RSA PRIVATE KEY-----\n", false, "k", "text/plain");
    TEST_CHECK(!key.shown && key.message == i18n::tr("preview.private-key.file-not-shown"));
    const auto container = previewText("\x30\x82\x01\x02\x03", false, "k.p12", "application/x-pkcs12");
    TEST_CHECK(!container.shown && container.message == i18n::tr("preview.private-key.container-not-shown"));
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
} // namespace

int main() {
  legacyEncodingIsText();
  tabsAreFourSpacesAndSpansFollow();
  finalNewlineIsKept();
  wideLinesEndInAnEllipsis();
  excerptKeepsTheWidgetLimits();
  emptyAndSentences();
  slotTable();
  std::println("preview-text: all checks passed");
  return 0;
}
