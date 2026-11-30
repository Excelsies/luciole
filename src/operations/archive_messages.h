#pragma once

#include <string_view>

namespace luciole {
  // Sentences of the archive reader that other parts recognize by their words.
  inline constexpr std::string_view kSevenZipNeeded =
      "Encrypted 7z and RAR archives need the 7-Zip command (7zz or 7z) installed.";
  inline constexpr std::string_view kMultipartRar = "Multipart RAR archives are not supported yet.";
} // namespace luciole
