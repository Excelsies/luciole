#include "fs/picture_kind_name.h"

#include "i18n/i18n.h"

#include <array>

namespace luciole {
  namespace {
    struct Kind {
      const char* key; // the catalog key of the name
      std::array<std::string_view, 3> types;
    };

    // Every type the application reads itself (own_picture.cpp, zip_picture.cpp) or has ImageMagick read
    // (magick_picture.cpp), each format under the type names that reach a reader.
    constexpr std::array kKinds{
        Kind{"file-type.picture.farbfeld", {"image/x-farbfeld", "image/farbfeld", ""}},
        Kind{"file-type.picture.pam", {"image/x-portable-arbitrarymap", "", ""}},
        Kind{"file-type.picture.pfm", {"image/x-pfm", "", ""}},
        Kind{"file-type.picture.pcx", {"image/vnd.zbrush.pcx", "image/x-pcx", ""}},
        Kind{"file-type.picture.sgi", {"image/x-sgi", "image/sgi", "image/x-rgb"}},
        Kind{"file-type.picture.sun-raster", {"image/x-cmu-raster", "image/x-sun-raster", ""}},
        Kind{"file-type.picture.wbmp", {"image/vnd.wap.wbmp", "", ""}},
        Kind{"file-type.picture.xbm", {"image/x-xbitmap", "image/x-xbm", ""}},
        Kind{"file-type.picture.xwd", {"image/x-xwindowdump", "", ""}},
        Kind{"file-type.picture.fits", {"image/fits", "", ""}},
        Kind{"file-type.picture.dpx", {"image/dpx", "", ""}},
        Kind{"file-type.picture.krita", {"image/x-krita", "", ""}},
        Kind{"file-type.picture.openraster", {"image/openraster", "", ""}},
        Kind{"file-type.picture.miff", {"image/x-miff", "", ""}},
        Kind{"file-type.picture.photoshop", {"image/vnd.adobe.photoshop", "image/x-psd", ""}},
        Kind{"file-type.picture.jng", {"image/x-jng", "", ""}},
        Kind{"file-type.picture.photo-cd", {"image/x-photo-cd", "", ""}},
        Kind{"file-type.picture.pict", {"image/x-pict", "", ""}},
    };
  } // namespace

  std::optional<std::string> pictureKindName(std::string_view mime) {
    for (const auto& kind : kKinds) {
      for (const auto type : kind.types) {
        if (!type.empty() && type == mime) {
          return i18n::tr(kind.key);
        }
      }
    }
    return std::nullopt;
  }
} // namespace luciole
