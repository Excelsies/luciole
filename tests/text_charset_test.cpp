#include "imaging/text_charset.h"
#include "test_check.h"

#include <algorithm>
#include <print>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Which encodings a buffer of bytes can be read as, and what it reads as in each. The bytes are written out, not
// converted by the code under test.
namespace {
  using namespace luciole;
  using namespace std::string_literals;

  struct Sample {
    std::string_view label;
    std::string_view charset; // the encoding the bytes are in
    std::string bytes;
    std::string_view text; // what they say, in UTF-8
  };

  // Each text is written twice over: detection wants a few lines, not a word.
  std::vector<std::string> candidatesOf(std::string_view bytes, bool cut) {
    auto names = charsetCandidates(bytes, cut);
    TEST_CHECK(names.has_value());
    return *std::move(names);
  }

  std::string twice(std::string_view part) { return std::string(part) + "\n" + std::string(part) + "\n"; }

  const std::vector<Sample>& samples() {
    static const std::vector<Sample> list{
        {"Windows-1252", "WINDOWS-1252", twice("caf\xE9 \x93quoted\x94 \x80 5"), "café “quoted” € 5"},
        {"ISO-8859-1", "ISO-8859-1",
         twice(
             "Stra\xDF"
             "e f\xFChrt \xFC"
             "ber die Br\xFC"
             "cke"
         ),
         "Straße führt über die Brücke"},
        {"ISO-8859-15", "ISO-8859-15",
         twice(
             "\xA4 \xBD"
             "uvre"
         ),
         "€ œuvre"},
        {"Windows-1251", "WINDOWS-1251", twice("\xCF\xF0\xE8\xE2\xE5\xF2, \xEC\xE8\xF0!"), "Привет, мир!"},
        {"KOI8-R", "KOI8-R", twice("\xF0\xD2\xC9\xD7\xC5\xD4, \xCD\xC9\xD2!"), "Привет, мир!"},
        {"Shift_JIS", "SHIFT_JIS", twice("\x93\xFA\x96\x7B\x8C\xEA\x82\xCC\x83\x65\x83\x4C\x83\x58\x83\x67"),
         "日本語のテキスト"},
        {"EUC-JP", "EUC-JP", twice("\xC6\xFC\xCB\xDC\xB8\xEC\xA4\xCE\xA5\xC6\xA5\xAD\xA5\xB9\xA5\xC8"),
         "日本語のテキスト"},
        {"GBK", "GBK", twice("\xD6\xD0\xCE\xC4\xCE\xC4\xB1\xBE"), "中文文本"},
        {"GB18030", "GB18030", twice("\xD6\xD0\xCE\xC4\x90\x30\x81\x30"), "中文\xF0\x90\x80\x80"},
        {"Big5", "BIG5", twice("\xA4\xA4\xA4\xE5\xA4\xE5\xA5\xBB"), "中文文本"},
        {"EUC-KR", "EUC-KR", twice("\xC7\xD1\xB1\xB9\xBE\xEE"), "한국어"},
    };
    return list;
  }

  std::string twiceText(std::string_view text) { return twice(text); }

  std::size_t indexOf(const std::vector<std::string>& names, std::string_view name) {
    const auto at = std::ranges::find(names, name);
    return static_cast<std::size_t>(at - names.begin());
  }

  void testLegacyEncodings() {
    for (const auto& sample : samples()) {
      const auto names = candidatesOf(sample.bytes, false);
      const auto at = indexOf(names, sample.charset);
      std::println(
          "{}: {} candidates, the right one at {}: {}", sample.label, names.size(),
          at < names.size() ? std::to_string(at) : "none",
          std::ranges::fold_left(
              names, std::string(),
              [](std::string joined, const std::string& name) { return joined.empty() ? name : joined + " " + name; }
          )
      );
      TEST_CHECK(names.size() <= kMaxCharsetCandidates);
      // The right encoding is listed, or an earlier one that reads the bytes to the same text stands for it.
      const auto decoded = decodeCharset(sample.bytes, sample.charset, false);
      TEST_CHECK(decoded.has_value());
      TEST_CHECK(*decoded == twiceText(sample.text));
      bool listed = at < names.size();
      for (std::size_t i = 0; i < names.size() && !listed; ++i) {
        listed = decodeCharset(sample.bytes, names[i], false) == decoded;
      }
      TEST_CHECK(listed);
    }
  }

  // No two candidates read the bytes to the same text.
  void testCandidatesReadDifferently() {
    for (const auto& bytes :
         {"caf\xE9\n"s, "caf\xE9 \xA4 \xBD\n"s, "\xC4\xD6\xDC\xDF \xE4\xF6\xFC\n"s, samples()[3].bytes,
          samples()[5].bytes}) {
      const auto names = candidatesOf(bytes, false);
      TEST_CHECK(!names.empty());
      std::vector<std::string> texts;
      for (const auto& name : names) {
        const auto text = decodeCharset(bytes, name, false);
        TEST_CHECK(text.has_value());
        TEST_CHECK(std::ranges::find(texts, *text) == texts.end());
        texts.push_back(*text);
      }
    }
    // Many encodings read an e with an acute the same: of all of them one is listed.
    const auto names = candidatesOf("caf\xE9\n"s, false);
    const auto cafe = std::ranges::count_if(names, [](const std::string& name) {
      return decodeCharset("caf\xE9\n"s, name, false) == std::string("caf\xC3\xA9\n");
    });
    TEST_CHECK(cafe == 1);
    // A byte A4 is a currency sign in Windows-1252 and a euro sign in ISO-8859-15: both are listed.
    const auto euro = candidatesOf("5 \xA4\n"s, false);
    TEST_CHECK(euro.size() >= 2 && std::ranges::find(euro, "ISO-8859-15") != euro.end());
  }

