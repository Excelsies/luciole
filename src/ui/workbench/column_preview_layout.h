#pragma once

#include "model/thumbnail_options.h"
#include "ui/style.h"
#include "ui/surface_shadow.h"

#include <algorithm>
#include <cmath>

namespace luciole {
  // Room above and below the picture for its drop shadow, which the scroll view would otherwise clip.
  inline constexpr float kColumnImageInset = static_cast<float>(surface_shadow::kBlurRadius);

  // A Workbench preview slot's picture: its box in the slot and the texture side to request for it.
  struct ColumnImageLayout {
    float width, height;
    int pixels;
  };

  // The box takes the slot's width and follows the picture's shape, however tall that makes it: the page scrolls.
  // The texture is the picture fitted into that box, at the output scale and the zoom, up to the preview limit. The
  // box is the picture's at 100%; the owner draws the zoom inside it. A zoom that is not positive and finite is 1.
  inline ColumnImageLayout
  columnImageLayout(int sourceWidth, int sourceHeight, float width, float scale, float zoom = 1) {
    const float budget = std::max(40.0F, width - Style::spaceMd * 2 - Style::scrollbarWidth - Style::scrollbarGap);
    const bool known = sourceWidth > 0 && sourceHeight > 0;
    const float boxHeight =
        std::max(known ? budget * static_cast<float>(sourceHeight) / static_cast<float>(sourceWidth) : 96.0F, 48.0F);
    const float extent = known ? budget * std::max(1.0F, boxHeight / budget) : budget;
    const float factor = std::isfinite(zoom) && zoom > 0 ? zoom : 1.0F;
    const int pixels = static_cast<int>(
        std::ceil(std::clamp(extent * factor * std::max(0.01F, scale), 1.0F, static_cast<float>(kMaxPreviewImageSide)))
    );
    return {budget, boxHeight, pixels};
  }
} // namespace luciole
