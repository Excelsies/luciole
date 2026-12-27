#include "editing/unseen.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <glib.h>
#include <utility>

namespace luciole::editing {
  namespace {
    struct Range {
      gunichar first;
      gunichar last;
    };

    // Unicode's Default_Ignorable_Code_Point.
    constexpr std::array kIgnorable{
        Range{0x00AD, 0x00AD},   Range{0x034F, 0x034F}, Range{0x061C, 0x061C},   Range{0x115F, 0x1160},
        Range{0x17B4, 0x17B5},   Range{0x180B, 0x180F}, Range{0x200B, 0x200F},   Range{0x202A, 0x202E},
        Range{0x2060, 0x206F},   Range{0x3164, 0x3164}, Range{0xFE00, 0xFE0F},   Range{0xFEFF, 0xFEFF},
        Range{0xFFA0, 0xFFA0},   Range{0xFFF0, 0xFFF8}, Range{0x1BCA0, 0x1BCA3}, Range{0x1D173, 0x1D17A},
        Range{0xE0000, 0xE0FFF},
    };

    // Unicode's Prepended_Concatenation_Mark: signs of the category Format that are drawn, with the digits after them.
    constexpr std::array kSigns{
        Range{0x0600, 0x0605}, Range{0x06DD, 0x06DD},   Range{0x070F, 0x070F},   Range{0x0890, 0x0891},
        Range{0x08E2, 0x08E2}, Range{0x110BD, 0x110BD}, Range{0x110CD, 0x110CD},
    };

