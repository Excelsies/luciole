#pragma once

#include "render/core/color.h"
#include "render/scene/node.h"
#include "render/scene/rect_node.h"
#include "test_check.h"
#include "ui/controls/progress_bar.h"

#include <optional>

namespace luciole::test {
  // The track color of the first share bar inside `node`: the first rectangle of its progress bar; none without one.
  inline std::optional<Color> shareTrackOf(const Node& node) {
    for (const auto& child : node.children()) {
      if (dynamic_cast<const ProgressBar*>(child.get()) != nullptr) {
        for (const auto& part : child->children()) {
          if (const auto* track = dynamic_cast<const RectNode*>(part.get())) {
            return track->style().fill;
          }
        }
      }
      if (const auto found = shareTrackOf(*child)) {
        return found;
      }
    }
    return std::nullopt;
  }
} // namespace luciole::test
