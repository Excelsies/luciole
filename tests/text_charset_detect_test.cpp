#include "imaging/text_charset.h"
#include "test_check.h"
#include "text_charset_samples.h"

#include <algorithm>
#include <print>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// What the detector says first for text of each legacy encoding. It names one encoding, so the rest of the list is the
// listed order; a guess that reads the bytes differently still leaves the right encoding in the list.
namespace {
  using namespace luciole;
  using luciole::test::fromHex;
  using namespace std::string_literals;

  struct Sample {
    std::string_view charset;
    std::string bytes;
    std::string_view text;
    bool firstMustRead; // the first candidate must decode the bytes to the text; false: either way is allowed
  };

  std::vector<std::string> candidatesOf(std::string_view bytes, bool cut) {
    auto names = charsetCandidates(bytes, cut);
    TEST_CHECK(names.has_value());
    return *std::move(names);
  }

  std::string twice(std::string_view part) { return std::string(part) + "\n" + std::string(part) + "\n"; }

  void testFirstCandidates() {
    const std::vector<Sample> samples{
        {"WINDOWS-1252", twice("caf\xE9 \x93quoted\x94 \x80 5"), "café “quoted” € 5", true},
        {"ISO-8859-1",
         twice(
             "Stra\xDF"
             "e f\xFChrt \xFC"
             "ber die Br\xFC"
             "cke"
         ),
         "Straße führt über die Brücke", true},
        // ISO-8859-15 differs from ISO-8859-1 in eight places, so a short text can be guessed as either.
        {"ISO-8859-15",
         twice(
             "Preis 15 \xA4 f\xFCr Caf\xE9 \xBD"
             "uvre complet"
         ),
         "Preis 15 € für Café œuvre complet", false},
        {"WINDOWS-1251", twice("\xCF\xF0\xE8\xE2\xE5\xF2, \xEC\xE8\xF0! \xDD\xF2\xEE \xF2\xE5\xEA\xF1\xF2"),
         "Привет, мир! Это текст", true},
        {"KOI8-R", twice("\xF0\xD2\xC9\xD7\xC5\xD4, \xCD\xC9\xD2! \xFC\xD4\xCF \xD4\xC5\xCB\xD3\xD4"),
         "Привет, мир! Это текст", true},
        {"SHIFT_JIS", twice("\x93\xFA\x96\x7B\x8C\xEA\x82\xCC\x83\x65\x83\x4C\x83\x58\x83\x67"), "日本語のテキスト",
         true},
        {"EUC-JP", twice("\xC6\xFC\xCB\xDC\xB8\xEC\xA4\xCE\xA5\xC6\xA5\xAD\xA5\xB9\xA5\xC8"), "日本語のテキスト", true},
        {"BIG5", twice("\xA4\xA4\xA4\xE5\xA4\xE5\xA5\xBB"), "中文文本", true},
    };
    for (const auto& sample : samples) {
      const auto names = candidatesOf(sample.bytes, false);
      TEST_CHECK(!names.empty());
      const auto first = decodeCharset(sample.bytes, names.front(), false);
      TEST_CHECK(first.has_value());
      const bool alike = *first == twice(sample.text);
      std::println("{}: first {} reads {}", sample.charset, names.front(), alike ? "alike" : "differently");
      TEST_CHECK(!sample.firstMustRead || alike);
      const auto right = std::ranges::find(names, sample.charset);
      TEST_CHECK(alike || right != names.end());
    }
  }

  // A guess that is no name of the table and reads the bytes differently from every one of them stays first, under its
  // own name.
  void testGuessOutsideTheTable() {
    const auto bytes = fromHex(
        "8ff0e8e2e5f22c20ece8f021209df2ee20ede5e1eeebfcf8eee920f2e5ea"
        "f1f220ede020f0f3f1f1eaeeec20dfe7fbeae52e0a91e5e3eee4eddf20f5"
        "eef0eef8e0df20efeee3eee4e02c20e820ecfb20e8e4deec20e3f3ebdff2"
        "fc20e220efe0f0ea2e0a"
    );
    const std::string_view text =
        "Привет, мир! Это небольшой текст на русском языке.\nСегодня хорошая погода, и мы идём гулять в парк.\n";
    const auto names = candidatesOf(bytes, false);
    TEST_CHECK(!names.empty() && names.front() == "MAC-CYRILLIC");
    TEST_CHECK(decodeCharset(bytes, names.front(), false) == std::string(text));
    TEST_CHECK(std::ranges::count(names, "MAC-CYRILLIC") == 1);
  }

  // Seven-bit ISO-2022-JP text is valid UTF-8 with escape sequences in it; the detector names it, and it is offered
  // first, UTF-8 second.
  void testIso2022() {
    const std::string bytes = "\x1b$B$3$s$K$A$O\x1b(B\n"; // "こんにちは"
    const auto names = candidatesOf(bytes, false);
    TEST_CHECK((names == std::vector<std::string>{"ISO-2022-JP", "UTF-8"}));
    const auto text = decodeCharset(bytes, "ISO-2022-JP", false);
    TEST_CHECK(text && *text == "こんにちは\n");
    // Plain ASCII, with no escape, has only UTF-8.
    TEST_CHECK(candidatesOf("hello\n", false) == std::vector<std::string>{"UTF-8"});
  }

  // Colored terminal output holds escapes too, but the detector does not call it ISO-2022: UTF-8 alone.
  void testAnsiColorStaysUtf8() {
    for (const auto& log :
         {"\x1b(B\x1b[m ready\n"s, "caf\xC3\xA9 \x1b(B\x1b[m\n"s,
          // "ESC ( B" is what `tput sgr0` writes, and also ISO-2022-JP's switch to ASCII.
          "\x1b[31mred\x1b[0m text\n"s, "caf\xC3\xA9 \x1b[1mbold\x1b[0m \xE6\x97\xA5\n"s,
          "\x1b[32m[ok]\x1b[0m done\n"s}) {
      TEST_CHECK(candidatesOf(log, false) == std::vector<std::string>{"UTF-8"});
    }
  }
} // namespace

int main() {
  if (!charsetDetectionAvailable()) {
    std::println("skipped: this build has no uchardet");
    return 77;
  }
  testFirstCandidates();
  testGuessOutsideTheTable();
  testIso2022();
  testAnsiColorStaysUtf8();
  return 0;
}
