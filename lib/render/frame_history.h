#pragma once

#include "render/backend/render_backend.h"
#include "render/core/mat3.h"
#include "render/core/render_styles.h"
#include "render/scene/custom_draw_node.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

// Buffer pixels as a few rectangles, origin at the bottom left as glScissor and eglSwapBuffersWithDamage take them.
// Rectangles that are cheaper to draw as one are joined, so the region may cover more than what was added, never less.
class PixelRegion {
public:
  static constexpr std::size_t kMaxRects = 8;

  static PixelRegion everything() {
    PixelRegion region;
    region.m_everything = true;
    return region;
  }

  void add(RenderScissor rect);
  void add(const PixelRegion& other);

  bool empty() const noexcept { return !m_everything && m_rects.empty(); }
  bool coversEverything() const noexcept { return m_everything; }
  // Empty when the region covers everything.
  std::span<const RenderScissor> rects() const noexcept { return m_rects; }

private:
  std::vector<RenderScissor> m_rects;
  bool m_everything = false;
};

// The draws of one frame in order, with every input that decides their pixels. The backend records into it instead of
// drawing, and play() makes the same draws afterwards.
class FrameRecording {
public:
  // Buffer and logical size of the surface the frame is for.
  struct Extent {
    float width = 0.0F;
    float height = 0.0F;
    float bufferWidth = 0.0F;
    float bufferHeight = 0.0F;
  };

  void begin(const Extent& extent);
  // The node whose draws follow. Only pairs draws of two frames for changedPixels(); never dereferenced.
  void setSource(const void* source) noexcept { m_source = source; }
  void setClip(const std::optional<RenderScissor>& clip) noexcept { m_clip = clip; }

  void rect(float surfaceWidth, float surfaceHeight, float width, float height, const RoundedRectStyle&, const Mat3&);
  void image(const RenderImageDraw& draw);
  void glyph(const RenderGlyphDraw& draw);
  void spinner(float surfaceWidth, float surfaceHeight, float width, float height, const SpinnerStyle&, const Mat3&);
  // `node` must outlive play().
  void custom(const CustomDrawNode& node, const CustomDrawContext& context);

  // Draws what touches `part`, or everything without one. The caller clips the backend to `part` and clears it.
  void play(RenderBackend& backend, const std::optional<RenderScissor>& part) const;

  std::size_t size() const noexcept { return m_entries.size(); }
  // Gives back memory that far exceeds what the draws take.
  void trim();

  // `region`, with rectangles joined, or everything, where that is estimated to take less time to play().
  PixelRegion cheapestParts(const PixelRegion& region) const;

  // Every pixel that can differ between the two frames.
  static PixelRegion changedPixels(const FrameRecording& before, const FrameRecording& after);

private:
  enum class Kind : std::uint8_t { Rect, Image, Glyph, Spinner, Custom };

  struct RectDraw {
    float surfaceWidth = 0.0F;
    float surfaceHeight = 0.0F;
    float width = 0.0F;
    float height = 0.0F;
    RoundedRectStyle style;
    Mat3 transform;
    bool operator==(const RectDraw&) const = default;
  };
  struct SpinnerDraw {
    float surfaceWidth = 0.0F;
    float surfaceHeight = 0.0F;
    float width = 0.0F;
    float height = 0.0F;
    SpinnerStyle style;
    Mat3 transform;
    bool operator==(const SpinnerDraw&) const = default;
  };
  struct CustomDraw {
    const CustomDrawNode* node = nullptr;
    CustomDrawContext context;
  };

  struct Entry {
    Kind kind = Kind::Rect;
    bool clipped = false;
    std::uint32_t index = 0; // into the vector of its kind
    const void* source = nullptr;
    std::uint64_t revision = 0; // of the texture or of the custom node's paint
    RenderScissor clip;
    RenderScissor bounds; // the pixels the draw can touch, inside its clip
  };

  // Of playing `part`, in pixels.
  std::int64_t cost(const RenderScissor& part) const;
  void push(Kind kind, std::size_t index, std::uint64_t revision, const RenderScissor& bounds);
  RenderScissor quadBounds(const Mat3& transform, float left, float top, float right, float bottom) const;
  RenderScissor surfaceBounds() const noexcept;
  RenderScissor clipBounds() const noexcept;
  static bool same(const FrameRecording& before, const Entry& a, const FrameRecording& after, const Entry& b);

  Extent m_extent;
  std::optional<RenderScissor> m_clip;
  const void* m_source = nullptr;
  // A custom draw that does not say whether its paint changed.
  bool m_hasUnknown = false;
  std::vector<Entry> m_entries;
  std::vector<RectDraw> m_rects;
  std::vector<RenderImageDraw> m_images;
  std::vector<RenderGlyphDraw> m_glyphs;
  std::vector<SpinnerDraw> m_spinners;
  std::vector<CustomDraw> m_customs;
};

// What one target's buffers show: the last presented frame and what changed in the frames before it.
class FrameHistory {
public:
  // Everything besides the draws that a buffer's content depends on; any difference redraws the whole surface.
  struct Key {
    std::uint32_t bufferWidth = 0;
    std::uint32_t bufferHeight = 0;
    std::uint32_t logicalWidth = 0;
    std::uint32_t logicalHeight = 0;
    float scale = 1.0F;
    std::uint64_t contentGeneration = 0;
    bool operator==(const Key&) const = default;
  };

  // Call before the other functions, with what the next frame is drawn for.
  void begin(const Key& key);
  // What `next` changes on the surface.
  PixelRegion changed(const FrameRecording& next) const;
  // What must be drawn into a buffer that last showed the frame presented `bufferAge` frames ago; 0 means its content
  // is not known (EGL_EXT_buffer_age).
  PixelRegion repaint(const PixelRegion& changed, int bufferAge) const;
  // `frame` was presented, changing `changed`. Leaves an older recording in `frame`, for its memory.
  void presented(PixelRegion changed, FrameRecording& frame);
  // Forgets the buffers: the next frame redraws the whole surface.
  void invalidate() noexcept;

private:
  // The oldest buffer that is still drawn in part is this many frames older than the last one.
  static constexpr std::size_t kRemembered = 4;

  Key m_key;
  FrameRecording m_shown;
  bool m_valid = false;
  std::vector<PixelRegion> m_changes; // newest first
};
