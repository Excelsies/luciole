#pragma once

#include "ui/workbench/column_preview_loads.h"

#include <functional>
#include <memory>

namespace luciole {
  class ThumbnailService;

  // A video or sound file in the column preview's media view, for Media: playback controls under the picture, which is
  // the still `thumbnails` makes (a poster, or a sound file's cover) until Play and the decoded frames after. The
  // header's text size sets the controls' text; the preview size zooms the picture the same way a still picture
  // zooms, and a larger step asks for a larger poster, up to the size the still service makes of such a file.
  std::unique_ptr<ColumnPreviewLoad> startMediaLoad(
      ColumnPreviewView& view, const ColumnPreviewRequest& request, ThumbnailService* thumbnails,
      std::function<void()> frameNeeded
  );
} // namespace luciole
