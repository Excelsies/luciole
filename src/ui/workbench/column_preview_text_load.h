#pragma once

#include "ui/workbench/column_preview_loads.h"

#include <functional>
#include <memory>

namespace luciole {
  class TextTileService;

  // Colored lines of a file as text, and the hex dump of bytes that are not text. `sniffed`: the file's type does not
  // say text, so bytes that are not text send it back to the page's own preview instead of showing them as hex.
  std::unique_ptr<ColumnPreviewLoad> startTextLoad(
      ColumnPreviewView& view, const ColumnPreviewRequest& request, TextTileService& service,
      std::function<void()> frameNeeded, bool sniffed
  );
} // namespace luciole