    // Unicode's Emoji, without the digits, the halves of flags and the colors of skin, and with room for new ones.
    constexpr std::array kEmoji{
        Range{0x00A9, 0x00A9},   Range{0x00AE, 0x00AE},   Range{0x203C, 0x203C},   Range{0x2049, 0x2049},
        Range{0x2122, 0x2122},   Range{0x2139, 0x2139},   Range{0x2194, 0x2199},   Range{0x21A9, 0x21AA},
        Range{0x231A, 0x231B},   Range{0x2328, 0x2328},   Range{0x23CF, 0x23CF},   Range{0x23E9, 0x23F3},
        Range{0x23F8, 0x23FA},   Range{0x24C2, 0x24C2},   Range{0x25AA, 0x25AB},   Range{0x25B6, 0x25B6},
        Range{0x25C0, 0x25C0},   Range{0x25FB, 0x25FE},   Range{0x2600, 0x2604},   Range{0x260E, 0x260E},
        Range{0x2611, 0x2611},   Range{0x2614, 0x2615},   Range{0x2618, 0x2618},   Range{0x261D, 0x261D},
        Range{0x2620, 0x2620},   Range{0x2622, 0x2623},   Range{0x2626, 0x2626},   Range{0x262A, 0x262A},
        Range{0x262E, 0x262F},   Range{0x2638, 0x263A},   Range{0x2640, 0x2640},   Range{0x2642, 0x2642},
        Range{0x2648, 0x2653},   Range{0x265F, 0x2660},   Range{0x2663, 0x2663},   Range{0x2665, 0x2666},
        Range{0x2668, 0x2668},   Range{0x267B, 0x267B},   Range{0x267E, 0x267F},   Range{0x2692, 0x2697},
        Range{0x2699, 0x2699},   Range{0x269B, 0x269C},   Range{0x26A0, 0x26A1},   Range{0x26A7, 0x26A7},
        Range{0x26AA, 0x26AB},   Range{0x26B0, 0x26B1},   Range{0x26BD, 0x26BE},   Range{0x26C4, 0x26C5},
        Range{0x26C8, 0x26C8},   Range{0x26CE, 0x26CF},   Range{0x26D1, 0x26D1},   Range{0x26D3, 0x26D4},
        Range{0x26E9, 0x26EA},   Range{0x26F0, 0x26F5},   Range{0x26F7, 0x26FA},   Range{0x26FD, 0x26FD},
        Range{0x2702, 0x2702},   Range{0x2705, 0x2705},   Range{0x2708, 0x270D},   Range{0x270F, 0x270F},
        Range{0x2712, 0x2712},   Range{0x2714, 0x2714},   Range{0x2716, 0x2716},   Range{0x271D, 0x271D},
        Range{0x2721, 0x2721},   Range{0x2728, 0x2728},   Range{0x2733, 0x2734},   Range{0x2744, 0x2744},
        Range{0x2747, 0x2747},   Range{0x274C, 0x274C},   Range{0x274E, 0x274E},   Range{0x2753, 0x2755},
        Range{0x2757, 0x2757},   Range{0x2763, 0x2764},   Range{0x2795, 0x2797},   Range{0x27A1, 0x27A1},
        Range{0x27B0, 0x27B0},   Range{0x27BF, 0x27BF},   Range{0x2934, 0x2935},   Range{0x2B05, 0x2B07},
        Range{0x2B1B, 0x2B1C},   Range{0x2B50, 0x2B50},   Range{0x2B55, 0x2B55},   Range{0x3030, 0x3030},
        Range{0x303D, 0x303D},   Range{0x3297, 0x3297},   Range{0x3299, 0x3299},   Range{0x1F004, 0x1F004},
        Range{0x1F0CF, 0x1F0CF}, Range{0x1F170, 0x1F171}, Range{0x1F17E, 0x1F17F}, Range{0x1F18E, 0x1F18E},
        Range{0x1F191, 0x1F19A}, Range{0x1F201, 0x1F202}, Range{0x1F21A, 0x1F21A}, Range{0x1F22F, 0x1F22F},
        Range{0x1F232, 0x1F23A}, Range{0x1F250, 0x1F251}, Range{0x1F300, 0x1F321}, Range{0x1F324, 0x1F393},
        Range{0x1F396, 0x1F397}, Range{0x1F399, 0x1F39B}, Range{0x1F39E, 0x1F3F0}, Range{0x1F3F3, 0x1F3F5},
        Range{0x1F3F7, 0x1F3FA}, Range{0x1F400, 0x1F4FD}, Range{0x1F4FF, 0x1F53D}, Range{0x1F549, 0x1F54E},
        Range{0x1F550, 0x1F567}, Range{0x1F56F, 0x1F570}, Range{0x1F573, 0x1F57A}, Range{0x1F587, 0x1F587},
        Range{0x1F58A, 0x1F58D}, Range{0x1F590, 0x1F590}, Range{0x1F595, 0x1F596}, Range{0x1F5A4, 0x1F5A5},
        Range{0x1F5A8, 0x1F5A8}, Range{0x1F5B1, 0x1F5B2}, Range{0x1F5BC, 0x1F5BC}, Range{0x1F5C2, 0x1F5C4},
        Range{0x1F5D1, 0x1F5D3}, Range{0x1F5DC, 0x1F5DE}, Range{0x1F5E1, 0x1F5E1}, Range{0x1F5E3, 0x1F5E3},
        Range{0x1F5E8, 0x1F5E8}, Range{0x1F5EF, 0x1F5EF}, Range{0x1F5F3, 0x1F5F3}, Range{0x1F5FA, 0x1F64F},
        Range{0x1F680, 0x1F6C5}, Range{0x1F6CB, 0x1F6D2}, Range{0x1F6D5, 0x1F6D7}, Range{0x1F6DC, 0x1F6E5},
        Range{0x1F6E9, 0x1F6E9}, Range{0x1F6EB, 0x1F6EC}, Range{0x1F6F0, 0x1F6F0}, Range{0x1F6F3, 0x1F6FC},
        Range{0x1F7E0, 0x1F7EB}, Range{0x1F7F0, 0x1F7F0}, Range{0x1F90C, 0x1F93A}, Range{0x1F93C, 0x1F945},
        Range{0x1F947, 0x1F9FF}, Range{0x1FA70, 0x1FAFF},
    };

