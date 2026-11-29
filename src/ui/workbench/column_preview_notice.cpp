#include "ui/workbench/column_preview_notice.h"

#include "formats/ascii.h"
#include "thumbnails/mesh_preview.h"
#include "ui/workbench/column_preview_view.h"

#include <algorithm>
#include <array>
#include <format>
#include <ranges>
#include <stdexcept>
#include <utility>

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

    // The sentence for a format this build knows by name and cannot show.
    class NoticeLoad final : public ColumnPreviewLoad {
    public:
      NoticeLoad(ColumnPreviewView& view, const ColumnPreviewRequest& request, std::function<void()> frameNeeded)
          : ColumnPreviewLoad(view, std::move(frameNeeded)) {
        const auto notice = unsupportedFormatNotice(request.entry.name);
        if (!notice) {
          throw std::invalid_argument("a notice preview needs a file named as a format known by name");
        }
        fail(notice->sentence, notice->badge);
        needFrame();
      }
      NoticeLoad(const NoticeLoad&) = delete;
      NoticeLoad& operator=(const NoticeLoad&) = delete;
      NoticeLoad(NoticeLoad&&) = delete;
      NoticeLoad& operator=(NoticeLoad&&) = delete;

      void setSize(float /*textSize*/, float /*scale*/) override {} // the view draws the sentence at the size
    };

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

  std::unique_ptr<ColumnPreviewLoad>
  startNoticeLoad(ColumnPreviewView& view, const ColumnPreviewRequest& request, std::function<void()> frameNeeded) {
    return std::make_unique<NoticeLoad>(view, request, std::move(frameNeeded));
  }
} // namespace luciole
