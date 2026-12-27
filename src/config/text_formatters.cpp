#include "config/text_formatters.h"

#include <algorithm>
#include <cstddef>
#include <format>
#include <glib.h>

namespace luciole {
  namespace {
    constexpr std::size_t kMostWords = 64;
    constexpr std::size_t kMostWordBytes = 4096;

    bool validWord(const std::string& word) { return word.size() <= kMostWordBytes && !word.contains('\0'); }

    // The bytes of the character a text begins with. A name of a file can be any bytes; one that belongs to no
    // character counts as one.
    std::size_t characterBytes(std::string_view text) {
      const auto character = g_utf8_get_char_validated(text.data(), static_cast<gssize>(text.size()));
      constexpr gunichar kInvalid = 0x110000;
      return character < kInvalid ? static_cast<std::size_t>(g_unichar_to_utf8(character, nullptr)) : 1;
    }

    // GLib's own patterns are for UTF-8 only.
    bool fits(std::string_view pattern, std::string_view name) {
      auto star = std::string_view::npos;
      std::size_t behind = 0; // where the text of the last star ends
      std::size_t at = 0;
      std::size_t in = 0;
      while (in < name.size()) {
        if (at < pattern.size() && pattern[at] == '*') {
          star = at++;
          behind = in;
        } else if (at < pattern.size() && pattern[at] == '?') {
          ++at;
          in += characterBytes(name.substr(in));
        } else if (at < pattern.size() && pattern[at] == name[in]) {
          ++at;
          ++in;
        } else if (star != std::string_view::npos) {
          behind += characterBytes(name.substr(behind));
          in = behind;
          at = star + 1;
        } else {
          return false;
        }
      }
      return pattern.find_first_not_of('*', at) == std::string_view::npos;
    }
  } // namespace

  bool validTextFormatter(const TextFormatter& formatter) {
    const auto& [files, command, onSave] = formatter;
    return !files.empty()
        && files.size() <= kMostWords
        && std::ranges::all_of(files, [](const auto& name) { return !name.empty() && validWord(name); })
        && !command.empty()
        && command.size() <= kMostWords
        && std::ranges::all_of(command, validWord)
        && !command.front().empty()
        && (command.front().starts_with('/') || !command.front().contains('/'));
  }

  std::vector<std::string> doubtsAbout(const TextFormatters& formatters) {
    std::vector<std::string> out;
    for (const auto& formatter : formatters) {
      for (const auto& pattern : formatter.files) {
        if (pattern.contains('/')) {
          out.push_back(std::format("'{}' fits no file: names are compared without their folder", pattern));
        } else if (pattern.contains('{') || pattern.contains('[')) {
          out.push_back(
              std::format("'{}' fits only a name with these brackets in it: list one pattern for each kind", pattern)
          );
        }
      }
    }
    return out;
  }

  const TextFormatter* textFormatterFor(const TextFormatters& formatters, std::string_view fileName) {
    const auto matches = [&](const std::string& pattern) { return fits(pattern, fileName); };
    const auto at = std::ranges::find_if(formatters, [&](const TextFormatter& formatter) {
      return std::ranges::any_of(formatter.files, matches);
    });
    return at != formatters.end() ? &*at : nullptr;
  }
} // namespace luciole
