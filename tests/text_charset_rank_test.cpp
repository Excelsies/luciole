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

  // The DOS and Mac code pages of Western text, which no file of these samples is in (IBM866 is a Cyrillic one that
  // other Cyrillic-looking bytes can read as).
  bool nonsenseReading(const std::string& name) {
    return (name.starts_with("IBM") && name != "IBM866") || name == "MACINTOSH";
  }

  void testFixturesAreWhatTheyClaim() {
    for (const auto& sample : charsetSamples()) {
      const auto decoded = decodeCharset(fromHex(sample.hex), sample.charset, false);
      TEST_CHECK(decoded.has_value());
      if (*decoded != sample.text) {
        std::println("the bytes of {} read as {:?}", sample.label, *decoded);
      }
      TEST_CHECK(*decoded == sample.text);
    }
  }

  // Every sample is listed with its place before any check fails, so a run shows all that are off.
  void testShortListHoldsTheRightReading() {
    std::vector<std::string> failures;
    for (const auto& sample : charsetSamples()) {
      const auto bytes = fromHex(sample.hex);
      const auto names = candidatesOf(bytes);
      const auto rank = rankOf(names, bytes, sample.text);
      std::println(
          "{}: {} candidates, the right one at {}: {}", sample.label, names.size(),
          rank < names.size() ? std::to_string(rank) : "none", join(names)
      );
      const std::size_t allowed =
          charsetDetectionAvailable() ? sample.maxRankWithDetector : sample.maxRankWithoutDetector;
      const bool fine = !names.empty()
          && names.size() <= kShortListLimit
          && (sample.ambiguous || std::ranges::none_of(names, nonsenseReading))
          && rank <= allowed
          // The detector's guess is first and reads the bytes.
          && decodeCharset(bytes, names.front(), false).has_value();
      if (!fine) {
        failures.emplace_back(sample.label);
      }
    }
    for (const auto& label : failures) {
      std::println("off: {}", label);
    }
    TEST_CHECK(failures.empty());
  }

  // A Shift_JIS machine-dependent code (CP932 NEC row 13, "a" and an approximate-equal sign) that GBK reads as one Han
  // character and Mac Roman as two accented letters: the detector names no encoding, and the list holds those readings.
  void testMachineDependentCode() {
    const auto names = candidatesOf(fromHex("6187900a"));
    std::println("{}", join(names));
    TEST_CHECK(!names.empty());
    TEST_CHECK(names.size() <= kShortListLimit);
    TEST_CHECK(std::ranges::none_of(names, [](const std::string& name) { return name.starts_with("IBM"); }));
  }

  // Shift_JIS reads the single bytes 5C and 7E as a yen sign and an overline; CP932 reads them as the backslash and the
  // tilde a Windows-made file means, and is listed first where the two differ. Shift_JIS stays in the list.
  void testBackslashAndTildeReadAsCp932() {
    for (const auto* hex : {"433a5c6469725c82b182f10a", "7e82b182f10a", "433a5c7e82b182f10a"}) {
      const auto names = candidatesOf(fromHex(hex));
      std::println("{}: {}", hex, join(names));
      TEST_CHECK(names.front() == "CP932");
      TEST_CHECK(std::ranges::find(names, "SHIFT_JIS") != names.end());
    }
    // A code where only the two encodings' tables differ (a wave dash, a double vertical line, a minus, a cent, a pound
    // and a not sign) is no reason to leave Shift_JIS without a backslash or tilde; with one, CP932 leads.
    for (const auto* code : {"8160", "8161", "817c", "8191", "8192", "81ca"}) {
      const std::string lines = std::string("82b182f1") + code + "82c982bf82cd0a";
      const auto sjis = candidatesOf(fromHex(lines));
      std::println("{}: {}", lines, join(sjis));
      TEST_CHECK(sjis.front() == "SHIFT_JIS");
      const auto both = candidatesOf(fromHex("433a5c" + lines));
      std::println("{}: {}", "433a5c" + lines, join(both));
      TEST_CHECK(both.front() == "CP932");
    }
    // A full list with CP932 in its last place: Shift_JIS still follows it, the entry before them goes.
    for (const auto* hex : {"955c955c7eb2", "8ea0b181605c82f1", "b10a5c6282f1"}) {
      const auto full = candidatesOf(fromHex(hex));
      std::println("{}: {}", hex, join(full));
      TEST_CHECK(full.size() == kShortListLimit);
      const auto cp = std::ranges::find(full, "CP932");
      TEST_CHECK(cp != full.end() && cp + 1 != full.end() && *(cp + 1) == "SHIFT_JIS");
    }
    // 5C as the second byte of a two-byte character is no backslash: one reading, under the first name.
    const auto trail = candidatesOf(fromHex("955c82b182f10a"));
    TEST_CHECK(trail.front() == "SHIFT_JIS");
    TEST_CHECK(std::ranges::find(trail, "CP932") == trail.end());
    // A text with no such byte reads the same in both.
    const auto plain = candidatesOf(fromHex("82b182f10a"));
    TEST_CHECK(std::ranges::find(plain, "CP932") == plain.end());
    // A backslash with a code only CP932 has (the IBM extension) is CP932 alone: Shift_JIS cannot read it.
    const auto nec = candidatesOf(fromHex("433a5c2082b182f182c982bf82cdfbfc0a"));
    std::println("{}", join(nec));
    TEST_CHECK(nec.front() == "CP932");
    TEST_CHECK(std::ranges::find(nec, "SHIFT_JIS") == nec.end());
    // EUC-JP bytes with backslashes stay EUC-JP.
    const auto euc = candidatesOf(fromHex("433a5c6469725ca4aba4ca0a"));
    std::println("{}", join(euc));
    TEST_CHECK(euc.front() == "EUC-JP");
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

  // The choice of what to list, from scores given by hand: the detector's reading leads when it scores at least three
  // quarters of the best and otherwise takes its place by score, the rest by score with ties in the order given (a tie
  // with the detector's reading goes to it), those under three quarters of the best left out, six at most.
  void testSelectionRules() {
    const auto pick = [](std::vector<ScoredReading> readings) { return selectCandidates(std::move(readings)); };
    using Names = std::vector<std::string>;
    // Exactly three quarters of the best stays, one point less goes.
    TEST_CHECK((pick({{"A", 20, false}, {"B", 15, false}, {"C", 14, false}}) == Names{"A", "B"}));
    // Ties keep the order given; a higher score comes before an earlier one.
    TEST_CHECK(
        (pick({{"A", 18, false}, {"B", 18, false}, {"C", 20, false}, {"D", 18, false}}) == Names{"C", "A", "B", "D"})
    );
    // The detector's reading leads while it scores at least three quarters of the best, even below it.
    TEST_CHECK((pick({{"A", 20, false}, {"B", 15, true}, {"C", 19, false}}) == Names{"B", "A", "C"}));
    // Under three quarters it is left out, as any other reading is.
    TEST_CHECK((pick({{"A", 20, false}, {"B", 14, true}, {"C", 19, false}}) == Names{"A", "C"}));
    TEST_CHECK((pick({{"A", 6, true}, {"B", 20, false}}) == Names{"B"}));
    // It wins a tie for the best place.
    TEST_CHECK((pick({{"A", 20, false}, {"B", 20, true}, {"C", 20, false}}) == Names{"B", "A", "C"}));
    TEST_CHECK(
        (pick(
             {{"A", 20, false},
              {"B", 20, false},
              {"C", 20, false},
              {"D", 20, false},
              {"E", 20, false},
              {"F", 20, false},
              {"G", 20, false},
              {"H", 19, true}}
         )
         == Names{"H", "A", "B", "C", "D", "E"})
    );
    // Nothing scores: the best is zero and every reading ties with it, the detector's first.
    TEST_CHECK((pick({{"A", 0, false}, {"B", 0, false}}) == Names{"A", "B"}));
    TEST_CHECK((pick({{"A", 0, false}, {"B", 0, true}}) == Names{"B", "A"}));
    TEST_CHECK(pick({}).empty());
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
    // A short text with many accents is not gibberish.
    TEST_CHECK(score("Žluťoučký kůň") >= 15);
    // Latin words among Japanese, capitals-only Cyrillic, and the signs of ordinary text are not misreadings.
    TEST_CHECK(score("Pythonで書いたプログラムをLinux上で動かす。GitHubにpushして待つ。") == kMaxPlausibility);
    TEST_CHECK(score("ГЛАВА ПЕРВАЯ. ВНИМАНИЕ! НЕ ВХОДИТЬ") == kMaxPlausibility);
    TEST_CHECK(score("Il fait 20°C, x² m², Name® et Windows™, a×b, col·legi") == kMaxPlausibility);
    // The same signs inside a word are letters read in the wrong encoding.
    TEST_CHECK(score("Za³ó¿ć by³o ma¹ kra¹") < 15);
    // Latin words attached to Korean words are the text's own too.
    TEST_CHECK(score("API를 사용해서 Windows에서 실행합니다. GitHub에 push한 뒤") == kMaxPlausibility);
    // Half-width katakana is ordinary beside other Japanese and rare alone.
    TEST_CHECK(score("ﾃﾞｰﾀ入力ﾌｫｰﾑの確認です") == kMaxPlausibility);
    // The signs of the codes where Shift_JIS and CP932 differ (cent, pound, not, minus, parallel, wave dash) are
    // ordinary between Japanese characters.
    for (const char* text :
         {"こん～にちは", "こん∥にちは", "こん−にちは", "こん¢にちは", "こん£にちは", "こん¬にちは", "こん\uFFE0にちは",
          "こん\uFFE1にちは", "こん\uFFE2にちは"}) {
      TEST_CHECK(score(text) == kMaxPlausibility);
    }
    // Signs run together with kana are punctuation of the language, not a misreading.
    for (const char* text : {"ええ……！？", "えっ！？……", "『「あ」』", "안녕！？……"}) {
      TEST_CHECK(score(text) == kMaxPlausibility);
    }
    // Three signs and one letter run together are Shift_JIS read as a Western, Cyrillic, Greek or Hebrew code page; the
    // same bytes are kana.
    TEST_CHECK(score("こん") == kMaxPlausibility);
    for (const char* text : {"‚±‚с", "‚±‚ρ", "‚±‚ס", "‚©‚И", "‚±‚ñ"}) {
      TEST_CHECK(score(text) < 10);
    }
    // Quotation marks around an ellipsis are ordinary.
    TEST_CHECK(score("y “…” en el texto") == kMaxPlausibility);
    // Signs run together with Latin letters are bytes of another script read as Mac Roman.
    TEST_CHECK(score("«·ÿﬁ” Ã„Ì· «·ÌÊ„° ·–·ﬂ") < 10);
    // A cap on the work: a long text is scored on its start.
    const std::string long_text(1U << 20, 'a');
    TEST_CHECK(score(long_text + "\xE2\x94\x82\xE2\x94\x82") == kMaxPlausibility);
  }
} // namespace

int main() {
  testFixturesAreWhatTheyClaim();
  testSelectionRules();
  testPlausibilityOrdersReadings();
  testShortListHoldsTheRightReading();
  testNoTwoCandidatesReadAlike();
  testShortAmbiguousText();
  testMachineDependentCode();
  testBackslashAndTildeReadAsCp932();
  return 0;
}
