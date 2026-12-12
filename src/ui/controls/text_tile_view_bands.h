#pragma once

#include "imaging/text_tile_renderer.h"
#include "imaging/text_tile_service.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

class Box;
class Node;

namespace luciole::text_tile_view {
  // The share of its color a selection band lays over the tiles. Tiles are opaque, so the bands lie over them.
  inline constexpr float kBandAlpha = 0.5F;

  using SelectedRange = std::pair<TextPosition, TextPosition>;

  // What a query to the service asked for, and so what the bands show once it is answered.
  struct BandKey {
    std::uint64_t revision = 0;
    std::optional<SelectedRange> range;
    int top = 0; // device rows [top, bottom) of the layout the boxes were asked for
    int bottom = 0;
    bool operator==(const BandKey&) const = default;
  };

  // The pointer's wish to learn the position under a point.
  struct Locate {
    enum class Kind : std::uint8_t { Press, Drag };
    Kind kind = Kind::Press;
    bool extend = false; // a press with Shift: the anchor stays
    std::pair<double, double> point; // logical pixels from the document's top left
    bool operator==(const Locate&) const = default;
  };

  // The boxes of a selection as nodes of `layer`, from a pool that grows with the boxes up to kMaxBands.
  class SelectionBands {
  public:
    static constexpr std::size_t kMaxBands = 1024; // boxes past it are not drawn

    explicit SelectionBands(Node& layer);
    ~SelectionBands();
    SelectionBands(const SelectionBands&) = delete;
    SelectionBands& operator=(const SelectionBands&) = delete;

    // The boxes to show, in device pixels from the document's top left.
    void set(const std::vector<TextBox>& boxes);
    void clear() { set({}); }
    // Places the nodes of a layout drawn at `scale`, scrolled by logical pixels, on whole device pixels.
    void place(double scale, float scrollX, float scrollY);

    std::size_t count() const noexcept { return m_boxes.size(); }
    std::size_t poolSize() const noexcept { return m_nodes.size(); }
    // Logical pixels in the layer, as last placed.
    TextBox rect(std::size_t index) const;

  private:
    Node& m_layer;
    std::vector<Box*> m_nodes;
    std::vector<TextBox> m_boxes;
  };
} // namespace luciole::text_tile_view
