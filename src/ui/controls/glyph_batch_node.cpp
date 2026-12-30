#include "ui/controls/glyph_batch_node.h"

#include "render/backend/render_backend.h"
#include "ui/controls/glyph_atlas.h"

#include <algorithm>
#include <cmath>

namespace {
  std::uint8_t channel(float value) {
    return static_cast<std::uint8_t>(std::lround(std::clamp(value, 0.0F, 1.0F) * 255.0F));
  }
} // namespace

GlyphBatchNode::GlyphBatchNode() { notePaintChanged(); }

void GlyphBatchNode::begin(luciole::GlyphAtlas& atlas, double scale) {
  m_vertices.clear();
  m_texture = atlas.texture().id;
  m_white = atlas.white();
  m_voided = false;
  m_watch = atlas.onVoided([this] {
    m_voided = true;
    notePaintChanged();
    markPaintDirty();
  });
  m_scale = scale > 0 ? scale : 1;
}

void GlyphBatchNode::add(const Quad& quad, const Color& color) {
  const std::array<std::uint8_t, 4> premultiplied{
      channel(color.r * color.a), channel(color.g * color.a), channel(color.b * color.a), channel(color.a)
  };
  const auto corner = [&](double x, double y, float u, float v) {
    return GlyphVertex{
        .x = static_cast<float>(x / m_scale),
        .y = static_cast<float>(y / m_scale),
        .u = u,
        .v = v,
        .color = premultiplied,
    };
  };
  const auto a = corner(quad.x0, quad.y0, quad.u0, quad.v0);
  const auto b = corner(quad.x1, quad.y0, quad.u1, quad.v0);
  const auto c = corner(quad.x0, quad.y1, quad.u0, quad.v1);
  const auto d = corner(quad.x1, quad.y1, quad.u1, quad.v1);
  m_vertices.insert(m_vertices.end(), {a, b, c, c, b, d});
}

void GlyphBatchNode::addRect(double x, double y, double width, double height, const Color& color) {
  if (width > 0 && height > 0) {
    add({.x0 = x,
         .y0 = y,
         .x1 = x + width,
         .y1 = y + height,
         .u0 = m_white,
         .v0 = m_white,
         .u1 = m_white,
         .v1 = m_white},
        color);
  }
}

void GlyphBatchNode::addGlyph(const luciole::GlyphSlot& slot, double x, double y, const Color& color) {
  if (slot.width > 0) {
    add({.x0 = x + slot.left,
         .y0 = y + slot.top,
         .x1 = x + slot.left + slot.width,
         .y1 = y + slot.top + slot.height,
         .u0 = slot.u0,
         .v0 = slot.v0,
         .u1 = slot.u1,
         .v1 = slot.v1},
        slot.colored ? Color{.r = 1, .g = 1, .b = 1, .a = color.a} : color);
  }
}

void GlyphBatchNode::end() {
  ++m_revision;
  notePaintChanged();
  markPaintDirty();
}

void GlyphBatchNode::clear() {
  m_vertices = {};
  m_buffer.reset();
  m_watch.disconnect();
  end();
}

void GlyphBatchNode::draw(RenderBackend& backend, const CustomDrawContext& context) const {
  if (m_vertices.empty() || m_voided) {
    return;
  }
  auto& program = backend.extension<GlyphBatchProgram>();
  program.ensureInitialized();
  if (!m_buffer || m_buffer->program() != program.serial()) {
    m_buffer = program.createBuffer();
  }
  program.draw(
      *m_buffer, m_vertices, m_revision,
      GlyphBatchDraw{
          .surfaceWidth = context.surfaceWidth,
          .surfaceHeight = context.surfaceHeight,
          .transform = context.transform,
          .opacity = context.opacity,
          .texture = m_texture,
      }
  );
}
