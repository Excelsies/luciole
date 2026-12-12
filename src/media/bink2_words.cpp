#include "media/bink2_words.h"

#include "i18n/i18n.h"

#include <algorithm>
#include <vector>

namespace luciole::media::bink2 {
  namespace {
    constexpr char kJoin = '|';
    constexpr std::string_view kPrefix = "playback.bink2.";
    constexpr std::size_t kMostValues = 3;

    std::vector<std::string_view> split(std::string_view text) {
      std::vector<std::string_view> parts;
      std::size_t from = 0;
      // Each pass takes one part and moves past its separator.
      while (true) {
        const auto at = text.find(kJoin, from);
        parts.push_back(text.substr(from, at == std::string_view::npos ? at : at - from));
        if (at == std::string_view::npos) {
          return parts;
        }
        from = at + 1;
      }
    }
  } // namespace

  std::string refusal(std::string_view key, std::initializer_list<std::pair<std::string_view, std::string>> values) {
    std::string out(key);
    for (const auto& [name, value] : values) {
      out += kJoin;
      out += name;
      out += kJoin;
      // A separator inside a value would shift the pairs after it.
      std::ranges::transform(value, std::back_inserter(out), [](char c) { return c == kJoin ? '/' : c; });
    }
    return out;
  }

  std::string words(std::string_view refusal) {
    if (!refusal.starts_with(kPrefix)) {
      return std::string(refusal);
    }
    const auto parts = split(refusal);
    // Only whole name and value pairs count: a refusal cut inside a name or a value says what it can, and the
    // placeholders it cannot fill stay visible as {name}.
    const std::size_t pairs = std::min((parts.size() - 1) / 2, kMostValues);
    const std::string key(parts[0]);
    const auto value = [&](std::size_t pair) {
      return std::pair{parts[1 + (2 * pair)], std::string(parts[2 + (2 * pair)])};
    };
    switch (pairs) {
    case 0:
      return i18n::tr(key);
    case 1:
      return i18n::tr(key, value(0).first, value(0).second);
    case 2:
      return i18n::tr(key, value(0).first, value(0).second, value(1).first, value(1).second);
    default:
      return i18n::tr(
          key, value(0).first, value(0).second, value(1).first, value(1).second, value(2).first, value(2).second
      );
    }
  }
} // namespace luciole::media::bink2
