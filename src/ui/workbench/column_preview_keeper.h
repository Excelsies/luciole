#pragma once

#include "render/scene/input_area.h"
#include "render/scene/node.h"

#include <algorithm>

namespace luciole {
  // Holds the view's parts and stands behind every control in them: where no control takes a press, this takes it,
  // and a press on an area that does not ask for the keyboard leaves it where it was.
  class ColumnPreviewKeeper final : public InputArea {
  protected:
    LayoutSize doMeasure(Renderer& renderer, const LayoutConstraints& constraints) override {
      // Fills a bounded space; with a side unbounded, that side is as large as the parts.
      LayoutSize parts{};
      if (!constraints.hasMaxWidth || !constraints.hasMaxHeight) {
        for (const auto& child : children()) {
          const auto size = child->measure(renderer, constraints);
          parts = {std::max(parts.width, size.width), std::max(parts.height, size.height)};
        }
      }
      return constraints.constrain(
          {constraints.hasMaxWidth ? constraints.maxWidth : parts.width,
           constraints.hasMaxHeight ? constraints.maxHeight : parts.height}
      );
    }
    void doLayout(Renderer& renderer) override {
      for (const auto& child : children()) {
        child->arrange(renderer, {0, 0, width(), height()});
      }
    }
  };

} // namespace luciole
