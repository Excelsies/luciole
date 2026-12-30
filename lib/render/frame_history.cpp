#include "render/frame_history.h"

#include "render/core/texture_revisions.h"
#include "render/programs/rect_program.h"
#include "render/programs/spinner_program.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <utility>

namespace {

  // Pixels that may be drawn needlessly to save one more pass over the draws.
  constexpr std::int64_t kJoinSlack = 4096;

  // One draw call, in pixels that take as long to shade.
  constexpr std::int64_t kDrawCost = 2048;

  // Looking for parts to join, per draw of the frame, in the same unit.
  constexpr std::size_t kJoinCost = 64;

  std::int64_t area(const RenderScissor& r) {
    return static_cast<std::int64_t>(r.width) * static_cast<std::int64_t>(r.height);
  }

  RenderScissor unite(const RenderScissor& a, const RenderScissor& b) {
    const auto x = std::min(a.x, b.x);
    const auto y = std::min(a.y, b.y);
    return {
        .x = x,
        .y = y,
        .width = std::max(a.x + a.width, b.x + b.width) - x,
        .height = std::max(a.y + a.height, b.y + b.height) - y,
    };
  }

  RenderScissor intersect(const RenderScissor& a, const RenderScissor& b) {
    const auto x = std::max(a.x, b.x);
    const auto y = std::max(a.y, b.y);
    return {
        .x = x,
        .y = y,
        .width = std::max(0, std::min(a.x + a.width, b.x + b.width) - x),
        .height = std::max(0, std::min(a.y + a.height, b.y + b.height) - y),
    };
  }

  bool isEmpty(const RenderScissor& r) { return r.width <= 0 || r.height <= 0; }

} // namespace

void PixelRegion::add(RenderScissor rect) {
  if (m_everything || isEmpty(rect)) {
    return;
  }
  // Each join removes a rectangle, so this ends.
  for (std::size_t i = 0; i < m_rects.size();) {
    const auto joined = unite(m_rects[i], rect);
    if (area(joined) <= area(m_rects[i]) + area(rect) + kJoinSlack) {
      rect = joined;
      m_rects.erase(m_rects.begin() + static_cast<std::ptrdiff_t>(i));
      i = 0;
    } else {
      ++i;
    }
  }
  m_rects.push_back(rect);
  if (m_rects.size() <= kMaxRects) {
    return;
  }
  std::size_t first = 0;
  std::size_t second = 1;
  auto least = std::numeric_limits<std::int64_t>::max();
  for (std::size_t i = 0; i < m_rects.size(); ++i) {
    for (std::size_t j = i + 1; j < m_rects.size(); ++j) {
      const auto added = area(unite(m_rects[i], m_rects[j])) - area(m_rects[i]) - area(m_rects[j]);
      if (added < least) {
        least = added;
        first = i;
        second = j;
      }
    }
  }
  const auto joined = unite(m_rects[first], m_rects[second]);
  m_rects.erase(m_rects.begin() + static_cast<std::ptrdiff_t>(second));
  m_rects.erase(m_rects.begin() + static_cast<std::ptrdiff_t>(first));
  add(joined);
}

void PixelRegion::add(const PixelRegion& other) {
  if (other.m_everything) {
    *this = everything();
    return;
  }
  for (const auto& rect : other.m_rects) {
    add(rect);
  }
}

void FrameRecording::begin(const Extent& extent) {
  m_extent = extent;
  m_clip.reset();
  m_source = nullptr;
  m_hasUnknown = false;
  m_entries.clear();
  m_rects.clear();
  m_images.clear();
  m_glyphs.clear();
  m_spinners.clear();
  m_customs.clear();
}

void FrameRecording::trim() {
  const auto trimOne = [](auto& draws) {
    if (draws.capacity() > draws.size() + draws.size() / 4 + 16) {
      draws.shrink_to_fit();
    }
  };
  trimOne(m_entries);
  trimOne(m_rects);
  trimOne(m_images);
  trimOne(m_glyphs);
  trimOne(m_spinners);
  trimOne(m_customs);
}

