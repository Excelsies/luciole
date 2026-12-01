#pragma once

#include "ui/workbench/column_preview_loads.h"

#include <functional>
#include <memory>

namespace luciole {
  // A model in the column preview, for Mesh: read in the provider process and shown in the orbit view, with the
  // count of its triangles in the facts. A model that cannot be read, is too large or uses compression this build
  // does not read says so in a sentence and a badge.
  std::unique_ptr<ColumnPreviewLoad>
  startMeshLoad(ColumnPreviewView& view, const ColumnPreviewRequest& request, std::function<void()> frameNeeded);
} // namespace luciole