  void testUtf8() {
    const auto plain = "plain ascii\n"s;
    TEST_CHECK(candidatesOf(plain, false) == std::vector<std::string>{"UTF-8"});
    const auto accents = "caf\xC3\xA9 \xE6\x97\xA5\n"s;
    TEST_CHECK(candidatesOf(accents, false) == std::vector<std::string>{"UTF-8"});
    const auto marked = "\xEF\xBB\xBF" + accents;
    TEST_CHECK(candidatesOf(marked, false) == std::vector<std::string>{"UTF-8"});
    const auto decoded = decodeCharset(accents, "UTF-8", false);
    TEST_CHECK(decoded && *decoded == accents);
    // Bytes that are not UTF-8 are an error to read as UTF-8, with the place said.
    const auto bad = decodeCharset("ok \xE9 end", "UTF-8", false);
    TEST_CHECK(!bad.has_value() && !bad.error().empty());
  }

  void testWideText() {
    const auto le = "\xFF\xFEh\0i\0\n\0"s;
    TEST_CHECK(candidatesOf(le, false) == std::vector<std::string>{"UTF-16LE"});
    const auto decodedLe = decodeCharset(le, "UTF-16LE", false);
    TEST_CHECK(decodedLe && *decodedLe == "hi\n");
    const auto be = "\xFE\xFF\0h\x4E\x2D\0\n"s;
    TEST_CHECK(candidatesOf(be, false) == std::vector<std::string>{"UTF-16BE"});
    const auto decodedBe = decodeCharset(be, "UTF-16BE", false);
    TEST_CHECK(decodedBe && *decodedBe == "h\xE4\xB8\xAD\n");
    // Without a mark, Latin text in UTF-16 is unambiguous.
    const auto bare = "c\0a\0f\0\xE9\0\n\0"s;
    TEST_CHECK(candidatesOf(bare, false) == std::vector<std::string>{"UTF-16LE"});
    const auto decodedBare = decodeCharset(bare, "UTF-16LE", false);
    TEST_CHECK(decodedBare && *decodedBare == "caf\xC3\xA9\n");
    const auto wide = "\0\0\xFE\xFF\0\0\0h\0\x01\xF6\x00"s;
    TEST_CHECK(candidatesOf(wide, false) == std::vector<std::string>{"UTF-32BE"});
    const auto decodedWide = decodeCharset(wide, "UTF-32BE", false);
    TEST_CHECK(decodedWide && *decodedWide == "h\xF0\x9F\x98\x80");
  }

  void testNotText() {
    std::string blob;
    for (int i = 0; i < 1024; ++i) {
      blob += static_cast<char>(i % 256);
    }
    TEST_CHECK(candidatesOf(blob, false).empty());
    TEST_CHECK(candidatesOf("\x01\x02 abc \xFF"s, false).empty());
    TEST_CHECK(candidatesOf("nul\0byte \xE9"s, false).empty());
    const auto empty = candidatesOf({}, false);
    TEST_CHECK(empty == std::vector<std::string>{"UTF-8"});
    const auto decodedEmpty = decodeCharset({}, "UTF-8", false);
    TEST_CHECK(decodedEmpty && decodedEmpty->empty());
  }

  void testCutInsideCharacter() {
    const auto& shiftJis = samples()[5];
    // The read stops after the lead byte of the last character.
    const auto cut = shiftJis.bytes.substr(0, shiftJis.bytes.size() - 2);
    const auto names = candidatesOf(cut, true);
    TEST_CHECK(indexOf(names, "SHIFT_JIS") < names.size());
    const auto decoded = decodeCharset(cut, "SHIFT_JIS", true);
    TEST_CHECK(decoded && *decoded == "日本語のテキスト\n日本語のテキス");
    // The same bytes, not cut, are damaged text.
    TEST_CHECK(!decodeCharset(cut, "SHIFT_JIS", false).has_value());
    // A UTF-8 text cut inside a character keeps its encoding.
    const auto utf8 = "caf\xC3"s;
    TEST_CHECK(candidatesOf(utf8, true) == std::vector<std::string>{"UTF-8"});
    TEST_CHECK(wholeUtf8Characters(utf8) == "caf");
  }

  void testUnknownCharset() {
    const auto result = decodeCharset("abc", "NO-SUCH-CHARSET", false);
    TEST_CHECK(!result.has_value() && !result.error().empty());
  }

  void testSupportedList() {
    const auto list = supportedCharsets();
    TEST_CHECK(list.size() > 30);
    TEST_CHECK(list.front().name == "UTF-8");
    for (const auto& charset : list) {
      TEST_CHECK(!charset.label.empty());
      // Every listed encoding converts at least the text "A".
      const auto decoded = decodeCharset("A", charset.name, false);
      TEST_CHECK(decoded.has_value());
    }
    for (const auto& name :
         {"WINDOWS-1252", "ISO-8859-1", "ISO-8859-15", "WINDOWS-1251", "KOI8-R", "SHIFT_JIS", "EUC-JP", "GBK",
          "GB18030", "BIG5", "EUC-KR"}) {
      TEST_CHECK(std::ranges::any_of(list, [&](const Charset& charset) { return charset.name == name; }));
    }
    TEST_CHECK(charsetLabel("UTF-16LE") == "UTF-16 LE");
    TEST_CHECK(charsetLabel("SOMETHING-ELSE") == "SOMETHING-ELSE");
  }
} // namespace

int main() {
  testLegacyEncodings();
  testCandidatesReadDifferently();
  testUtf8();
  testWideText();
  testNotText();
  testCutInsideCharacter();
  testUnknownCharset();
  testSupportedList();
  return 0;
}
