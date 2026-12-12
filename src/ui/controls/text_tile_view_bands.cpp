#include "ui/controls/text_tile_view_bands.h"

#include "ui/controls/box.h"
#include "ui/palette.h"

#include <algorithm>
#include <cmath>

namespace luciole::text_tile_view {
  SelectionBands::SelectionBands(Node& layer) : m_layer(layer) {}

  SelectionBands::~SelectionBands() = default;

  void SelectionBands::set(const std::vector<TextBox>& boxes) {
    const auto count = std::min(boxes.size(), kMaxBands);
    m_boxes.assign(boxes.begin(), boxes.begin() + static_cast<std::ptrdiff_t>(count));
    while (m_nodes.size() < count) {
      auto band = std::make_unique<Box>();
      band->setHitTestVisible(false);
      band->setRadius(0.0F);
      band->setFill(colorSpecFromRole(ColorRole::PrimaryContainer, kBandAlpha));
      m_nodes.push_back(static_cast<Box*>(m_layer.addChild(std::move(band))));
    }
    for (std::size_t i = 0; i < m_nodes.size(); ++i) {
      m_nodes[i]->setVisible(i < count);
    }
    m_layer.markLayoutDirty();
  }

  void SelectionBands::place(double scale, float scrollX, float scrollY) {
    const double s = std::isfinite(scale) && scale > 0 ? scale : 1.0;
    const double offsetX = std::round(scrollX * s);
    const double offsetY = std::round(scrollY * s);
    for (std::size_t i = 0; i < m_boxes.size(); ++i) {
      const auto& box = m_boxes[i];
      const double left = std::floor(box.x - offsetX);
      const double top = std::floor(box.y - offsetY);
      const double right = std::ceil(box.x + box.width - offsetX);
      const double bottom = std::ceil(box.y + box.height - offsetY);
      m_nodes[i]->setPosition(static_cast<float>(left / s), static_cast<float>(top / s));
      m_nodes[i]->setFrameSize(static_cast<float>((right - left) / s), static_cast<float>((bottom - top) / s));
    }
  }

  TextBox SelectionBands::rect(std::size_t index) const {
    if (index >= m_boxes.size()) {
      return {};
    }
    const auto& node = *m_nodes[index];
    return {.x = node.x(), .y = node.y(), .width = node.width(), .height = node.height()};
  }
} // namespace luciole::text_tile_view