RenderScissor FrameRecording::surfaceBounds() const noexcept {
  return {
      .x = 0,
      .y = 0,
      .width = static_cast<std::int32_t>(m_extent.bufferWidth),
      .height = static_cast<std::int32_t>(m_extent.bufferHeight),
  };
}

RenderScissor FrameRecording::clipBounds() const noexcept {
  return m_clip ? intersect(surfaceBounds(), *m_clip) : surfaceBounds();
}

// Rounds outward to whole pixels. A pixel is drawn when its center is inside the quad, so this leaves at least half a
// pixel for the difference between this arithmetic and the vertex shader's.
RenderScissor
FrameRecording::quadBounds(const Mat3& transform, float left, float top, float right, float bottom) const {
  double minX = std::numeric_limits<double>::infinity();
  double minY = minX;
  double maxX = -minX;
  double maxY = -minX;
  for (const auto x : {static_cast<double>(left), static_cast<double>(right)}) {
    for (const auto y : {static_cast<double>(top), static_cast<double>(bottom)}) {
      const auto px = transform.m[0] * x + transform.m[3] * y + transform.m[6];
      const auto py = transform.m[1] * x + transform.m[4] * y + transform.m[7];
      if (!std::isfinite(px) || !std::isfinite(py)) {
        return clipBounds();
      }
      minX = std::min(minX, px);
      maxX = std::max(maxX, px);
      minY = std::min(minY, py);
      maxY = std::max(maxY, py);
    }
  }
  const double scaleX = static_cast<double>(m_extent.bufferWidth) / m_extent.width;
  const double scaleY = static_cast<double>(m_extent.bufferHeight) / m_extent.height;
  const auto pixel = [](double value, float limit) {
    return static_cast<std::int32_t>(std::clamp(value, 0.0, static_cast<double>(limit)));
  };
  const auto x0 = pixel(std::floor(minX * scaleX), m_extent.bufferWidth);
  const auto x1 = pixel(std::ceil(maxX * scaleX), m_extent.bufferWidth);
  const auto y0 = pixel(std::floor((m_extent.height - maxY) * scaleY), m_extent.bufferHeight);
  const auto y1 = pixel(std::ceil((m_extent.height - minY) * scaleY), m_extent.bufferHeight);
  return intersect(clipBounds(), {.x = x0, .y = y0, .width = x1 - x0, .height = y1 - y0});
}

void FrameRecording::push(Kind kind, std::size_t index, std::uint64_t revision, const RenderScissor& bounds) {
  m_entries.push_back(
      Entry{
          .kind = kind,
          .clipped = m_clip.has_value(),
          .index = static_cast<std::uint32_t>(index),
          .source = m_source,
          .revision = revision,
          .clip = m_clip.value_or(RenderScissor{}),
          .bounds = bounds,
      }
  );
}

void FrameRecording::rect(
    float surfaceWidth, float surfaceHeight, float width, float height, const RoundedRectStyle& style,
    const Mat3& transform
) {
  const float padding = RectProgram::padding(style);
  const auto bounds = quadBounds(transform, -padding, -padding, width + padding, height + padding);
  if (isEmpty(bounds)) {
    return;
  }
  push(Kind::Rect, m_rects.size(), 0, bounds);
  m_rects.push_back({surfaceWidth, surfaceHeight, width, height, style, transform});
}

void FrameRecording::image(const RenderImageDraw& draw) {
  const auto bounds = quadBounds(draw.transform, 0.0F, 0.0F, draw.width, draw.height);
  if (isEmpty(bounds)) {
    return;
  }
  push(Kind::Image, m_images.size(), texture_revisions::of(draw.texture), bounds);
  m_images.push_back(draw);
}

void FrameRecording::glyph(const RenderGlyphDraw& draw) {
  const auto bounds = quadBounds(draw.transform, 0.0F, 0.0F, draw.width, draw.height);
  if (isEmpty(bounds)) {
    return;
  }
  push(Kind::Glyph, m_glyphs.size(), texture_revisions::of(draw.texture), bounds);
  m_glyphs.push_back(draw);
}

