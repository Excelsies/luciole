#pragma once

#include <optional>
#include <string_view>

namespace luciole {
  // The type name of a picture the application reads itself or has ImageMagick read, for a file the system does not
  // type as a picture: Krita, FITS, PAM and MIFF files, which it calls an application type, a ZIP archive or an octet
  // stream. A type that names the format is enough; a type that says little (none, an octet stream, and for Krita a ZIP
  // archive) needs the file's name to say it. None for any other file, plain text included, and for a type that is a
  // picture already.
  std::optional<std::string_view> ownPictureType(std::string_view systemType, std::string_view fileName);

  // The type of the reader the name alone gives, whatever the system's type: for a file whose bytes may be text to the
  // system (a PAM or MIFF file is) and whose reader refuses a text file at its first line. None for other names, and
  // for a name the system's type claims for another kind of file (.fit).
  std::optional<std::string_view> namedOwnPictureType(std::string_view fileName);

  // The type a name that is refused as a picture's name gives when the bytes say so: .fit is FITS only where the file
  // starts with the FITS signature, since Garmin activity files carry the name too. For a file the system types as
  // FITS, plain text, an octet stream or not at all; None for other names and types. Its caller must check the bytes.
  std::optional<std::string_view> namedOnlyWithSignature(std::string_view systemType, std::string_view fileName);
} // namespace luciole
