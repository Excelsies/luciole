#include "imaging/text_charset_score.h"

#include "imaging/text_charset.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <glib.h>
#include <string>
#include <vector>

namespace luciole {
  namespace {
    constexpr gunichar kAsciiLimit = 0x80;
    constexpr gunichar kLatinExtendedFirst = 0x100;
    constexpr gunichar kDegree = 0xB0;
    constexpr gunichar kMultiply = 0xD7;
    constexpr gunichar kMiddleDot = 0xB7;
    constexpr gunichar kBoxDrawingFirst = 0x2500;
    constexpr gunichar kShapesLast = 0x25FF;
    constexpr gunichar kHalfWidthKatakanaFirst = 0xFF61;
    constexpr gunichar kHalfWidthKatakanaLast = 0xFF9F;
    constexpr std::size_t kShortestAccentedWord = 3; // letters
    constexpr std::size_t kSmallestDenseSample = 10; // accented Latin letters; fewer may be a short word or two
    constexpr std::size_t kLongestUnit = 2;          // letters of a unit before a superscript: "cm²"
    constexpr int kSitsWell = 4;
    constexpr int kSitsRarely = 3; // a Latin letter beyond Latin-1: real, but less often wanted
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

    bool isHangul(gunichar c) { return g_unichar_get_script(c) == G_UNICODE_SCRIPT_HANGUL; }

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

    bool halfWidthKatakana(gunichar c) { return c >= kHalfWidthKatakanaFirst && c <= kHalfWidthKatakanaLast; }

