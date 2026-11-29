#include "model/thumbnail_options.h"
#include "render/core/image_decoder.h"
#include "render/core/renderer.h"
#include "render/core/texture_manager.h"
#include "render/scene/image_node.h"
#include "render/scene/input_area.h"
#include "ui/browser/preview_layout.h"
#include "ui/controls/media_view.h"
#include "ui/controls/preview_frame.h"
#include "ui/style.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <linux/input-event-codes.h>
#include <utility>
#include <wayland-client-protocol.h>

namespace {
  // The largest poster side uploaded.
  constexpr int kMaxPosterSide = 8192;
  // Logical pixels a press travels before it pans instead of clicking.
  constexpr float kDragSlop = 3;
} // namespace

void MediaView::setPoster(std::shared_ptr<const LoadedImageFile> poster) {
  if (poster == m_poster) {
    return;
  }
  releasePoster();
  m_poster = std::move(poster);
  m_posterPending = m_poster != nullptr && m_shown;
  scheduleCatchUp();
}

void MediaView::doInvalidateGpuResources(Renderer& /*renderer*/) {
  m_posterTexture = {};
  m_frameTexture = {};
  m_showingFrame = false;
  m_frame->setTexture({});
  m_posterPending = m_poster != nullptr && m_shown;
  scheduleCatchUp();
}

void MediaView::uploadPoster() {
  m_posterPending = false;
  const auto& poster = *m_poster;
  const bool sized = poster.width > 0
      && poster.height > 0
      && poster.width <= kMaxPosterSide
      && poster.height <= kMaxPosterSide
      && poster.rgba.size() == static_cast<std::size_t>(poster.width) * static_cast<std::size_t>(poster.height) * 4;
  if (!sized) {
    return;
  }
  m_posterTexture = m_renderer->textureManager().loadFromRgba(poster.rgba.data(), poster.width, poster.height);
  if (!m_showingFrame) {
    showPoster();
  }
  refreshControls();
}

// Replaces the texture's pixels in place when the size is unchanged: the frame's one copy.
void MediaView::showFrame(const luciole::MediaFrame& frame) {
  auto& textures = m_renderer->textureManager();
  const bool reuse = m_frameTexture.valid()
      && m_frameTexture.width == frame.width
      && m_frameTexture.height == frame.height
      && textures.updateSubImage(
          m_frameTexture, frame.rgba.data(), 0, 0, frame.width, frame.height, TextureDataFormat::Rgba
      );
  if (!reuse) {
    if (m_frameTexture.valid()) {
      textures.unload(m_frameTexture);
    }
    m_frameTexture = textures.loadFromRgba(frame.rgba.data(), frame.width, frame.height);
    if (!m_frameTexture.valid()) {
      m_showingFrame = false;
      return;
    }
  }
  m_showingFrame = true;
  m_frame->setTexture(m_frameTexture.id);
  m_picture->setTextureSize(frame.width, frame.height);
  m_picture->markPaintDirty();
}

void MediaView::showPoster() {
  m_frame->setTexture(m_posterTexture.id);
  m_picture->setTextureSize(m_posterTexture.width, m_posterTexture.height);
}

// The picture at the scale lies in the box, centered while it fits and placed by the scroll offsets when it is
// larger; a pending anchor sets those offsets first. Returns the box the frames are decoded for: the box times the
// scale, which the player fits the picture in.
std::pair<float, float> MediaView::placePicture(Renderer& renderer, float width, float stage) {
  const float inset = std::min(luciole::kPreviewImageInset, std::max(0.0F, std::min(width, stage)) / 4);
  const float boxWidth = std::max(0.0F, width - (2 * inset));
  const float boxHeight = std::max(0.0F, stage - (2 * inset));
  float shownWidth = boxWidth;
  float shownHeight = boxHeight;
  const auto textureWidth = static_cast<float>(m_picture->textureWidth());
  const auto textureHeight = static_cast<float>(m_picture->textureHeight());
  if (textureWidth > 0 && textureHeight > 0) {
    const float fit = std::min(boxWidth / textureWidth, boxHeight / textureHeight);
    shownWidth = textureWidth * fit;
    shownHeight = textureHeight * fit;
  }
  shownWidth *= m_scale;
  shownHeight *= m_scale;
  m_shownSize = {shownWidth, shownHeight};
  m_boxSize = {boxWidth, boxHeight};
  if (const auto anchor = std::exchange(m_anchor, std::nullopt)) {
    m_scrollX = (anchor->first * shownWidth) - (boxWidth / 2);
    m_scrollY = (anchor->second * shownHeight) - (boxHeight / 2);
  }
  m_scrollX = std::clamp(m_scrollX, 0.0F, maxScrollX());
  m_scrollY = std::clamp(m_scrollY, 0.0F, maxScrollY());
  m_frame->setPicture(
      shownWidth <= boxWidth ? (boxWidth - shownWidth) / 2 : -m_scrollX,
      shownHeight <= boxHeight ? (boxHeight - shownHeight) / 2 : -m_scrollY, shownWidth, shownHeight
  );
  m_frame->arrange(renderer, {.x = inset, .y = inset, .width = boxWidth, .height = boxHeight});
  return {boxWidth * m_scale, boxHeight * m_scale};
}