void FrameRecording::spinner(
    float surfaceWidth, float surfaceHeight, float width, float height, const SpinnerStyle& style, const Mat3& transform
) {
  const float padding = SpinnerProgram::padding(style);
  const auto bounds = quadBounds(transform, -padding, -padding, width + padding, height + padding);
  if (isEmpty(bounds)) {
    return;
  }
  push(Kind::Spinner, m_spinners.size(), 0, bounds);
  m_spinners.push_back({surfaceWidth, surfaceHeight, width, height, style, transform});
}

// A custom node may paint outside its own box, but not outside its clip.
void FrameRecording::custom(const CustomDrawNode& node, const CustomDrawContext& context) {
  const auto revision = node.paintRevision();
  m_hasUnknown = m_hasUnknown || revision == 0;
  push(Kind::Custom, m_customs.size(), revision, clipBounds());
  m_customs.push_back({&node, context});
}

void FrameRecording::play(RenderBackend& backend, const std::optional<RenderScissor>& part) const {
  for (const auto& entry : m_entries) {
    if (part && isEmpty(intersect(entry.bounds, *part))) {
      continue;
    }
    if (entry.clipped) {
      backend.setScissor(entry.clip);
    } else {
      backend.disableScissor();
    }
    switch (entry.kind) {
    case Kind::Rect: {
      const auto& d = m_rects[entry.index];
      backend.drawRect(d.surfaceWidth, d.surfaceHeight, d.width, d.height, d.style, d.transform);
      break;
    }
    case Kind::Image:
      backend.drawImage(m_images[entry.index]);
      break;
    case Kind::Glyph:
      backend.drawGlyph(m_glyphs[entry.index]);
      break;
    case Kind::Spinner: {
      const auto& d = m_spinners[entry.index];
      backend.drawSpinner(d.surfaceWidth, d.surfaceHeight, d.width, d.height, d.style, d.transform);
      break;
    }
    case Kind::Custom: {
      const auto& d = m_customs[entry.index];
      d.node->draw(backend, d.context);
      break;
    }
    }
  }
}

std::int64_t FrameRecording::cost(const RenderScissor& part) const {
  std::int64_t sum = area(part); // to clear it
  for (const auto& entry : m_entries) {
    if (const auto touched = intersect(entry.bounds, part); !isEmpty(touched)) {
      sum += kDrawCost + area(touched);
    }
  }
  return sum;
}

PixelRegion FrameRecording::cheapestParts(const PixelRegion& region) const {
  // One part, or everything, is never more work than something that holds it.
  if (region.rects().size() < 2) {
    return region;
  }
  std::vector<RenderScissor> parts(region.rects().begin(), region.rects().end());
  std::vector<std::int64_t> costs;
  costs.reserve(parts.size());
  for (const auto& part : parts) {
    costs.push_back(cost(part));
  }
  if (std::cmp_less(std::reduce(costs.begin(), costs.end()), m_entries.size() * kJoinCost)) {
    return region;
  }
  while (parts.size() > 1) {
    std::int64_t most = 0;
    std::size_t first = 0;
    std::size_t second = 0;
    for (std::size_t i = 0; i < parts.size(); ++i) {
      for (std::size_t j = i + 1; j < parts.size(); ++j) {
        if (const auto saved = costs[i] + costs[j] - cost(unite(parts[i], parts[j])); saved > most) {
          most = saved;
          first = i;
          second = j;
        }
      }
    }
    if (most == 0) {
      break;
    }
    parts[first] = unite(parts[first], parts[second]);
    costs[first] += costs[second] - most;
    parts.erase(parts.begin() + static_cast<std::ptrdiff_t>(second));
    costs.erase(costs.begin() + static_cast<std::ptrdiff_t>(second));
  }
  if (cost(surfaceBounds()) <= std::reduce(costs.begin(), costs.end())) {
    return PixelRegion::everything();
  }
  PixelRegion joined;
  for (const auto& part : parts) {
    joined.add(part);
  }
  return joined;
}

