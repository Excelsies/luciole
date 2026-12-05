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
    };

    constexpr std::array kFormats{
        Format{"image/x-krita", "application/x-krita", "kra", "application/zip application/octet-stream"},
        Format{"image/fits", "application/fits", "fits fts fit", "application/octet-stream text/plain"},
        Format{"image/x-portable-arbitrarymap", "", "pam", "application/octet-stream text/plain"},
        Format{"image/x-miff", "", "miff", "application/octet-stream text/plain"},
    };
  } // namespace

  std::optional<std::string_view> ownPictureType(std::string_view systemType, std::string_view fileName) {
    const auto extension = formats::lowerExtension(fileName);
    for (const auto& format : kFormats) {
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
