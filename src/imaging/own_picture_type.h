#pragma once

#include <optional>
#include <string_view>

namespace luciole {
  // The type name of a picture the application reads itself or has ImageMagick read, for a file the system does not
  // type as a picture: Krita, FITS, PAM and MIFF files, which it calls an application type, a ZIP archive or plain
  // text. A type that
  // names the format is enough; a type that says little (none, an octet stream, plain text, a ZIP archive) needs the
  // file's name to say it. None for any other file, and for a type that is a picture already.
  std::optional<std::string_view> ownPictureType(std::string_view systemType, std::string_view fileName);
} // namespace luciole
