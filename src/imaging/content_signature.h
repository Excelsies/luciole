#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace luciole {
  // How many of a file's first bytes the signatures are matched against.
  inline constexpr std::size_t kContentHeadBytes = 4096;

  // Which loader of the previews shows a format.
  enum class ContentClass : std::uint8_t {
    Picture,
    AnimatedPicture, // a type whose frames may move: GIF, PNG, WebP, AVIF
    Pdf,
    Video,
    Audio,
    Document,    // Word or OpenDocument text
    Spreadsheet, // XLSX or ODS
    Archive,
    Model, // a 3D model with a reader: glTF binary, PLY
    Font,
    Text,
  };

  struct DetectedContent {
    std::string_view mime; // the system's type name for the format, which the loaders go by
    ContentClass kind;
    std::string_view phraseKey; // the catalog key of the format named with its article: "a PDF document"
  };

  // The format the first bytes of a file name, or none. Signatures first, from the formats the previews can show; UTF-8
  // text, or text with a byte order mark, last.
  std::optional<DetectedContent> detectContent(std::string_view head);

  // The part of detectContent for PAM, FITS and MIFF pictures, in content_signature_own.cpp.
  std::optional<DetectedContent> detectOwnPicture(std::string_view head);
} // namespace luciole
