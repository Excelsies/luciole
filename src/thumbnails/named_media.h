#pragma once

#include <string_view>

namespace luciole {
  // Text types the "text/" prefix does not cover, key and certificate containers, and the +json and +xml suffixes.
  bool isTextContentType(std::string_view type);

  enum class NamedMedia { None, Video, Audio };

  // Whether a file is played by its name: the system's type is none, an octet stream or an application type that is
  // not text or a PDF, and the name says video or audio. An empty file is not media, and a type that already says video
  // or audio is not decided by the name.
  NamedMedia namedMedia(std::string_view type, std::string_view name);
} // namespace luciole
