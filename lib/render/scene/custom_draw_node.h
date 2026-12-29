#pragma once

#include "render/core/mat3.h"
#include "render/scene/node.h"

#include <cstdint>

class RenderBackend;

struct CustomDrawContext {
  // Surface size in logical pixels.
  float surfaceWidth = 0.0F;
  float surfaceHeight = 0.0F;
  // Buffer pixels per logical pixel.
  float pixelScaleX = 1.0F;
  float pixelScaleY = 1.0F;
  Mat3 transform = Mat3::identity();
  // Node opacity multiplied by every ancestor's.
  float opacity = 1.0F;
  float width = 0.0F;
  float height = 0.0F;
  bool operator==(const CustomDrawContext&) const = default;
};

// A node that paints itself through the backend instead of a built-in primitive. RenderContext
// calls draw() during Render with the clip already applied; children render afterwards as usual.
// Shader state lives in a RenderExtension fetched with RenderBackend::extension<T>().
class CustomDrawNode : public Node {
public:
  CustomDrawNode() : Node(NodeType::CustomDraw) {}

  virtual void draw(RenderBackend& backend, const CustomDrawContext& context) const = 0;

  // Says that draw() only calls the backend's drawRect, drawImage, drawGlyph and drawSpinner, so the frame can keep
  // those draws like any built-in primitive's.
  virtual bool drawsPrimitivesOnly() const noexcept { return false; }

  // Names what draw() paints: two draws with the same revision and an equal context give the same pixels, and stay
  // inside the scissor. 0, the default, is for paint that says nothing about itself: every frame that holds such a
  // node redraws the whole surface.
  std::uint64_t paintRevision() const noexcept { return m_paintRevision; }

protected:
  // Gives the paint a new revision, one no other node had. A node that uses revisions calls this in its constructor
  // and on every change that draw() can see besides its context.
  void notePaintChanged() noexcept {
    static std::uint64_t next = 0;
    m_paintRevision = ++next;
  }

private:
  std::uint64_t m_paintRevision = 0;
};
