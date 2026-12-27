#include "imaging/text_charset.h"
#include "imaging/text_document_loader.h"
#include "test_check.h"

#include <algorithm>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Text in a legacy encoding read as text, the encoding named in the facts, and an encoding chosen by the caller.
namespace {
  using namespace luciole;
  using namespace std::string_literals;
  using State = TextDocumentState;

  TextDocument made(
      std::string bytes, std::string_view name, std::string_view type = {}, std::string_view charset = {},
      bool truncated = false
  ) {
    return textDocument(
        UserFileContent{.bytes = std::move(bytes), .truncated = truncated, .identity = {}, .place = {}},
        {.name = name, .contentType = type, .charset = charset}
    );
  }

  std::string shownText(const TextDocument& document) {
    std::string out;
    for (const auto& block : document.document->blocks) {
      for (const auto& line : block.lines) {
        out += formats::joinedText(line);
        out += '\n';
      }
    }
    return out;
  }

  bool lists(const TextDocument& document, std::string_view charset) {
    return std::ranges::find(document.facts.charsets, charset) != document.facts.charsets.end();
  }

  // "café “quoted” € 5" in Windows-1252, twice over.
  const std::string kWindows1252 = "caf\xE9 \x93quoted\x94 \x80 5\ncaf\xE9 \x93quoted\x94 \x80 5\n";
  const std::string kWindows1252Text = "café “quoted” € 5\ncafé “quoted” € 5\n";

  void testLegacyTextIsShown() {
    const auto shown = made(kWindows1252, "notes.txt");
    TEST_CHECK(shown.state == State::Shown);
    TEST_CHECK(shown.facts.charset == "WINDOWS-1252");
    TEST_CHECK(shownText(shown) == kWindows1252Text);
    TEST_CHECK(lists(shown, "WINDOWS-1252"));
    TEST_CHECK(shown.facts.lines == 2);
    // A name that says nothing, and a type that allows text: the bytes are text all the same.
    const auto unnamed = made(kWindows1252, "notes");
    TEST_CHECK(unnamed.state == State::Shown && unnamed.facts.charset == "WINDOWS-1252");
    TEST_CHECK(shownText(unnamed) == kWindows1252Text);
    const auto typed = made(kWindows1252, "notes", "text/plain");
    TEST_CHECK(typed.state == State::Shown);
  }

  void testOtherKindsStayBytes() {
    // The type says a picture: bytes free of control characters are still not text.
    const auto picture = made(kWindows1252, "photo.jpg", "image/jpeg");
    TEST_CHECK(picture.state == State::NotText);
    TEST_CHECK(picture.facts.charset.empty() && picture.facts.charsets.empty());
    std::string blob;
    for (int i = 0; i < 600; ++i) {
      blob += static_cast<char>(i % 256);
    }
    const auto binary = made(blob, "data.txt");
    TEST_CHECK(binary.state == State::NotText && binary.facts.charset.empty());
    const auto controls = made(
        "a\x01"
        "b \xE9"s,
        "data.txt"
    );
    TEST_CHECK(controls.state == State::NotText);
  }

  void testUnicodeFormsAndUtf8() {
    const auto utf8 = made("caf\xC3\xA9\n", "notes.txt");
    TEST_CHECK(utf8.state == State::Shown && utf8.facts.charset == "UTF-8");
    TEST_CHECK(utf8.facts.charsets == std::vector<std::string>{"UTF-8"});
    const auto wide = made("\xFF\xFEh\0i\0\n\0"s, "notes.txt");
    TEST_CHECK(wide.state == State::Shown && wide.facts.charset == "UTF-16LE");
    TEST_CHECK(wide.facts.encoding == TextEncoding::Utf16Le);
    TEST_CHECK(wide.facts.charsets == std::vector<std::string>{"UTF-16LE"});
    const auto empty = made({}, "empty.txt");
    TEST_CHECK(empty.state == State::Shown && empty.facts.charset == "UTF-8" && isEmptyText(empty.facts));
  }

  void testChosenEncoding() {
    const auto latin = made(kWindows1252, "notes.txt", {}, "ISO-8859-1");
    // The same bytes read as ISO-8859-1 hold control characters in place of the quotes, so the text differs.
    TEST_CHECK(latin.state == State::Shown && latin.facts.charset == "ISO-8859-1");
    TEST_CHECK(shownText(latin) != kWindows1252Text);
    const auto cyrillic = made(kWindows1252, "notes.txt", {}, "WINDOWS-1251");
    TEST_CHECK(cyrillic.state == State::Shown && cyrillic.facts.charset == "WINDOWS-1251");
    TEST_CHECK(lists(cyrillic, "WINDOWS-1252")); // the candidates stay those of the bytes
    // An encoding the bytes cannot be read as says where they stop being it.
    const auto refused = made(kWindows1252, "notes.txt", {}, "UTF-8");
    TEST_CHECK(refused.state == State::NotInEncoding);
    TEST_CHECK(refused.message == "This file is not valid UTF-8 text: it stops being UTF-8 at byte 4.");
    TEST_CHECK(refused.facts.charset == "UTF-8" && lists(refused, "WINDOWS-1252"));
    const auto jis = made("caf\xE9 ok\n", "notes.txt", {}, "SHIFT_JIS");
    TEST_CHECK(jis.state == State::NotInEncoding && jis.message.contains("Shift_JIS"));
    const auto unknown = made("abc\n", "notes.txt", {}, "NO-SUCH-CHARSET");
    TEST_CHECK(unknown.state == State::NotInEncoding && !unknown.message.empty());
    // UTF-8 chosen for UTF-8 bytes is the reading it has anyway.
    const auto same = made("caf\xC3\xA9\n", "notes.txt", {}, "UTF-8");
    TEST_CHECK(same.state == State::Shown && shownText(same) == "caf\xC3\xA9\n");
  }

