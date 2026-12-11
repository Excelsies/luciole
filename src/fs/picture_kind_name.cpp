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
        Kind{"fs.picture-kind-name.farbfeld-picture", {"image/x-farbfeld", "image/farbfeld", ""}},
        Kind{"fs.picture-kind-name.pam-picture", {"image/x-portable-arbitrarymap", "", ""}},
        Kind{"fs.picture-kind-name.pfm-picture", {"image/x-pfm", "", ""}},
        Kind{"fs.picture-kind-name.pcx-picture", {"image/vnd.zbrush.pcx", "image/x-pcx", ""}},
        Kind{"fs.picture-kind-name.sgi-picture", {"image/x-sgi", "image/sgi", "image/x-rgb"}},
        Kind{"fs.picture-kind-name.sun-raster-picture", {"image/x-cmu-raster", "image/x-sun-raster", ""}},
        Kind{"fs.picture-kind-name.wbmp-picture", {"image/vnd.wap.wbmp", "", ""}},
        Kind{"fs.picture-kind-name.xbm-picture", {"image/x-xbitmap", "image/x-xbm", ""}},
        Kind{"fs.picture-kind-name.xwd-picture", {"image/x-xwindowdump", "", ""}},
        Kind{"fs.picture-kind-name.fits-picture", {"image/fits", "", ""}},
        Kind{"fs.picture-kind-name.dpx-picture", {"image/dpx", "", ""}},
        Kind{"fs.picture-kind-name.krita-picture", {"image/x-krita", "", ""}},
        Kind{"fs.picture-kind-name.openraster-picture", {"image/openraster", "", ""}},
        Kind{"fs.picture-kind-name.miff-picture", {"image/x-miff", "", ""}},
        Kind{"fs.picture-kind-name.photoshop-picture", {"image/vnd.adobe.photoshop", "image/x-psd", ""}},
        Kind{"fs.picture-kind-name.jng-picture", {"image/x-jng", "", ""}},
        Kind{"fs.picture-kind-name.photo-cd-picture", {"image/x-photo-cd", "", ""}},
        Kind{"fs.picture-kind-name.macintosh-pict-picture", {"image/x-pict", "", ""}},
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
