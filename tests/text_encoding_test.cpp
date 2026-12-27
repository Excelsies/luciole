#include "fs/user_file_save.h"
#include "imaging/text_document_loader.h"
#include "imaging/text_encoding.h"
#include "test_check.h"

#include <print>
#include <string>
#include <string_view>
#include <utility>

// UTF-16 and UTF-32 text read as text, and what is never taken for it.
namespace {
  using namespace luciole;
  using namespace std::string_literals;
  using State = TextDocumentState;

  TextDocument made(std::string bytes, std::string_view name, bool truncated = false) {
    return textDocument(
        UserFileContent{.bytes = std::move(bytes), .truncated = truncated, .identity = {}, .place = {}}, {.name = name}
    );
  }

  TextDocument madeTyped(std::string bytes, std::string_view name, std::string_view type) {
    return textDocument(
        UserFileContent{.bytes = std::move(bytes), .truncated = false, .identity = {}, .place = {}},
        {.name = name, .contentType = type}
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

  void testByteOrderMarks() {
    // "hi" and a line break, then a CJK character (U+4E2D) after it in the big-endian file.
    const auto le = made("\xFF\xFEh\0i\0\n\0"s, "notes.txt");
    TEST_CHECK(le.state == State::Shown && le.facts.encoding == TextEncoding::Utf16Le);
    TEST_CHECK(shownText(le) == "hi\n" && le.facts.lines == 1 && le.facts.bytes == 8);
    const auto be = made("\xFE\xFF\0h\x4E\x2D\0\n"s, "notes.txt");
    TEST_CHECK(be.state == State::Shown && be.facts.encoding == TextEncoding::Utf16Be);
    TEST_CHECK(shownText(be) == "h\xE4\xB8\xAD\n");
    const auto wideLe = made("\xFF\xFE\0\0h\0\0\0i\0\0\0"s, "notes.txt");
    TEST_CHECK(wideLe.state == State::Shown && wideLe.facts.encoding == TextEncoding::Utf32Le);
    TEST_CHECK(shownText(wideLe) == "hi\n");
    const auto wideBe = made("\0\0\xFE\xFF\0\0\0h\0\x01\xF6\x00"s, "notes.txt");
    TEST_CHECK(wideBe.state == State::Shown && wideBe.facts.encoding == TextEncoding::Utf32Be);
    TEST_CHECK(shownText(wideBe) == "h\xF0\x9F\x98\x80\n"); // U+1F600
    const auto utf8 = made("plain\n", "notes.txt");
    TEST_CHECK(utf8.facts.encoding == TextEncoding::Utf8);
  }

  void testWithoutMarks() {
    // Latin-1 bytes with NULs after them are not UTF-16: the high bytes are not all zero.
    const auto notWide = made("caf\xE9\0\n\0"s, "notes.txt");
    TEST_CHECK(notWide.state == State::NotText && notWide.facts.encoding == TextEncoding::Utf8);
    const auto latin = made("c\0a\0f\0\xE9\0\n\0"s, "notes.txt");
    TEST_CHECK(latin.state == State::Shown && latin.facts.encoding == TextEncoding::Utf16Le);
    TEST_CHECK(shownText(latin) == "caf\xC3\xA9\n");
    const auto be = made("\0a\0b\0\n"s, "notes.txt");
    TEST_CHECK(be.state == State::Shown && be.facts.encoding == TextEncoding::Utf16Be);
    TEST_CHECK(shownText(be) == "ab\n");
    // Cyrillic "ab" (U+0430, U+0431) as UTF-32 with no mark.
    const auto wide = made("\x30\x04\0\0\x31\x04\0\0"s, "notes.txt");
    TEST_CHECK(wide.state == State::Shown && wide.facts.encoding == TextEncoding::Utf32Le);
    TEST_CHECK(shownText(wide) == "\xD0\xB0\xD0\xB1\n");
    const auto wideBe = made("\0\0\0a\0\0\0b"s, "notes.txt");
    TEST_CHECK(wideBe.state == State::Shown && wideBe.facts.encoding == TextEncoding::Utf32Be);
    // The same bytes under a name of a picture are not read as text.
    TEST_CHECK(made("a\0b\0"s, "photo.png").state == State::NotText);
  }

  void testNeverTakenForText() {
    // Zeros, a control character in every unit, a lone surrogate and a value past Unicode are bytes, not text.
    TEST_CHECK(made(std::string(64, '\0'), "blob").state == State::NotText);
    TEST_CHECK(made("\x01\0\x02\0\x03\0\x04\0"s, "blob").state == State::NotText);
    // With a mark the encoding is known: a stray unit is U+FFFD and an odd last byte is dropped, as for UTF-8.
    const auto lone = made("\xFF\xFE\x3D\xD8x\0"s, "notes.txt");
    TEST_CHECK(lone.state == State::Shown && lone.facts.encoding == TextEncoding::Utf16Le);
    TEST_CHECK(shownText(lone) == "\xEF\xBF\xBDx\n");
    const auto pastUnicode = made("\0\0\xFE\xFF\x00\x11\x00\x00"s, "notes.txt");
    TEST_CHECK(pastUnicode.state == State::Shown && shownText(pastUnicode) == "\xEF\xBF\xBD\n");
    const auto endsInPair = made("\xFF\xFEh\0\x3D\xD8"s, "notes.txt");
    TEST_CHECK(endsInPair.state == State::Shown && shownText(endsInPair) == "h\xEF\xBF\xBD\n");
    TEST_CHECK(shownText(made("\xFF\xFEh\0i"s, "notes.txt")) == "h\n");
    // Without one the bytes must be perfect to be taken for text.
    TEST_CHECK(!wideTextToUtf8("h\0\x3D\xD8"s, {TextEncoding::Utf16Le, 0}, false));
    TEST_CHECK(wideTextToUtf8("\xFF\xFEh\0\x3D\xD8"s, {TextEncoding::Utf16Le, 2}, false));
  }

  // With a mark, a file whose units are mostly invalid is not text: random bytes read as UTF-16 hold about one lone
  // surrogate in thirty units, which a few stray units in a long text do not approach.
  void testMarkedBytesAreNotText() {
    const auto marked = [](int units, int every) {
      std::string bytes = "\xFF\xFE";
      for (int i = 0; i < units; ++i) {
        bytes += every > 0 && i % every == every - 1 ? std::string("\x00\xDC", 2) : "A\0"s;
      }
      return bytes;
    };
    // 5 stray units in 1000 are damage in a text; 100 in 1000 (one in ten) are not text.
    const auto damaged = made(marked(1000, 200), "notes.txt");
    TEST_CHECK(damaged.state == State::Shown && damaged.facts.encoding == TextEncoding::Utf16Le);
    TEST_CHECK(made(marked(1000, 10), "notes.txt").state == State::NotText);
    TEST_CHECK(made(marked(1000, 10), "blob").state == State::NotText);
    // The bound is one stray unit in sixty-four, and one unit is always allowed.
    TEST_CHECK(made(marked(640, 40), "notes.txt").state == State::NotText);
    TEST_CHECK(made(marked(640, 64), "notes.txt").state == State::Shown);
  }

  // Valid text is text whatever the name says: a name that means sound or video does not make it a hex dump.
  void testTextUnderABinaryName() {
    for (const std::string_view name : {"a.sf", "todo.caf", "notes.mp4", "pic.png", "x.zip"}) {
      const auto document = made("plain words, nothing more\nand a second line\n", name);
      TEST_CHECK(
          document.state == State::Shown && shownText(document) == "plain words, nothing more\nand a second line\n"
      );
    }
    TEST_CHECK(made("\x01\x02\x03\x04\x05\x06\x07\x08"s, "a.sf").state == State::NotText);
    TEST_CHECK(made("text with a\0hidden zero"s, "a.sf").state == State::NotText);
  }

  // The system's own type that says a picture, sound or archive keeps text bytes a hex dump, under any name.
  void testBinaryTypesKeepTheHexDump() {
    for (const std::string_view type : {"image/png", "audio/flac", "application/zip"}) {
      const auto document = madeTyped("plain words, nothing more\n", "a.sf", type);
      TEST_CHECK(document.state == State::NotText);
    }
  }

  void testCutReads() {
    // The read ended inside a unit: the whole units before it are the text, and the file goes on.
    const auto unit = made("\xFF\xFEh\0i\0\n"s, "notes.txt", true);
    TEST_CHECK(unit.state == State::Cut && shownText(unit) == "hi\n" && unit.facts.cut);
    // ... or between the halves of a surrogate pair (U+1F600 is D83D DE00).
    const auto pair = made("\xFF\xFEh\0\x3D\xD8"s, "notes.txt", true);
    TEST_CHECK(pair.state == State::Cut && shownText(pair) == "h\n");
    const auto whole = made("\xFF\xFEh\0\x3D\xD8\x00\xDE"s, "notes.txt", true);
    TEST_CHECK(whole.state == State::Cut && shownText(whole) == "h\xF0\x9F\x98\x80\n");
  }

  void testPrivateKeysStayRefused() {
    const std::string key = "-----BEGIN PRIVATE KEY-----\nabc\n-----END PRIVATE KEY-----\n";
    std::string wide = "\xFF\xFE";
    for (const char c : key) {
      wide += c;
      wide += '\0';
    }
    const auto refused = made(wide, "notes.txt");
    TEST_CHECK(refused.state == State::PrivateKey && refused.document == nullptr);
  }

  // A NUL unit is not text: the conversion must not stop there and call what came before the whole file.
  void testNulUnits() {
    TEST_CHECK(
        made(
            "\xFF\xFE"
            "a\0\0\0b\0"s,
            "notes.txt"
        )
            .state
        == State::NotText
    );
    TEST_CHECK(
        made(
            "\xFF\xFE\0\0"
            "a\0\0\0\0\0\0\0b\0\0\0"s,
            "notes.txt"
        )
            .state
        == State::NotText
    );
    TEST_CHECK(
        made(
            "\xFF\xFE"
            "a\0\0\0b\0"s,
            "notes.txt"
        )
            .facts.encoding
        == TextEncoding::Utf8
    );
    const auto wide = detectWideText(
        "\xFF\xFE"
        "a\0\0\0b\0"s
    );
    TEST_CHECK(
        wide
        && !wideTextToUtf8(
            "\xFF\xFE"
            "a\0\0\0b\0"s,
            *wide, false
        )
    );
    // A mark and nothing after it is an empty text.
    const auto empty = made("\xFF\xFE"s, "notes.txt");
    TEST_CHECK(empty.state == State::Shown && empty.facts.encoding == TextEncoding::Utf16Le && empty.facts.lines == 0);
    // Valid for the first 4,096 bytes, binary after them.
    std::string long16;
    for (int i = 0; i < 2048; ++i) {
      long16 += "a\0"s;
    }
    TEST_CHECK(made(long16, "notes.txt").state == State::Shown);
    TEST_CHECK(made(long16 + "\0\0b\0"s, "notes.txt").state == State::NotText);
    TEST_CHECK(made(long16 + "\x3D\xD8x\0"s, "notes.txt").state == State::NotText);
  }

  // Wide text that cannot be converted is still checked for a private key before any hex is shown.
  void testDamagedKeyIsRefused() {
    const std::string key = "-----BEGIN PRIVATE KEY-----\nabc\n-----END PRIVATE KEY-----\n";
    std::string wide = "\xFF\xFE";
    for (const char c : key) {
      wide += c;
      wide += '\0';
    }
    TEST_CHECK(made(wide + "\x3D\xD8x\0"s, "notes.txt").state == State::PrivateKey);
    TEST_CHECK(made(wide + "\0\0b\0"s, "notes.txt").state == State::PrivateKey);
  }

  // A few bytes that happen to fit the shape are not text.
  void testMinimumUnits() {
    TEST_CHECK(!detectWideText("\x01\0\0\0"s));
    TEST_CHECK(made("\x01\0\0\0"s, "notes.txt").facts.encoding == TextEncoding::Utf8);
    TEST_CHECK(!detectWideText("a\0\0\0"s));
    TEST_CHECK(detectWideText("a\0\0\0b\0\0\0"s));
  }

  void testDetection() {
    TEST_CHECK(!detectWideText("plain text"));
    TEST_CHECK(!detectWideText(""));
    TEST_CHECK(!detectWideText("\xFF"));
    const auto mark = detectWideText("\xFF\xFE\0\0"s);
    TEST_CHECK(mark && mark->encoding == TextEncoding::Utf32Le && mark->markBytes == 4);
    const auto sixteen = detectWideText("\xFF\xFEh\0"s);
    TEST_CHECK(sixteen && sixteen->encoding == TextEncoding::Utf16Le && sixteen->markBytes == 2);
    const auto bare = detectWideText("h\0i\0"s);
    TEST_CHECK(bare && bare->markBytes == 0);
    TEST_CHECK(textEncodingName(TextEncoding::Utf16Be) == "UTF-16 BE");
    TEST_CHECK(textEncodingName(TextEncoding::Utf32Le) == "UTF-32 LE");
    TEST_CHECK(textEncodingName(TextEncoding::Utf8) == "UTF-8");
  }
} // namespace

int main() {
  testByteOrderMarks();
  testWithoutMarks();
  testNeverTakenForText();
  testMarkedBytesAreNotText();
  testTextUnderABinaryName();
  testBinaryTypesKeepTheHexDump();
  testCutReads();
  testPrivateKeysStayRefused();
  testNulUnits();
  testDamagedKeyIsRefused();
  testMinimumUnits();
  testDetection();
  std::println("text-encoding: all checks passed");
  return 0;
}