    constexpr gunichar kNonJoiner = 0x200C;
    constexpr gunichar kJoiner = 0x200D;
    constexpr gunichar kEmojiSelector = 0xFE0F;
    constexpr gunichar kFlag = 0x1F3F4;
    constexpr gunichar kKeySign = 0x20E3; // drawn around the character before it
    constexpr gunichar kFirstFiller = 0x115F;
    constexpr gunichar kVowelFiller = 0x1160;

    bool within(gunichar c, gunichar first, gunichar last) { return c >= first && c <= last; }

    template <std::size_t N> bool in(const std::array<Range, N>& ranges, gunichar c) {
      const auto next = std::ranges::lower_bound(ranges, c, {}, &Range::last);
      return next != ranges.end() && next->first <= c;
    }

    bool unseen(gunichar c) {
      switch (g_unichar_type(c)) {
      case G_UNICODE_FORMAT:
        return !in(kSigns, c);
      case G_UNICODE_CONTROL:
      case G_UNICODE_LINE_SEPARATOR:
      case G_UNICODE_PARAGRAPH_SEPARATOR:
        return true;
      default:
        return in(kIgnorable, c);
      }
    }

    bool takesKey(gunichar c) { return within(c, '0', '9') || c == '#' || c == '*'; }

    bool selects(gunichar c) {
      return within(c, 0xFE00, 0xFE0F) || within(c, 0xE0100, 0xE01EF) || within(c, 0x180B, 0x180D) || c == 0x180F;
    }

    // The script of a letter that joins or combines with the next one, where a joiner changes how the two are written.
    std::optional<GUnicodeScript> joinedScript(gunichar c) {
      const auto type = g_unichar_type(c);
      const bool part = g_unichar_isalpha(c) != FALSE
          || type == G_UNICODE_SPACING_MARK
          || type == G_UNICODE_NON_SPACING_MARK
          || type == G_UNICODE_ENCLOSING_MARK;
      const auto script = g_unichar_get_script(c);
      switch (script) {
      case G_UNICODE_SCRIPT_ARABIC:
      case G_UNICODE_SCRIPT_SYRIAC:
      case G_UNICODE_SCRIPT_MANDAIC:
      case G_UNICODE_SCRIPT_MANICHAEAN:
      case G_UNICODE_SCRIPT_PSALTER_PAHLAVI:
      case G_UNICODE_SCRIPT_SOGDIAN:
      case G_UNICODE_SCRIPT_HANIFI_ROHINGYA:
      case G_UNICODE_SCRIPT_ADLAM:
      case G_UNICODE_SCRIPT_NKO:
      case G_UNICODE_SCRIPT_MONGOLIAN:
      case G_UNICODE_SCRIPT_PHAGS_PA:
      case G_UNICODE_SCRIPT_DEVANAGARI:
      case G_UNICODE_SCRIPT_BENGALI:
      case G_UNICODE_SCRIPT_GURMUKHI:
      case G_UNICODE_SCRIPT_GUJARATI:
      case G_UNICODE_SCRIPT_ORIYA:
      case G_UNICODE_SCRIPT_TAMIL:
      case G_UNICODE_SCRIPT_TELUGU:
      case G_UNICODE_SCRIPT_KANNADA:
      case G_UNICODE_SCRIPT_MALAYALAM:
      case G_UNICODE_SCRIPT_SINHALA:
      case G_UNICODE_SCRIPT_KHMER:
      case G_UNICODE_SCRIPT_MYANMAR:
      case G_UNICODE_SCRIPT_BALINESE:
      case G_UNICODE_SCRIPT_JAVANESE:
      case G_UNICODE_SCRIPT_KHAROSHTHI:
      case G_UNICODE_SCRIPT_BRAHMI:
      case G_UNICODE_SCRIPT_KAITHI:
      case G_UNICODE_SCRIPT_CHAKMA:
      case G_UNICODE_SCRIPT_SHARADA:
      case G_UNICODE_SCRIPT_GRANTHA:
      case G_UNICODE_SCRIPT_TIRHUTA:
      case G_UNICODE_SCRIPT_SIDDHAM:
      case G_UNICODE_SCRIPT_MODI:
      case G_UNICODE_SCRIPT_NEWA:
        return part ? std::optional(script) : std::nullopt;
      default:
        return std::nullopt;
      }
    }