void MediaView::setPreviewScale(float scale) {
  if (!std::isfinite(scale) || scale <= 0) {
    return;
  }
  const float clamped = std::clamp(scale, kMinScale, kMaxScale);
  if (clamped == m_scale) {
    return;
  }
  const auto [shownWidth, shownHeight] = m_shownSize;
  if (shownWidth > 0 && shownHeight > 0 && !m_anchor) {
    // Where the center falls on the picture, as the scroll offsets place it now.
    const auto [boxWidth, boxHeight] = m_boxSize;
    const float left = shownWidth <= boxWidth ? (boxWidth - shownWidth) / 2 : -m_scrollX;
    const float top = shownHeight <= boxHeight ? (boxHeight - shownHeight) / 2 : -m_scrollY;
    m_anchor = std::pair((boxWidth / 2 - left) / shownWidth, (boxHeight / 2 - top) / shownHeight);
  }
  m_scale = clamped;
  m_visual->setGlyphScale(clamped);
  markLayoutDirty();
}

void MediaView::scrollTo(float x, float y) {
  const float clampedX = std::isfinite(x) ? std::clamp(x, 0.0F, maxScrollX()) : m_scrollX;
  const float clampedY = std::isfinite(y) ? std::clamp(y, 0.0F, maxScrollY()) : m_scrollY;
  if (clampedX != m_scrollX || clampedY != m_scrollY) {
    m_scrollX = clampedX;
    m_scrollY = clampedY;
    markLayoutDirty();
  }
}

// Plays or pauses on a click, pans on a drag, and scrolls with the wheel while the picture is larger than the box.
void MediaView::wireStage() {
  m_stageArea->setOnPress([this](const InputArea::PointerData& pointer) {
    pressStage(pointer.localX, pointer.localY, pointer.pressed);
  });
  m_stageArea->setOnMotion([this](const InputArea::PointerData& pointer) {
    dragStage(pointer.localX, pointer.localY);
  });
  m_stageArea->setOnCancel([this] { m_panning = false; });
  m_stageArea->setOnClick([this](const InputArea::PointerData& data) {
    if (data.button == BTN_LEFT && !m_panned) {
      togglePlay();
    }
  });
  m_stageArea->setOnAxisHandler([this](const InputArea::PointerData& pointer) {
    const float delta = pointer.scrollDelta(Style::scrollWheelStep);
    const float x = m_scrollX;
    const float y = m_scrollY;
    if (pointer.axis == WL_POINTER_AXIS_HORIZONTAL_SCROLL) {
      scrollTo(m_scrollX + delta, m_scrollY);
    } else {
      scrollTo(m_scrollX, m_scrollY + delta);
    }
    return m_scrollX != x || m_scrollY != y;
  });
}

void MediaView::pressStage(float x, float y, bool pressed) {
  m_panning = pressed;
  if (pressed) {
    m_panned = false;
    m_panX = x;
    m_panY = y;
  }
}

// Pans once the press has travelled past the slop; a picture that fits does not move.
void MediaView::dragStage(float x, float y) {
  if (!m_panning) {
    return;
  }
  const float dx = x - m_panX;
  const float dy = y - m_panY;
  if (!m_panned && std::hypot(dx, dy) < kDragSlop) {
    return;
  }
  m_panned = true;
  m_panX = x;
  m_panY = y;
  scrollTo(m_scrollX - dx, m_scrollY - dy);
}

void MediaView::releaseFrame() {
  if (m_frameTexture.valid() && m_renderer != nullptr) {
    m_renderer->textureManager().unload(m_frameTexture);
  }
  m_frameTexture = {};
  m_showingFrame = false;
  m_askedPixels = {-1, -1};
}

void MediaView::releasePoster() {
  if (m_posterTexture.valid() && m_renderer != nullptr) {
    m_renderer->textureManager().unload(m_posterTexture);
  }
  m_posterTexture = {};
  m_posterPending = false;
  if (!m_showingFrame) {
    showPoster();
  }
}
