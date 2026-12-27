#include "app/page/formatter_check.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <functional>
#include <glib.h>
#include <optional>
#include <set>
#include <string>

namespace luciole {
  namespace {
    constexpr std::size_t kFewestWords = 20;
    constexpr std::size_t kLeastKept = 10; // percent
    // The part of the text whose words are looked for, and how many of them at most.
    constexpr std::size_t kLookedAtBytes = std::size_t{1024} * 1024;
    constexpr std::size_t kMostWords = 2000;

    // The character of a \u and four digits at the start, as formatters of some languages write one.
    std::optional<gunichar> escaped(std::string_view text) {
      constexpr std::size_t kLength = 6;
      if (text.size() < kLength || text[0] != '\\' || text[1] != 'u') {
        return std::nullopt;
      }
      gunichar out = 0;
      for (const char digit : text.substr(2, kLength - 2)) {
        const int value = g_ascii_xdigit_value(digit);
        if (value < 0) {
          return std::nullopt;
        }
        out = (out * 16) + static_cast<gunichar>(value);
      }
      return out;
    }

    // Gives `word` each word until it returns false: ASCII letters and digits in a row, in lower case, and every other
    // letter alone, as some languages have nothing between words. No word begins behind the first `most` bytes.
    void eachWord(
        std::string_view text, const std::function<bool(const std::string&)>& word,
        std::size_t most = std::string_view::npos
    ) {
      const auto left = text.size() - std::min(text.size(), most);
      std::string run;
      const auto ended = [&] {
        const bool more = run.empty() || word(run);
        run.clear();
        return more;
      };
      while (text.size() > left) {
        auto character = static_cast<gunichar>(static_cast<unsigned char>(text.front()));
        std::size_t length = 1;
        if (character >= 0x80) {
          character = g_utf8_get_char(text.data());
          length = static_cast<std::size_t>(g_unichar_to_utf8(character, nullptr));
        } else if (const auto meant = escaped(text)) {
          character = *meant;
          length = 6;
        }
        text.remove_prefix(std::min(length, text.size()));
        if (character < 0x80) {
          if (g_ascii_isalnum(static_cast<char>(character)) != FALSE) {
            run += g_ascii_tolower(static_cast<char>(character));
          } else if (!ended()) {
            return;
          }
        } else if (g_unichar_isalpha(character) != FALSE) {
          std::array<char, 6> letter{};
          const auto size = g_unichar_to_utf8(g_unichar_tolower(character), letter.data());
          if (!ended() || !word(std::string(letter.data(), static_cast<std::size_t>(size)))) {
            return;
          }
        } else if (!ended()) {
          return;
        }
      }
      (void)ended();
    }
  } // namespace

  bool nearlyAllGone(std::string_view given, std::string_view output) {
    std::set<std::string> wanted;
    eachWord(
        given,
        [&](const std::string& word) {
          wanted.insert(word);
          return wanted.size() < kMostWords;
        },
        kLookedAtBytes
    );
    if (wanted.size() < kFewestWords) {
      return false;
    }
    const auto enough = ((wanted.size() * kLeastKept) + 99) / 100;
    std::size_t kept = 0;
    eachWord(output, [&](const std::string& word) {
      kept += wanted.erase(word);
      return kept < enough;
    });
    return kept < enough;
  }
} // namespace luciole
