#pragma once

#include <cstdint>
#include <string_view>

namespace luciole {
  // Where a file goes: Text when the name's kind or the type says text (playlists included), Unknown when the system
  // named no type, Other for everything else, including pictures, sound, video, PDF and fonts.
  enum class TextRoute : std::uint8_t { Text, Unknown, Other };

  TextRoute textRoute(std::string_view name, std::string_view contentType);

  // Types known to hold binary data that no reader of the text engine would show.
  bool knownBinaryContentType(std::string_view type);
} // namespace luciole
