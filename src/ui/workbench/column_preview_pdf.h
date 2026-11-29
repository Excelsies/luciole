#pragma once

#include "ui/workbench/column_preview_loads.h"

#include <functional>
#include <memory>

namespace luciole {
  class ThumbnailService;

  // A PDF in the column preview, for Pdf: every page, stacked and scrolled like a document, each rendered when it
  // comes into view (see PdfPagesView), with the Details card after the last page. The size control zooms the pages,
  // 100% being a page as wide as the pane. The file is read in the provider process, never in this one; a document
  // that is encrypted, damaged or too large for `thumbnails`' size limit says so in a sentence and a badge, and a
  // file that is not local fails the same way. Without `thumbnails` the limit is the default one.
  std::unique_ptr<ColumnPreviewLoad> startPdfLoad(
      ColumnPreviewView& view, const ColumnPreviewRequest& request, ThumbnailService* thumbnails,
      std::function<void()> frameNeeded
  );
} // namespace luciole