    // Whether a joiner after `letter` and the sign that takes its vowel away writes the form for the end of a word: the
    // letters of Malayalam that have one of their own, a chillu, and the ta of Bengali.
    bool endsWord(gunichar letter, gunichar sign) {
      constexpr std::array kChillus{
          Range{0x0D15, 0x0D15}, Range{0x0D23, 0x0D23}, Range{0x0D28, 0x0D28},
          Range{0x0D30, 0x0D30}, Range{0x0D32, 0x0D33},
      };
      return (sign == 0x0D4D && in(kChillus, letter)) || (sign == 0x09CD && letter == 0x09A4);
    }

    // Whether `selector` picks one of the forms that `c` has.
    bool hasForm(gunichar c, gunichar selector) {
      if (within(selector, 0xFE0E, 0xFE0F)) {
        return in(kEmoji, c);
      }
      const auto script = g_unichar_get_script(c);
      if (within(selector, 0x180B, 0x180F)) {
        return script == G_UNICODE_SCRIPT_MONGOLIAN && g_unichar_isalpha(c) != FALSE;
      }
      if (script == G_UNICODE_SCRIPT_HAN) {
        return within(selector, 0xE0100, 0xE01EF) || within(selector, 0xFE00, 0xFE02);
      }
      const bool punctuation = within(c, 0x3001, 0x3002)
          || c == 0xFF01
          || c == 0xFF0C
          || c == 0xFF0E
          || within(c, 0xFF1A, 0xFF1B)
          || c == 0xFF1F;
      if (punctuation) {
        return within(selector, 0xFE00, 0xFE01);
      }
      const bool sign = within(c, 0x2200, 0x22FF) || within(c, 0x2A00, 0x2AFF);
      const bool letter = script == G_UNICODE_SCRIPT_MYANMAR
          || script == G_UNICODE_SCRIPT_PHAGS_PA
          || script == G_UNICODE_SCRIPT_MANICHAEAN;
      return selector == 0xFE00 && (sign || letter);
    }

    gunichar codeAt(std::string_view text, std::size_t at) {
      return at < text.size() ? g_utf8_get_char(text.data() + at) : 0;
    }

    std::size_t lengthAt(std::string_view text, std::size_t at) {
      return static_cast<std::size_t>(g_utf8_next_char(text.data() + at) - (text.data() + at));
    }

    // After the name of a region in tags, 3 to 6 letters or digits and the mark that ends them; 0 when there is none.
    std::size_t regionEnd(std::string_view text, std::size_t at) {
      constexpr int kMost = 6;
      int count = 0;
      for (; count <= kMost; ++count) {
        const auto c = codeAt(text, at);
        if (!within(c, 0xE0030, 0xE0039) && !within(c, 0xE0061, 0xE007A)) {
          break;
        }
        at += lengthAt(text, at);
      }
      return count >= 3 && count <= kMost && codeAt(text, at) == 0xE007F ? at + lengthAt(text, at) : 0;
    }

    // Goes through a character and sorts what is unseen in it.
    class Reader {
    public:
      Reader(std::string_view text, std::size_t begin, std::size_t end, std::string_view next)
          : m_text(text), m_at(begin), m_end(end), m_next(next) {}

      std::optional<Drawn> read() {
        Drawn out;
        bool shows = false;
        bool hides = false; // an unseen character that does not belong where it stands
        const auto begin = m_at;
        // Each pass takes at least one byte.
        while (m_at < m_end) {
          const auto from = m_at;
          const auto c = codeAt(m_at);
          const bool hidden = unseen(c);
          const auto to = !hidden ? from + lengthAt(from) : belongsTo(c);
          if (hidden && to == from) {
            hides = true;
          } else {
            shows = shows || !hidden;
            // A blank that a joiner has put to a letter has no room, which the line tells of as well.
            if (c != ' ' || out.text.empty()) {
              out.text += m_text.substr(from, to - from);
            }
            keep(c, hidden);
          }
          m_at = std::max(to, from + lengthAt(from));
        }
        if (shows && !hides) {
          return std::nullopt;
        }
        if (!shows) {
          out.text = standIn(codeAt(begin));
          out.stands = true;
          return out;
        }
        out.hides = true;
        return out;
      }

