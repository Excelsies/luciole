#include "imaging/text_charset.h"
#include "test_check.h"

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

  // Seven-bit ISO-2022-JP text is valid UTF-8 with escape sequences in it; the detector names it, and it is offered
  // after UTF-8.
  void testIso2022() {
    const std::string bytes = "\x1b$B$3$s$K$A$O\x1b(B\n"; // "こんにちは"
    const auto names = candidatesOf(bytes, false);
    TEST_CHECK((names == std::vector<std::string>{"UTF-8", "ISO-2022-JP"}));
    const auto text = decodeCharset(bytes, "ISO-2022-JP", false);
    TEST_CHECK(text && *text == "こんにちは\n");
    // Plain ASCII, with no escape, has only UTF-8.
    TEST_CHECK(candidatesOf("hello\n", false) == std::vector<std::string>{"UTF-8"});
  }
} // namespace

int main() {
  if (!charsetDetectionAvailable()) {
    std::println("skipped: this build has no uchardet");
    return 77;
  }
  testFirstCandidates();
  testIso2022();
  return 0;
}
