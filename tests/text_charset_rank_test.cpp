#include "imaging/text_charset.h"
#include "imaging/text_charset_score.h"
#include "test_check.h"
#include "text_charset_samples.h"

#include <algorithm>
#include <cstddef>
#include <print>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The short list of encodings offered for bytes that are not UTF-8: after the detector's guess it is ordered by how
// plausible the decoded text is, and implausible readings are left out. The bytes are real files' bytes written as
// hex; the text is what they say.
namespace {
  using namespace luciole;
  using namespace luciole::test;
  using namespace std::string_literals;

  constexpr std::size_t kShortListLimit = 6;

  std::vector<std::string> candidatesOf(std::string_view bytes) {
    auto names = charsetCandidates(bytes, false);
    TEST_CHECK(names.has_value());
    return *std::move(names);
  }

  std::string join(const std::vector<std::string>& names) {
    std::string joined;
    for (const auto& name : names) {
      joined += joined.empty() ? name : " " + name;
    }
    return joined;
  }

  // The place of the first candidate that reads `bytes` as `text`; the list's size when none does.
  std::size_t rankOf(const std::vector<std::string>& names, std::string_view bytes, std::string_view text) {
    for (std::size_t i = 0; i < names.size(); ++i) {
      if (decodeCharset(bytes, names[i], false) == std::string(text)) {
        return i;
      }
    }
    return names.size();
  }

  bool nonsenseReading(const std::string& name) { return name.starts_with("IBM") || name == "MACINTOSH"; }

  void testFixturesAreWhatTheyClaim() {
    for (const auto& sample : charsetSamples()) {
      const auto decoded = decodeCharset(fromHex(sample.hex), sample.charset, false);
      TEST_CHECK(decoded.has_value());
      TEST_CHECK(*decoded == sample.text);
    }
  }

  void testShortListHoldsTheRightReading() {
    for (const auto& sample : charsetSamples()) {
      const auto bytes = fromHex(sample.hex);
      const auto names = candidatesOf(bytes);
      std::println("{}: {} candidates: {}", sample.label, names.size(), join(names));
      TEST_CHECK(!names.empty());
      TEST_CHECK(names.size() <= kShortListLimit);
      TEST_CHECK(std::ranges::none_of(names, nonsenseReading));
      const auto rank = rankOf(names, bytes, sample.text);
      if (charsetDetectionAvailable()) {
        TEST_CHECK(rank <= 1);
        // The detector's guess is first and reads the bytes.
        TEST_CHECK(decodeCharset(bytes, names.front(), false).has_value());
      } else {
        TEST_CHECK(rank <= sample.maxRankWithoutDetector);
      }
    }
  }

  void testNoTwoCandidatesReadAlike() {
    for (const auto& sample : charsetSamples()) {
      const auto bytes = fromHex(sample.hex);
      std::vector<std::string> texts;
      for (const auto& name : candidatesOf(bytes)) {
        const auto text = decodeCharset(bytes, name, false);
        TEST_CHECK(text.has_value());
        TEST_CHECK(std::ranges::find(texts, *text) == texts.end());
        texts.push_back(*text);
      }
    }
  }

  // A word or two with one accented letter: the conventional Western encoding is listed, under its own name, and the
  // readings that put a Cyrillic, Greek, Hebrew or Thai letter inside a Latin word are not.
  void testShortAmbiguousText() {
    for (const auto& bytes : {"caf\xE9\n"s, "un caf\xE9\n"s, "Zo\xEB and Ren\xE9\n"s}) {
      const auto names = candidatesOf(bytes);
      std::println("{:?}: {}", bytes, join(names));
      TEST_CHECK(std::ranges::find(names, "WINDOWS-1252") != names.end());
      TEST_CHECK(names.size() <= 2);
      for (const char* wrong :
           {"WINDOWS-1251", "KOI8-R", "ISO-8859-5", "WINDOWS-1253", "WINDOWS-1255", "CP874", "IBM437"}) {
        TEST_CHECK(std::ranges::find(names, wrong) == names.end());
      }
      // Equal readings are one entry, named by the first of them in the table, whatever the detector says.
      TEST_CHECK(names.front() == "WINDOWS-1252");
    }
  }

  void testPlausibilityOrdersReadings() {
    const auto score = [](std::string_view text) { return textPlausibility(text); };
    TEST_CHECK(score("") == kMaxPlausibility);
    TEST_CHECK(score("plain ascii") == kMaxPlausibility);
    TEST_CHECK(score("café au lait") > score("cafй au lait"));
    TEST_CHECK(score("Привет, мир! Это текст") > score("Ïðèâåò, ìèð! Ýòî òåêñò"));
    TEST_CHECK(score("Привет, мир!") > score("пРИВЕТ, МИР!"));
    TEST_CHECK(score("日本語のテキスト") > score("ﾆﾎﾝｺﾞﾉﾃｷｽﾄ"));
    TEST_CHECK(score("Straße führt über die Brücke") > score("Stra│e f║hrt"));
    TEST_CHECK(score("Windows\xEE\x80\x80 text") < kMaxPlausibility);
    // A cap on the work: a long text is scored on its start.
    const std::string long_text(1U << 20, 'a');
    TEST_CHECK(score(long_text + "\xE2\x94\x82\xE2\x94\x82") == kMaxPlausibility);
  }
} // namespace

int main() {
  testFixturesAreWhatTheyClaim();
  testPlausibilityOrdersReadings();
  testShortListHoldsTheRightReading();
  testNoTwoCandidatesReadAlike();
  testShortAmbiguousText();
  return 0;
}
