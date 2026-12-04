#include "imaging/text_charset_score.h"

#include "imaging/text_charset.h"

#include <algorithm>
#include <cstddef>
#include <glib.h>
#include <string>
#include <vector>

namespace luciole {
  namespace {
    constexpr gunichar kAsciiLimit = 0x80;
    constexpr gunichar kLatinExtendedFirst = 0x100;
    constexpr gunichar kBoxDrawingFirst = 0x2500;
    constexpr gunichar kShapesLast = 0x25FF;
    constexpr gunichar kHalfWidthKatakanaFirst = 0xFF61;
    constexpr gunichar kHalfWidthKatakanaLast = 0xFF9F;
    constexpr std::size_t kShortestAccentedWord = 3; // letters
    constexpr int kSitsWell = 2;
    constexpr int kSitsRarely = 1; // a Latin letter beyond Latin-1: real, but less often wanted
    constexpr int kSitsBadly = 0;

    enum class Kind { Ascii, Letter, Mark, Other };

    struct Scored {
      gunichar c;
      Kind kind;
      int weight;
    };

    using Text = std::vector<Scored>;

    // Han, Hiragana, Katakana and Bopomofo are written together; any other script stands alone.
    int family(gunichar c) {
      switch (const auto script = g_unichar_get_script(c)) {
      case G_UNICODE_SCRIPT_COMMON:
      case G_UNICODE_SCRIPT_INHERITED:
      case G_UNICODE_SCRIPT_UNKNOWN:
        return -1;
      case G_UNICODE_SCRIPT_HIRAGANA:
      case G_UNICODE_SCRIPT_KATAKANA:
      case G_UNICODE_SCRIPT_BOPOMOFO:
        return static_cast<int>(G_UNICODE_SCRIPT_HAN);
      default:
        return static_cast<int>(script);
      }
    }

    bool isLatin(gunichar c) { return family(c) == static_cast<int>(G_UNICODE_SCRIPT_LATIN); }

    Kind kindOf(gunichar c) {
      if (g_unichar_isalpha(c) != FALSE) {
        return Kind::Letter;
      }
      if (c < kAsciiLimit) {
        return Kind::Ascii;
      }
      return g_unichar_ismark(c) != FALSE ? Kind::Mark : Kind::Other;
    }

    bool inWord(Kind kind) { return kind == Kind::Letter || kind == Kind::Mark; }

    // A character that real text rarely has, whatever surrounds it.
    bool rareAnywhere(gunichar c) {
      if ((c >= kBoxDrawingFirst && c <= kShapesLast)
          || (c >= kHalfWidthKatakanaFirst && c <= kHalfWidthKatakanaLast)) {
        return true;
      }
      switch (g_unichar_type(c)) {
      case G_UNICODE_CONTROL:
      case G_UNICODE_PRIVATE_USE:
      case G_UNICODE_SURROGATE:
      case G_UNICODE_UNASSIGNED:
        return true;
      default:
        return false;
      }
    }

    // Han text has no spaces, so its punctuation stands between letters.
    bool besideHan(const Text& text, std::size_t i, std::size_t count) {
      const int han = static_cast<int>(G_UNICODE_SCRIPT_HAN);
      return (i > 0 && family(text[i - 1].c) == han) || (i + 1 < count && family(text[i + 1].c) == han);
    }

    // A non-letter that is out of place for what touches it.
    bool misplaced(const Text& text, std::size_t i, std::size_t count) {
      const bool afterWord = i > 0 && inWord(text[i - 1].kind);
      const bool beforeWord = i + 1 < count && inWord(text[i + 1].kind);
      switch (g_unichar_type(text[i].c)) {
      case G_UNICODE_MATH_SYMBOL:
      case G_UNICODE_CURRENCY_SYMBOL:
      case G_UNICODE_MODIFIER_SYMBOL:
      case G_UNICODE_OTHER_SYMBOL:
      case G_UNICODE_OTHER_NUMBER:
      case G_UNICODE_LETTER_NUMBER:
        return afterWord || beforeWord;
      case G_UNICODE_CONNECT_PUNCTUATION:
      case G_UNICODE_DASH_PUNCTUATION:
      case G_UNICODE_OTHER_PUNCTUATION:
      case G_UNICODE_OPEN_PUNCTUATION:
      case G_UNICODE_CLOSE_PUNCTUATION:
        return afterWord && beforeWord && !besideHan(text, i, count);
      default:
        return false;
      }
    }

    // What the whole text says about its letters.
    struct Letters {
      std::size_t latin = 0;
      std::size_t accentedLatin = 0;
      std::size_t casedOutsideAscii = 0;
      std::size_t upperOutsideAscii = 0;

      // Over half the Latin letters are accented: Cyrillic, Greek or East Asian bytes read as a Western encoding.
      bool accentDense() const { return latin >= kShortestAccentedWord && accentedLatin * 2 > latin; }
      // Over three quarters of the cased non-ASCII letters are capitals: lower-case text read with its case swapped.
      bool shouting() const {
        return casedOutsideAscii >= kShortestAccentedWord && upperOutsideAscii * 4 > casedOutsideAscii * 3;
      }
    };

