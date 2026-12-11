#include "imaging/own_picture_type.h"

#include "formats/extension.h"

#include <array>

namespace luciole {
  namespace {
    struct Format {
      std::string_view type;       // the type the readers are chosen by
      std::string_view named;      // the system's type that names the format
      std::string_view extensions; // space separated, lowercase
      std::string_view vague;      // the system's types that need the name, space separated
      std::string_view refused;    // names of other files that the system's type claims for the format, never read
    };

    constexpr std::array kFormats{
        Format{"image/x-krita", "application/x-krita", "kra", "application/zip application/octet-stream", ""},
        Format{"image/fits", "application/fits", "fits fts", "application/octet-stream", "fit"},
        Format{"image/x-portable-arbitrarymap", "", "pam", "application/octet-stream", ""},
        Format{"image/x-miff", "", "miff", "application/octet-stream", ""},
    };
  } // namespace

  std::optional<std::string_view> namedOwnPictureType(std::string_view fileName) {
    const auto extension = formats::lowerExtension(fileName);
    for (const auto& format : kFormats) {
      if (!formats::wordListed(format.refused, extension) && formats::wordListed(format.extensions, extension)) {
        return format.type;
      }
    }
    return std::nullopt;
  }

  std::optional<std::string_view> namedOnlyWithSignature(std::string_view systemType, std::string_view fileName) {
    const auto extension = formats::lowerExtension(fileName);
    for (const auto& format : kFormats) {
      const bool typed = systemType.empty()
          || systemType == "text/plain"
          || systemType == format.named
          || systemType == format.type
          || formats::wordListed(format.vague, systemType);
      if (typed && formats::wordListed(format.refused, extension)) {
        return format.type;
      }
    }
    return std::nullopt;
  }

  std::optional<std::string_view> ownPictureType(std::string_view systemType, std::string_view fileName) {
    const auto extension = formats::lowerExtension(fileName);
    for (const auto& format : kFormats) {
      if (formats::wordListed(format.refused, extension)) {
        continue; // a Garmin activity file is .fit, which the system calls FITS: its bytes decide
      }
      if (!format.named.empty() && systemType == format.named) {
        return format.type;
      }
      const bool vague = systemType.empty() || formats::wordListed(format.vague, systemType);
      if (vague && formats::wordListed(format.extensions, extension)) {
        return format.type;
      }
    }
    return std::nullopt;
  }
} // namespace luciole
