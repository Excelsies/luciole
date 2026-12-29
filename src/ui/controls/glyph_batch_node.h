#pragma once

#include "render/core/color.h"
#include "render/core/texture_handle.h"
#include "render/scene/custom_draw_node.h"
#include "ui/controls/glyph_batch_program.h"
#include "ui/signal.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace luciole {
  class GlyphAtlas;
  struct GlyphSlot;
} // namespace luciole

// Rectangles and characters from one atlas, drawn in the order they were added with one draw call. Places are device
// pixels from the node's top left. The atlas is shared and may give the places of a mesh away: such a mesh draws
// nothing until it is filled again.
class GlyphBatchNode final : public CustomDrawNode {
public:
  GlyphBatchNode();

  // Starts an empty mesh of characters of this atlas, which has its texture. `scale` is the device pixels of a
  // logical one.
  void begin(luciole::GlyphAtlas& atlas, double scale);
  void addRect(double x, double y, double width, double height, const Color& color);
  // The character's cell starts at x, y. A colored character keeps its colors.
  void addGlyph(const luciole::GlyphSlot& slot, double x, double y, const Color& color);
  // The mesh is complete: it is drawn from now on.
  void end();
  // Draws nothing and holds no memory until the next mesh.
  void clear();

  std::size_t quads() const noexcept { return m_vertices.size() / 6; }

  void draw(RenderBackend& backend, const CustomDrawContext& context) const override;

private:
  struct Quad {
    double x0, y0, x1, y1;
    float u0, v0, u1, v1;
  };
  void add(const Quad& quad, const Color& color);

  std::vector<GlyphVertex> m_vertices;
  TextureId m_texture;
  float m_white = 0;
  double m_scale = 1;
  bool m_voided = false; // the atlas gave the places away
  Signal<>::ScopedConnection m_watch;
  std::uint64_t m_revision = 0;
  mutable std::shared_ptr<GlyphBatchBuffer> m_buffer;
};