    // A character that real text rarely has, whatever surrounds it. Half-width katakana is ordinary where the text
    // has other Japanese in it.
    bool rareAnywhere(gunichar c, bool japanese) {
      if ((c >= kBoxDrawingFirst && c <= kShapesLast) || (!japanese && halfWidthKatakana(c))) {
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

    bool alnum(const Scored& at) { return inWord(at.kind) || g_unichar_isdigit(at.c) != FALSE; }

    // How many letters stand together just before text[i], counted up to kLongestUnit + 1.
    std::size_t lettersBefore(const Text& text, std::size_t i) {
      std::size_t letters = 0;
      // Bounded by the count's own limit.
      while (letters <= kLongestUnit && letters < i && text[i - 1 - letters].kind == Kind::Letter) {
        ++letters;
      }
      return letters;
    }

    // Signs that Japanese text sets between its characters, as Shift_JIS and CP932 write the cent, pound and not signs,
    // the minus, the parallel sign and the wave dash.
    bool japaneseSign(gunichar c) {
      constexpr std::array kSigns{0xA2U, 0xA3U, 0xACU, 0x2212U, 0x2225U, 0xFF5EU, 0xFFE0U, 0xFFE1U, 0xFFE2U};
      return std::ranges::find(kSigns, c) != kSigns.end();
    }

    // The signs that ordinary text sets against letters and digits: a degree after a digit or a letter ("20°C", "N°5"),
    // a multiplication sign between two ("a×b"), and a superscript, trademark, registered or copyright sign at the end
    // of one ("x²", "Name®").
    bool ordinarySign(const Text& text, std::size_t i, std::size_t count) {
      const gunichar c = text[i].c;
      const bool before = i > 0 && alnum(text[i - 1]);
      const bool after = i + 1 < count && alnum(text[i + 1]);
      if (japaneseSign(c)) {
        return besideHan(text, i, count);
      }
      if (c == kMultiply) {
        return before && after;
      }
      if (c == kDegree) {
        return before;
      }
      const bool endsWord = before && (i + 1 >= count || !inWord(text[i + 1].kind));
      switch (c) {
      case 0xB2: // superscript two
      case 0xB3: // superscript three
      case 0xB9: // superscript one
        // After a digit, or after a letter or two ("x²", "cm³"): a longer word before it is an accented letter
        // read in a Central European encoding ("by³").
        return endsWord && (g_unichar_isdigit(text[i - 1].c) != FALSE || lettersBefore(text, i) <= kLongestUnit);
      case 0x2122: // trade mark
      case 0xAE:   // registered
      case 0xA9:   // copyright
        return endsWord;
      default:
        return false;
      }
    }

    // A middle dot between Latin letters ("col·legi") and a Hebrew maqaf between Hebrew letters join words.
    bool joinsWord(const Text& text, std::size_t i, std::size_t count) {
      const gunichar c = text[i].c;
      if (i == 0 || i + 1 >= count) {
        return false;
      }
      const int left = family(text[i - 1].c);
      return family(text[i + 1].c) == left
          && ((c == kMiddleDot && left == static_cast<int>(G_UNICODE_SCRIPT_LATIN))
              || (g_unichar_get_script(c) == G_UNICODE_SCRIPT_HEBREW
                  && left == static_cast<int>(G_UNICODE_SCRIPT_HEBREW)));
    }

    // A non-letter that is out of place for what touches it.
    bool misplaced(const Text& text, std::size_t i, std::size_t count) {
      const bool afterWord = i > 0 && inWord(text[i - 1].kind);
      const bool beforeWord = i + 1 < count && inWord(text[i + 1].kind);
      if (ordinarySign(text, i, count) || joinsWord(text, i, count)) {
        return false;
      }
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
      std::size_t japanese = 0; // full-width kana and Han characters
      std::size_t cjk = 0;      // Han, kana, half-width katakana and Hangul
      std::size_t all = 0;      // letters of any script

      // Over half the Latin letters are accented, and there are enough accents to say so: Cyrillic, Greek or East Asian
      // bytes read as a Western encoding.
      bool accentDense() const { return accentedLatin >= kSmallestDenseSample && accentedLatin * 2 > latin; }
      bool hasJapanese() const { return japanese >= kShortestAccentedWord; }
      // Han, kana and Hangul make up a quarter of the letters: Latin words among them are the text's own, not a
      // misreading.
      bool cjkText() const { return cjk * 4 >= all; }
    };

    Letters countLetters(const Text& text, std::size_t count) {
      Letters letters;
      // Bounded by the characters read.
      for (std::size_t i = 0; i < count; ++i) {
        if (text[i].kind != Kind::Letter) {
          continue;
        }
        const gunichar c = text[i].c;
        ++letters.all;
        letters.cjk += (family(c) == static_cast<int>(G_UNICODE_SCRIPT_HAN) || isHangul(c)) ? 1 : 0;
        if (isLatin(c)) {
          ++letters.latin;
          letters.accentedLatin += c >= kAsciiLimit ? 1 : 0;
        } else if (family(c) == static_cast<int>(G_UNICODE_SCRIPT_HAN) && !halfWidthKatakana(c)) {
          ++letters.japanese;
        }
      }
      return letters;
    }

    // Whether the word text[first, last) reads wrong as a whole: it mixes scripts (Latin letters beside Han, kana or
    // Hangul are no mix in a text that is mostly such), switches case inside itself at a non-ASCII letter ("cafÈ";
    // "GitHub" does not), is three letters or more that are all accented Latin, or starts with a combining mark.
    bool wordReadsWrong(const Text& text, std::size_t first, std::size_t last, bool cjkText) {
      const int han = static_cast<int>(G_UNICODE_SCRIPT_HAN);
      const int hangul = static_cast<int>(G_UNICODE_SCRIPT_HANGUL);
      int script = -1; // the first script other than Latin
      bool latin = false;
      bool mixed = false;
      bool flips = false;
      std::size_t letters = 0;
      std::size_t accentedLatin = 0;
      // Bounded by the word, which lies inside the scored characters.
      for (std::size_t i = first; i < last; ++i) {
        const gunichar c = text[i].c;
        const int own = family(c);
        if (own == static_cast<int>(G_UNICODE_SCRIPT_LATIN)) {
          latin = true;
        } else if (own != -1) {
          mixed = mixed || (script != -1 && own != script);
          script = script == -1 ? own : script;
        }
        if (text[i].kind == Kind::Letter) {
          ++letters;
          accentedLatin += (c >= kAsciiLimit && isLatin(c)) ? 1 : 0;
          flips = flips
              || (i > first
                  && (c >= kAsciiLimit || text[i - 1].c >= kAsciiLimit)
                  && g_unichar_islower(text[i - 1].c) != FALSE
                  && g_unichar_isupper(c) != FALSE);
        }
      }
      mixed = mixed || (latin && script != -1 && ((script != han && script != hangul) || !cjkText));
      const bool allAccented = letters >= kShortestAccentedWord && accentedLatin == letters;
      return mixed || flips || allAccented || text[first].kind == Kind::Mark;
    }

    // Three or more non-ASCII characters in a row, no space among them, that are Latin letters and signs and no other
    // script's letters (Arabic, Thai or East Asian bytes read as Mac Roman; real text keeps such runs to letters of one
    // language, "được", or to non-Latin scripts), or that hold three signs or more and more signs than letters
    // (Shift_JIS read as a Western, Cyrillic, Greek or Hebrew code page: "‚±‚с"; real text sets signs apart from the
    // letters they quote). A run with a Han, kana or Hangul letter is that language's own punctuation.
    void weighSignRuns(Text& text, std::size_t count) {
      // Bounded by the characters read: each pass over a run moves past it.
      for (std::size_t i = 0; i < count;) {
        if (text[i].c < kAsciiLimit || g_unichar_isspace(text[i].c) != FALSE) {
          ++i;
          continue;
        }
        std::size_t end = i;
        bool latinLetter = false;
        bool otherLetter = false;
        bool eastAsian = false;
        std::size_t signs = 0;
        std::size_t wordCharacters = 0;
        while (end < count && text[end].c >= kAsciiLimit && g_unichar_isspace(text[end].c) == FALSE) {
          if (text[end].kind == Kind::Letter) {
            (isLatin(text[end].c) ? latinLetter : otherLetter) = true;
            eastAsian =
                eastAsian || family(text[end].c) == static_cast<int>(G_UNICODE_SCRIPT_HAN) || isHangul(text[end].c);
          }
          ++(inWord(text[end].kind) ? wordCharacters : signs);
          ++end;
        }
        const bool latinAndSigns = latinLetter && signs > 0 && !otherLetter;
        const bool signsCrowd = signs >= kShortestAccentedWord && signs > wordCharacters && wordCharacters > 0;
        if (end - i >= kShortestAccentedWord && !eastAsian && (latinAndSigns || signsCrowd)) {
          for (std::size_t at = i; at < end; ++at) {
            text[at].weight = kSitsBadly;
          }
        }
        i = end;
      }
    }

    // Gives each non-ASCII letter and mark its weight.
    void weighWords(Text& text, std::size_t count, const Letters& letters) {
      const bool gibberish = letters.accentDense();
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
        const bool wrong = gibberish || wordReadsWrong(text, i, end, letters.cjkText());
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
    const auto letters = countLetters(text, count);
    weighWords(text, count, letters);
    weighSignRuns(text, count);
    std::size_t outsideAscii = 0;
    std::size_t sum = 0;
    // Bounded by the characters read.
    for (std::size_t i = 0; i < count; ++i) {
      if (text[i].c < kAsciiLimit) {
        continue;
      }
      ++outsideAscii;
      const bool bad =
          rareAnywhere(text[i].c, letters.hasJapanese()) || (!inWord(text[i].kind) && misplaced(text, i, count));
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
    const auto kept = [best](const ScoredReading& reading) {
      return reading.plausibility * kKeptShareDenominator >= best * kKeptShareNumerator;
    };
    // The detector's reading leads while it is kept, a better score taking the lead only from a reading that is not;
    // the others follow by score.
    std::ranges::stable_sort(readings, [&](const ScoredReading& a, const ScoredReading& b) {
      const bool aLeads = a.detected && kept(a);
      const bool bLeads = b.detected && kept(b);
      if (aLeads != bLeads) {
        return aLeads;
      }
      return a.plausibility > b.plausibility;
    });
    std::vector<std::string> names;
    for (auto& reading : readings) {
      if (names.size() == kMaxCharsetCandidates) {
        break;
      }
      if (kept(reading)) {
        names.push_back(std::move(reading.name));
      }
    }
    return names;
  }
} // namespace luciole
