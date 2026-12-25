#include "config/text_formatters.h"

#include <algorithm>
#include <cstddef>
#include <glib.h>

namespace luciole {
  namespace {
    constexpr std::size_t kMostWords = 64;
    constexpr std::size_t kMostWordBytes = 4096;

    bool validWord(const std::string& word) { return word.size() <= kMostWordBytes && !word.contains('\0'); }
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

  const TextFormatter* textFormatterFor(const TextFormatters& formatters, std::string_view fileName) {
    const std::string name(fileName);
    const auto matches = [&](const std::string& pattern) {
      return g_pattern_match_simple(pattern.c_str(), name.c_str()) != FALSE;
    };
    const auto at = std::ranges::find_if(formatters, [&](const TextFormatter& formatter) {
      return std::ranges::any_of(formatter.files, matches);
    });
    return at != formatters.end() ? &*at : nullptr;
  }
} // namespace luciole
