#pragma once

#include "formats/ascii.h"

#include <algorithm>
#include <ranges>
#include <string>
#include <string_view>

namespace luciole::formats {
  // The text after the last dot of a file name, in lower case; empty when the dot is first or last or missing.
  inline std::string lowerExtension(std::string_view name) {
    const auto dot = name.rfind('.');
    if (dot == std::string_view::npos || dot == 0 || dot + 1 >= name.size()) {
      return {};
    }
    std::string extension(name.substr(dot + 1));
    std::ranges::transform(extension, extension.begin(), toAsciiLower);
    return extension;
  }

  // Whether `word` is one of the space separated words in `words`.
  inline bool wordListed(std::string_view words, std::string_view word) {
    return !word.empty() && std::ranges::any_of(std::views::split(words, ' '), [&](auto part) {
      return std::string_view(part.begin(), part.end()) == word;
    });
  }
} // namespace luciole::formats
