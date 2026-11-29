#include "ui/workbench/column_preview_notice.h"

#include "formats/ascii.h"
#include "thumbnails/mesh_preview.h"

#include <algorithm>
#include <array>
#include <format>
#include <ranges>

namespace luciole {
  namespace {
    constexpr std::string_view kUnsupported = "Unsupported";

    struct PictureRow {
      std::string_view extensions; // space separated, lowercase
      std::string_view picture;    // with its article
    };

    // Picture formats whose files the system does not type as images, or types as text.
    constexpr std::array kPictureFormats{
        PictureRow{"kra", "a Krita picture"},         PictureRow{"fits fts", "a FITS picture"},
        PictureRow{"miff", "an ImageMagick picture"}, PictureRow{"pam", "a PAM picture"},
        PictureRow{"mng", "an MNG animation"},
    };

    std::string extensionOf(std::string_view name) {
      const auto dot = name.rfind('.');
      std::string extension(dot == std::string_view::npos || dot == 0 ? std::string_view{} : name.substr(dot + 1));
      std::ranges::transform(extension, extension.begin(), formats::toAsciiLower);
      return extension;
    }

    PreviewNotice cannotShow(std::string_view what) {
      return {std::format("This is {}, which this build cannot show.", what), std::string(kUnsupported)};
    }
  } // namespace

  std::optional<PreviewNotice> unsupportedFormatNotice(std::string_view fileName) {
    if (const auto model = modelFormat(fileName); model && !model->reader) {
      return cannotShow(model->model);
    }
    const auto extension = extensionOf(fileName);
    const auto* const row = std::ranges::find_if(kPictureFormats, [&](const PictureRow& candidate) {
      return std::ranges::any_of(std::views::split(candidate.extensions, ' '), [&](auto word) {
        return std::string_view(word.begin(), word.end()) == extension;
      });
    });
    return row != kPictureFormats.end() ? std::optional(cannotShow(row->picture)) : std::nullopt;
  }

  PreviewNotice unsupportedPictureNotice() {
    return {"This picture format is not supported.", std::string(kUnsupported)};
  }

  PreviewNotice unreadablePictureNotice() { return {"This picture could not be read.", "Read error"}; }

  PreviewNotice largePictureNotice() { return {"This picture is too large to preview.", "Too large"}; }
} // namespace luciole