  // UTF-16 text read as a legacy encoding is NUL bytes between the characters: a key in it is still refused.
  void testWideKeyIsRefusedWhateverIsChosen() {
    const std::string key = "-----BEGIN PRIVATE KEY-----\nabc\n-----END PRIVATE KEY-----\n";
    std::string wide;
    for (const char c : key) {
      wide += c;
      wide += '\0';
    }
    TEST_CHECK(made(wide, "notes.txt").state == State::PrivateKey);
    for (const auto* charset : {"WINDOWS-1252", "ISO-8859-1", "KOI8-R", "UTF-8"}) {
      const auto refused = made(wide, "notes.txt", {}, charset);
      TEST_CHECK(refused.state == State::PrivateKey);
      TEST_CHECK(refused.document == nullptr);
    }
  }

  // A chosen encoding that gives bytes keeps the choice open: the facts still name the encoding and its candidates.
  void testChosenEncodingGivingBytesKeepsTheChoice() {
    const auto bytes = "c\0a\0f\0\xE9\0\n\0"s; // UTF-16 LE without a mark
    const auto shown = made(bytes, "notes.txt");
    TEST_CHECK(shown.state == State::Shown && shown.facts.charsets == std::vector<std::string>{"UTF-16LE"});
    const auto hex = made(bytes, "notes.txt", {}, "WINDOWS-1252");
    TEST_CHECK(hex.state == State::NotText);
    TEST_CHECK(hex.facts.charset == "WINDOWS-1252" && hex.facts.charsets == std::vector<std::string>{"UTF-16LE"});
  }

  // Seven-bit ISO-2022-JP text opens as ISO-2022-JP when the build has a detector, UTF-8 second; colored terminal
  // output with escapes stays UTF-8 in either build.
  void testEscapesDefault() {
    const std::string jis = "\x1b$B$3$s$K$A$O\x1b(B\n";
    const auto log = made("\x1b[31mred\x1b[0m text\n", "build.log");
    TEST_CHECK(log.state == State::Shown && log.facts.charset == "UTF-8");
    TEST_CHECK(log.facts.charsets == std::vector<std::string>{"UTF-8"});
    const auto raw = made(jis, "jis.txt", {}, "UTF-8");
    TEST_CHECK(raw.state == State::Shown && shownText(raw).contains("$B$3$s$K$A$O"));
    if (!charsetDetectionAvailable()) {
      return;
    }
    const auto shown = made(jis, "jis.txt");
    TEST_CHECK(shown.state == State::Shown && shown.facts.charset == "ISO-2022-JP");
    TEST_CHECK(shownText(shown) == "こんにちは\n");
    TEST_CHECK((shown.facts.charsets == std::vector<std::string>{"ISO-2022-JP", "UTF-8"}));
  }

  // Seven-bit ISO-2022-KR starts with "ESC $ ) C" and shifts with SO and SI, which are control bytes: the file is not
  // offered as ISO-2022-KR and opens as raw UTF-8 text, shift bytes and all; choosing ISO-2022-KR reads it.
  void testIso2022Kr() {
    const std::string kr = "\x1b$)C\x0e@L0M@:\x0f 1\n";
    const auto raw = made(kr, "kr.txt");
    TEST_CHECK(raw.state == State::Shown && raw.facts.charset == "UTF-8" && raw.facts.charsets.empty());
    TEST_CHECK(shownText(raw) == "\u241B$)C\u240E@L0M@:\u240F 1\n");
    const auto chosen = made(kr, "kr.txt", {}, "ISO-2022-KR");
    TEST_CHECK(chosen.state == State::Shown && chosen.facts.charset == "ISO-2022-KR");
    TEST_CHECK(shownText(chosen) == "이것은 1\n");
  }

  void testCutRead() {
    // Shift_JIS text cut after the lead byte of its last character.
    const std::string line = "\x93\xFA\x96\x7B\x8C\xEA\x82\xCC\x83\x65\x83\x4C\x83\x58\x83\x67\n";
    const auto cut = made(line + line + std::string("\x83"), "notes.txt", {}, "SHIFT_JIS", true);
    TEST_CHECK(cut.state == State::Cut);
    TEST_CHECK(shownText(cut) == "日本語のテキスト\n日本語のテキスト\n");
  }
} // namespace

int main() {
  testWideKeyIsRefusedWhateverIsChosen();
  testChosenEncodingGivingBytesKeepsTheChoice();
  testLegacyTextIsShown();
  testOtherKindsStayBytes();
  testUnicodeFormsAndUtf8();
  testChosenEncoding();
  testEscapesDefault();
  testCutRead();
  testIso2022Kr();
  return 0;
}
