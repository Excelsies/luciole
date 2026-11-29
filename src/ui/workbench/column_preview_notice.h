#pragma once

#include "ui/workbench/column_preview_loads.h"

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace luciole {
  // A sentence a column preview shows in place of a file's content, with the short label for the header.
  struct PreviewNotice {
    std::string sentence;
    std::string badge;
  };

  // For a file named as a format the previews know but this build cannot show: a 3D model format without a reader
  // (see modelFormat) or a picture format that is not typed as an image, such as Krita, FITS, MIFF and PAM files.
  // "This is an FBX model, which this build cannot show." with the badge "Unsupported". None for any other name.
  std::optional<PreviewNotice> unsupportedFormatNotice(std::string_view fileName);

  // What a picture the decoder refused says: no loader for its format, a decoder error, or a size past what is
  // decoded. "This picture format is not supported." ("Unsupported"), "This picture could not be read." ("Read
  // error") and "This picture is too large to preview." ("Too large").
  PreviewNotice unsupportedPictureNotice();
  PreviewNotice unreadablePictureNotice();
  PreviewNotice largePictureNotice();

  // The load for a ColumnPreviewKind::Notice file: at once the sentence and badge of unsupportedFormatNotice for its
  // name, with the status Failed. Throws std::invalid_argument for a name that has none.
  std::unique_ptr<ColumnPreviewLoad>
  startNoticeLoad(ColumnPreviewView& view, const ColumnPreviewRequest& request, std::function<void()> frameNeeded);
} // namespace luciole