    private:
      gunichar codeAt(std::size_t at) const {
        return at < m_text.size() ? editing::codeAt(m_text, at) : editing::codeAt(m_next, at - m_text.size());
      }
      std::size_t lengthAt(std::size_t at) const { return editing::lengthAt(m_text, at); }

      void keep(gunichar c, bool hidden) {
        m_secondBefore = std::exchange(m_before, c);
        const bool color = within(c, 0x1F3FB, 0x1F3FF);
        if (!hidden && !color) {
          m_bearer = c;
        }
        if (const auto script = g_unichar_get_script(c); !hidden && script != G_UNICODE_SCRIPT_INHERITED) {
          m_letter = joinedScript(c);
        }
      }

      // The end of what belongs where it stands, from the unseen character `c` on; where that starts when it does not.
      std::size_t belongsTo(gunichar c) const {
        const auto after = m_at + lengthAt(m_at);
        const auto next = codeAt(after);
        if (c == kJoiner && in(kEmoji, m_bearer) && in(kEmoji, next)) {
          return after;
        }
        const bool goesOn = next != 0 && (g_unichar_isalnum(next) != FALSE || unseen(next) || joinedScript(next));
        if (c == kJoiner && endsWord(m_secondBefore, m_before) && !goesOn) {
          return after;
        }
        if (c == kJoiner || c == kNonJoiner) {
          return m_letter && joinedScript(next) == m_letter ? after : m_at;
        }
        if (selects(c)) {
          const bool key = c == kEmojiSelector && next == kKeySign && takesKey(m_before);
          return key || hasForm(m_before, c) ? after : m_at;
        }
        if (within(c, 0xE0020, 0xE007F)) {
          return m_before == kFlag ? std::max(regionEnd(m_text, m_at), m_at) : m_at;
        }
        const bool leads = within(m_before, 0x1100, 0x115E) || within(m_before, 0xA960, 0xA97C);
        const bool vowel = within(next, 0x1161, 0x11A7) || within(next, 0xD7B0, 0xD7C6);
        return (c == kVowelFiller && leads) || (c == kFirstFiller && vowel) ? after : m_at;
      }

      // The picture of a control character, and one sign for all others.
      static std::string standIn(gunichar c) {
        if (c >= 0x20 && c != 0x7F) {
          return "\xEF\xBF\xBD"; // U+FFFD
        }
        std::string out(6, '\0');
        out.resize(static_cast<std::size_t>(g_unichar_to_utf8(c == 0x7F ? 0x2421 : 0x2400 + c, out.data())));
        return out;
      }

      std::string_view m_text;
      std::size_t m_at;
      std::size_t m_end;
      std::string_view m_next;                // after the text
      gunichar m_before = 0;                  // the code point before, of those that belong there
      gunichar m_secondBefore = 0;            // and the one before that
      gunichar m_bearer = 0;                  // the one before without its selector and its color of skin
      std::optional<GUnicodeScript> m_letter; // of the letter before, whatever marks are on it
    };
  } // namespace

  std::size_t flagEnd(std::string_view text, std::size_t at) {
    const auto name = at + lengthAt(text, at);
    return codeAt(text, at) == kFlag ? std::max(regionEnd(text, name), at) : at;
  }

  std::optional<Drawn>
  drawnOtherwise(std::string_view text, std::size_t begin, std::size_t end, std::string_view next) {
    const auto first = static_cast<unsigned char>(text[begin]);
    if (end - begin == 1 && first >= 0x20 && first != 0x7F) {
      return std::nullopt; // as most are
    }
    return Reader(text, begin, end, next).read();
  }
} // namespace luciole::editing