bool FrameRecording::same(const FrameRecording& before, const Entry& a, const FrameRecording& after, const Entry& b) {
  if (a.kind != b.kind || a.revision != b.revision || a.bounds != b.bounds) {
    return false;
  }
  switch (a.kind) {
  case Kind::Rect:
    return before.m_rects[a.index] == after.m_rects[b.index];
  case Kind::Image:
    return a.revision != 0 && before.m_images[a.index] == after.m_images[b.index];
  case Kind::Glyph:
    return a.revision != 0 && before.m_glyphs[a.index] == after.m_glyphs[b.index];
  case Kind::Spinner:
    return before.m_spinners[a.index] == after.m_spinners[b.index];
  case Kind::Custom:
    return a.revision != 0 && before.m_customs[a.index].context == after.m_customs[b.index].context;
  }
  return false;
}

// Pairs equal draws in order and adds the bounds of every draw left without a partner. A pixel outside all of those
// bounds is touched by paired draws only, the same ones in the same order in both frames, so it does not change. The
// pairing itself is a guess by source node: a worse guess makes the region larger, never wrong.
PixelRegion FrameRecording::changedPixels(const FrameRecording& before, const FrameRecording& after) {
  if (before.m_hasUnknown || after.m_hasUnknown) {
    return PixelRegion::everything();
  }
  PixelRegion region;
  std::vector<std::pair<const void*, std::size_t>> bySource; // of `before`, filled at the first draw out of step
  const auto findSource = [&](const void* source, std::size_t from) {
    if (bySource.empty()) {
      bySource.reserve(before.m_entries.size());
      for (std::size_t i = 0; i < before.m_entries.size(); ++i) {
        bySource.emplace_back(before.m_entries[i].source, i);
      }
      std::ranges::sort(bySource);
    }
    const auto it = std::ranges::lower_bound(bySource, std::pair{source, from});
    return it != bySource.end() && it->first == source ? it->second : before.m_entries.size();
  };

  std::size_t i = 0;
  std::size_t j = 0;
  while (i < before.m_entries.size() && j < after.m_entries.size()) {
    const auto& a = before.m_entries[i];
    const auto& b = after.m_entries[j];
    if (same(before, a, after, b)) {
      ++i;
      ++j;
    } else if (a.source == b.source) {
      region.add(a.bounds);
      region.add(b.bounds);
      ++i;
      ++j;
    } else if (const auto at = findSource(b.source, i); at < before.m_entries.size()) {
      for (; i < at; ++i) {
        region.add(before.m_entries[i].bounds);
      }
    } else {
      region.add(b.bounds);
      ++j;
    }
  }
  for (; i < before.m_entries.size(); ++i) {
    region.add(before.m_entries[i].bounds);
  }
  for (; j < after.m_entries.size(); ++j) {
    region.add(after.m_entries[j].bounds);
  }
  return region;
}

void FrameHistory::begin(const Key& key) {
  if (key != m_key) {
    invalidate();
    m_key = key;
  }
}

PixelRegion FrameHistory::changed(const FrameRecording& next) const {
  return m_valid ? FrameRecording::changedPixels(m_shown, next) : PixelRegion::everything();
}

PixelRegion FrameHistory::repaint(const PixelRegion& changed, int bufferAge) const {
  if (bufferAge < 1 || static_cast<std::size_t>(bufferAge) - 1 > m_changes.size()) {
    return PixelRegion::everything();
  }
  PixelRegion region = changed;
  for (std::size_t i = 0; i + 1 < static_cast<std::size_t>(bufferAge); ++i) {
    region.add(m_changes[i]);
  }
  return region;
}

void FrameHistory::presented(PixelRegion changed, FrameRecording& frame) {
  std::swap(m_shown, frame);
  m_shown.trim();
  m_valid = true;
  m_changes.insert(m_changes.begin(), std::move(changed));
  if (m_changes.size() > kRemembered) {
    m_changes.pop_back();
  }
}

void FrameHistory::invalidate() noexcept {
  m_valid = false;
  m_changes.clear();
}