    Letters countLetters(const Text& text, std::size_t count) {
      Letters letters;
      // Bounded by the characters read.
      for (std::size_t i = 0; i < count; ++i) {
        if (text[i].kind != Kind::Letter) {
          continue;
        }
        const gunichar c = text[i].c;
        if (isLatin(c)) {
          ++letters.latin;
          letters.accentedLatin += c >= kAsciiLimit ? 1 : 0;
        }
        if (c >= kAsciiLimit && (g_unichar_isupper(c) != FALSE || g_unichar_islower(c) != FALSE)) {
          ++letters.casedOutsideAscii;
          letters.upperOutsideAscii += g_unichar_isupper(c) != FALSE ? 1 : 0;
        }
      }
      return letters;
    }

    // Whether the word text[first, last) reads wrong as a whole: it mixes scripts, switches case inside itself with
    // an accented letter in it, is mostly accented Latin letters, or starts with a combining mark.
    bool wordReadsWrong(const Text& text, std::size_t first, std::size_t last) {
      int script = -1;
      bool mixed = false;
      bool flips = false;
      bool anyOutside = false;
      std::size_t letters = 0;
      std::size_t accentedLatin = 0;
      // Bounded by the word, which lies inside the scored characters.
      for (std::size_t i = first; i < last; ++i) {
        const gunichar c = text[i].c;
        const int own = family(c);
        if (own != -1) {
          mixed = mixed || (script != -1 && own != script);
          script = script == -1 ? own : script;
        }
        if (text[i].kind == Kind::Letter) {
          ++letters;
          anyOutside = anyOutside || c >= kAsciiLimit;
          accentedLatin += (c >= kAsciiLimit && isLatin(c)) ? 1 : 0;
          flips = flips || (i > first && g_unichar_islower(text[i - 1].c) != FALSE && g_unichar_isupper(c) != FALSE);
        }
      }
      const bool accentHeavy = letters >= kShortestAccentedWord && accentedLatin * 2 > letters;
      return mixed || (flips && anyOutside) || accentHeavy || text[first].kind == Kind::Mark;
    }

    // Gives each non-ASCII letter and mark its weight.
    void weighWords(Text& text, std::size_t count, const Letters& letters) {
      const bool gibberish = letters.accentDense() || letters.shouting();
      // Bounded by the characters read: each pass over a word moves past it.
      for (std::size_t i = 0; i < count;) {
        if (!inWord(text[i].kind)) {
          ++i;
          continue;
        }
        std::size_t end = i;
        while (end < count && inWord(text[end].kind)) {
          ++end;
        }
        const bool wrong = gibberish || wordReadsWrong(text, i, end);
        for (std::size_t at = i; at < end; ++at) {
          const gunichar c = text[at].c;
          if (c < kAsciiLimit) {
            continue;
          }
          text[at].weight = wrong ? kSitsBadly : (isLatin(c) && c >= kLatinExtendedFirst ? kSitsRarely : kSitsWell);
        }
        i = end;
      }
    }
  } // namespace

  int textPlausibility(std::string_view utf8) {
    Text text;
    text.reserve(std::min(utf8.size(), kScoredCharacters));
    std::size_t at = 0;
    // Bounded by the cap on characters, and each step takes at least one byte.
    while (at < utf8.size() && text.size() < kScoredCharacters) {
      const gunichar c = g_utf8_get_char_validated(utf8.data() + at, static_cast<gssize>(utf8.size() - at));
      if (c == static_cast<gunichar>(-1) || c == static_cast<gunichar>(-2)) {
        text.push_back({.c = 0xFFFD, .kind = Kind::Other, .weight = kSitsBadly});
        ++at;
        continue;
      }
      text.push_back({.c = c, .kind = kindOf(c), .weight = kSitsWell});
      at += static_cast<std::size_t>(g_utf8_next_char(utf8.data() + at) - (utf8.data() + at));
    }
    const std::size_t count = text.size();
    weighWords(text, count, countLetters(text, count));
    std::size_t outsideAscii = 0;
    std::size_t sum = 0;
    // Bounded by the characters read.
    for (std::size_t i = 0; i < count; ++i) {
      if (text[i].c < kAsciiLimit) {
        continue;
      }
      ++outsideAscii;
      const bool bad = rareAnywhere(text[i].c) || (!inWord(text[i].kind) && misplaced(text, i, count));
      sum += bad ? kSitsBadly : static_cast<std::size_t>(text[i].weight);
    }
    if (outsideAscii == 0) {
      return kMaxPlausibility;
    }
    return static_cast<int>(sum * kMaxPlausibility / (outsideAscii * kSitsWell));
  }
} // namespace luciole

namespace luciole {
  namespace {
    // A reading is offered when its plausibility is at least this share of the best reading's.
    constexpr int kKeptShareNumerator = 3;
    constexpr int kKeptShareDenominator = 4;
  } // namespace

  std::vector<std::string> selectCandidates(std::vector<ScoredReading> readings) {
    int best = 0;
    for (const auto& reading : readings) {
      best = std::max(best, reading.plausibility);
    }
    std::ranges::stable_sort(readings, [](const ScoredReading& a, const ScoredReading& b) {
      return a.detected != b.detected ? a.detected : a.plausibility > b.plausibility;
    });
    std::vector<std::string> names;
    for (auto& reading : readings) {
      if (names.size() == kMaxCharsetCandidates) {
        break;
      }
      if (reading.detected || reading.plausibility * kKeptShareDenominator >= best * kKeptShareNumerator) {
        names.push_back(std::move(reading.name));
      }
    }
    return names;
  }
} // namespace luciole
