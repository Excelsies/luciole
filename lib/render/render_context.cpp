#include "render/render_context.h"

#include "core/application_identity.h"
#include "core/files/resource_paths.h"
#include "core/log.h"
#include "core/scoped_timer.h"
#include "core/ui_phase.h"
#include "render/backend/render_backend.h"
#include "render/core/render_math.h"
#include "render/core/texture_handle.h"
#include "render/core/texture_manager.h"
#include "render/frame_history.h"
#include "render/gl_shared_context.h"
#include "render/render_target.h"
#include "render/scene/custom_draw_node.h"
#include "render/scene/glyph_node.h"
#include "render/scene/image_node.h"
#include "render/scene/node.h"
#include "render/scene/rect_node.h"
#include "render/scene/spinner_node.h"
#include "render/scene/text_node.h"
#include "util/sys_utils.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <format>
#include <initializer_list>
#include <string_view>
#include <utility>
#include <vector>

namespace {

  constexpr Logger kLog("render");
  constexpr float kPaintCullSlack = 16.0F;

  RenderScissor
  scissorForClip(float sw, float sh, float bw, float bh, float left, float top, float right, float bottom) {
    const float scaleX = sw > 0.0F ? bw / sw : 1.0F;
    const float scaleY = sh > 0.0F ? bh / sh : 1.0F;
    const auto clampX = [bw](std::int32_t value) {
      return std::clamp(value, std::int32_t{0}, static_cast<std::int32_t>(std::ceil(bw)));
    };
    const auto clampY = [bh](std::int32_t value) {
      return std::clamp(value, std::int32_t{0}, static_cast<std::int32_t>(std::ceil(bh)));
    };

    // Round clip edges independently in buffer space. Rounding the size after
    // flooring the origin can drop the final column/row for fractional origins.
    const std::int32_t x0 = clampX(static_cast<std::int32_t>(std::floor(left * scaleX)));
    const std::int32_t x1 = clampX(static_cast<std::int32_t>(std::ceil(right * scaleX)));
    const std::int32_t y0 = clampY(static_cast<std::int32_t>(std::floor((sh - bottom) * scaleY)));
    const std::int32_t y1 = clampY(static_cast<std::int32_t>(std::ceil((sh - top) * scaleY)));
    return RenderScissor{
        .x = x0,
        .y = y0,
        .width = std::max(std::int32_t{0}, x1 - x0),
        .height = std::max(std::int32_t{0}, y1 - y0),
    };
  }

  Mat3 nodeLocalTransform(const Node* node) {
    const float cx = node->transformOriginX();
    const float cy = node->transformOriginY();
    return Mat3::translation(node->x() + node->translateX(), node->y() + node->translateY())
        * Mat3::translation(cx, cy)
        * Mat3::rotation(node->rotation())
        * Mat3::scale(node->scaleX(), node->scaleY())
        * Mat3::translation(-cx, -cy);
  }

  // Graphics memory a frame may keep for textures the text caches dropped while it is recorded: as much as the text
  // cache itself keeps.
  constexpr std::size_t kMostHeldBytes = 32UL * 1024 * 1024;

  template <typename F> struct ScopeExit {
    F run;
    explicit ScopeExit(F f) : run(std::move(f)) {}
    ~ScopeExit() { run(); }
    ScopeExit(const ScopeExit&) = delete;
    ScopeExit& operator=(const ScopeExit&) = delete;
  };

} // namespace

RenderContext::RenderContext() : m_frame(std::make_unique<FrameRecording>()) {}

RenderContext::~RenderContext() { cleanup(); }

void RenderContext::initialize(GlSharedContext& shared) {
  cleanup();
  auto backend = createDefaultRenderBackend();
  backend->initialize(shared);
  initialize(std::move(backend));
  m_shared = &shared;
}

void RenderContext::initialize(std::unique_ptr<RenderBackend> backend) {
  cleanup();
  m_shared = nullptr;
  m_backend = std::move(backend);
  m_fullRedraw = SysUtils::isEnvFlagOn(applicationEnvVar("FULL_REDRAW").c_str());

  // Pango handles font fallback via Fontconfig automatically; no explicit chain.
  m_backend->textureManager().probeExtensions();
  m_textRenderer.initialize(m_backend.get(), &m_backend->textureManager());
  m_glyphRenderer.initialize(
      paths::libraryAssetPath("fonts/noctalia-tabler.ttf").string(), m_backend.get(), &m_backend->textureManager()
  );
  m_textRenderer.setFontFamily(m_textFontFamily);
  m_textRenderer.setBaseDirection(m_textBaseDirRtl);
  ++m_textMetricsGeneration;
  m_graphicsResetPending = false;
}

void RenderContext::restoreAfterGraphicsReset(GlSharedContext& shared) {
  if (m_backend == nullptr) {
    throw std::runtime_error("cannot restore an uninitialized render context");
  }
  m_shared = &shared;
  m_backend->initialize(shared);
  m_backend->textureManager().probeExtensions();
  invalidateGpuResourcesNextFrame();
}

void RenderContext::prepareForGraphicsReset() {
  if (m_backend == nullptr) {
    return;
  }

  m_textRenderer.abandonGlyphTextures();
  m_glyphRenderer.abandonGlyphTextures();
  m_backend->abandonAfterGraphicsReset();
}

bool RenderContext::makeCurrentNoSurface() {
  if (m_backend == nullptr || m_graphicsResetPending) {
    return false;
  }
  return m_backend->makeCurrentNoSurface();
}

bool RenderContext::makeCurrent(const RenderTarget& target) { return target.isReady() && makeCurrentNoSurface(); }

void RenderContext::setTextFontFamily(std::string family) {
  if (family.empty()) {
    family = "sans-serif";
  }
  if (m_textFontFamily == family) {
    return;
  }
  makeCurrentNoSurface();
  m_textFontFamily = std::move(family);
  m_textRenderer.setFontFamily(m_textFontFamily);
  ++m_textMetricsGeneration;
}

float RenderContext::clampTextScale(float scale) noexcept {
  return std::isfinite(scale) ? std::clamp(scale, 0.5F, 3.0F) : 1.0F;
}

void RenderContext::setTextScale(float scale) {
  scale = clampTextScale(scale);
  if (m_textScale == scale) {
    return;
  }
  m_textScale = scale;
  ++m_textMetricsGeneration;
}

void RenderContext::setTextBaseDirection(bool rtl) {
  if (m_textBaseDirRtl == rtl) {
    return;
  }
  makeCurrentNoSurface();
  m_textBaseDirRtl = rtl;
  m_textRenderer.setBaseDirection(rtl);
  ++m_textMetricsGeneration;
}

void RenderContext::notifyFontConfigChanged() {
  m_textRenderer.notifyFontConfigChanged();
  ++m_textMetricsGeneration;
}

SceneFrame RenderContext::renderScene(RenderTarget& target, Node* sceneRoot, Node* overlay) {
  const auto totalStart = std::chrono::steady_clock::now();
  // The target's surface is bound once it is known that there is something to present.
  if (!makeCurrentNoSurface()) {
    return SceneFrame::Skipped;
  }
  m_frameTextScale = target.textScale().value_or(m_textScale);

  for (Node* root : {sceneRoot, overlay}) {
    if (root != nullptr && m_gpuResourceGeneration != 0 && root->gpuResourceGeneration() != m_gpuResourceGeneration) {
      root->invalidateGpuResources(target.renderer(), m_gpuResourceGeneration);
    }
  }

  if (m_glyphTexturesDirty) {
    m_textRenderer.invalidateGlyphTextures();
    m_glyphRenderer.invalidateGlyphTextures();
    m_glyphTexturesDirty = false;
  }

  const SceneFrame frame =
      m_fullRedraw ? redrawEverything(target, sceneRoot, overlay) : redrawChanges(target, sceneRoot, overlay);
  const RenderGraphicsResetStatus resetStatus = m_backend->graphicsResetStatus();
  const float ms = elapsedSince(totalStart);
  logSlowOperation(kLog, ms, "renderScene took {:.1F}ms total", ms);
  if (resetStatus != RenderGraphicsResetStatus::NoError) {
    handleGraphicsReset(resetStatus);
  }
  return frame;
}

void RenderContext::renderRoots(const RenderTarget& target, const Node* sceneRoot, const Node* overlay) {
  const auto drawStart = std::chrono::steady_clock::now();
  {
    UiPhaseScope renderPhase(UiPhase::Render);
    const float renderScale = target.contentScale();
    const float safeScale = renderScale > 0.0F ? renderScale : 1.0F;
    const auto bw = static_cast<float>(target.bufferWidth());
    const auto bh = static_cast<float>(target.bufferHeight());
    // Project at the exact renderScale so logical positions map to fixed buffer pixels across resizes.
    const float sw = bw / safeScale;
    const float sh = bh / safeScale;
    for (const Node* root : {sceneRoot, overlay}) {
      if (root != nullptr) {
        renderNode(renderScale, root, Mat3::identity(), 1.0F, sw, sh, bw, bh, 0.0F, 0.0F, sw, sh, false, false, false);
      }
    }
  }
  const float ms = elapsedSince(drawStart);
  logSlowOperation(
      kLog, ms, "scene draw took {:.1F}ms ({}x{} logical, {}x{} buffer)", ms, target.logicalWidth(),
      target.logicalHeight(), target.bufferWidth(), target.bufferHeight()
  );
}

SceneFrame RenderContext::redrawEverything(RenderTarget& target, const Node* sceneRoot, const Node* overlay) {
  if (!m_backend->beginFrame(target)) {
    return SceneFrame::Skipped;
  }
  m_backend->clear(rgba(0.0F, 0.0F, 0.0F, 0.0F));
  renderRoots(target, sceneRoot, overlay);
  return drawnInFull(target, m_backend->endFrame(target, {}));
}

// A frame that was not recorded: the next one cannot be compared with it.
SceneFrame RenderContext::drawnInFull(RenderTarget& target, PresentResult result) {
  target.frameHistory().invalidate();
  switch (result) {
  case PresentResult::Failed:
    return SceneFrame::Skipped;
  case PresentResult::OldSize:
    return SceneFrame::OldSize;
  case PresentResult::Presented:
    return SceneFrame::Presented;
  }
  return SceneFrame::Skipped;
}

SceneFrame RenderContext::redrawChanges(RenderTarget& target, const Node* sceneRoot, const Node* overlay) {
  FrameHistory& history = target.frameHistory();
  const float scale = target.contentScale() > 0.0F ? target.contentScale() : 1.0F;
  const auto bufferWidth = static_cast<float>(target.bufferWidth());
  const auto bufferHeight = static_cast<float>(target.bufferHeight());
  history.begin(
      {.bufferWidth = target.bufferWidth(),
       .bufferHeight = target.bufferHeight(),
       .logicalWidth = target.logicalWidth(),
       .logicalHeight = target.logicalHeight(),
       .scale = target.contentScale(),
       .contentGeneration = m_bufferGeneration}
  );
  m_frame->begin(
      {.width = bufferWidth / scale,
       .height = bufferHeight / scale,
       .bufferWidth = bufferWidth,
       .bufferHeight = bufferHeight}
  );

  // The text caches may drop a texture this frame already recorded, so textures outlive the frame.
  TextureManager& textures = m_backend->textureManager();
  textures.holdUnloads(true);
  const ScopeExit releaseTextures{[&textures] { textures.holdUnloads(false); }};
  {
    m_recordingTarget = &target;
    m_backend->setRecording(m_frame.get());
    const ScopeExit endRecording{[this] {
      m_backend->setRecording(nullptr);
      m_recordingTarget = nullptr;
    }};
    renderRoots(target, sceneRoot, overlay);
    if (m_recordingTarget == nullptr) {
      return drawnInFull(target, m_backend->endFrame(target, {}));
    }
  }

  PixelRegion changed = history.changed(*m_frame);
  if (changed.empty()) {
    return SceneFrame::Unchanged;
  }
  if (!m_backend->beginFrame(target)) {
    return SceneFrame::Skipped;
  }
  drawRecorded(changed.coversEverything() ? changed : history.repaint(changed, m_backend->bufferAge(target)));
  const PresentResult result = m_backend->endFrame(target, changed.rects());
  if (result != PresentResult::Presented) {
    return drawnInFull(target, result);
  }
  history.presented(std::move(changed), *m_frame);
  return SceneFrame::Presented;
}

void RenderContext::drawRecorded(const PixelRegion& repaint) {
  UiPhaseScope renderPhase(UiPhase::Render);
  const PixelRegion parts = m_frame->cheapestParts(repaint);
  if (parts.coversEverything()) {
    m_backend->clear(rgba(0.0F, 0.0F, 0.0F, 0.0F));
    m_frame->play(*m_backend, std::nullopt);
    return;
  }
  // Each part is cleared and drawn as if it were a frame of its own, so parts may overlap.
  for (const auto& part : parts.rects()) {
    m_backend->setFrameClip(part);
    m_backend->clear(rgba(0.0F, 0.0F, 0.0F, 0.0F));
    m_frame->play(*m_backend, part);
  }
  m_backend->setFrameClip(std::nullopt);
}

// Draws what is recorded so far. The rest of the walk then draws into the buffer, and textures are held no longer.
void RenderContext::stopRecording() {
  m_backend->setRecording(nullptr);
  if (!m_backend->beginFrame(*m_recordingTarget)) {
    // The frame cannot be drawn; the walk ends as a recording, and the next beginFrame() decides.
    m_backend->setRecording(m_frame.get());
    return;
  }
  m_recordingTarget = nullptr;
  drawRecorded(PixelRegion::everything());
  m_backend->textureManager().holdUnloads(false);
}

void RenderContext::drawCustom(const CustomDrawNode& node, const CustomDrawContext& context) {
  if (m_recordingTarget != nullptr && !node.drawsPrimitivesOnly()) {
    m_frame->custom(node, context);
  } else {
    node.draw(*m_backend, context);
  }
}

TextMetrics RenderContext::measureTextScaled(
    float scale, std::string_view text, float fontSize, const TextFont& font, float maxWidth, int maxLines,
    TextAlign align, TextEllipsize ellipsize, bool useMarkup
) {
  auto m = m_textRenderer.measure(scale, text, fontSize, font, maxWidth, maxLines, align, ellipsize, useMarkup);
  return TextMetrics{
      .width = m.width,
      .left = m.left,
      .right = m.right,
      .top = m.top,
      .bottom = m.bottom,
      .inkTop = m.inkTop,
      .inkBottom = m.inkBottom,
      .inkLeft = m.inkLeft,
      .inkRight = m.inkRight,
      .lineCount = m.lineCount,
      .alignOffsetX = m.alignOffsetX
  };
}

TextMetrics RenderContext::measureFontScaled(float scale, float fontSize, const TextFont& font) {
  auto m = m_textRenderer.measureFont(scale, fontSize, font);
  return TextMetrics{
      .width = m.width,
      .left = m.left,
      .right = m.right,
      .top = m.top,
      .bottom = m.bottom,
      .inkTop = m.inkTop,
      .inkBottom = m.inkBottom,
      .inkLeft = m.inkLeft,
      .inkRight = m.inkRight,
      .capHeight = m.capHeight
  };
}

void RenderContext::measureTextCursorStopsScaled(
    float scale, std::string_view text, float fontSize, const std::vector<std::size_t>& byteOffsets,
    std::vector<float>& outStops, const TextFont& font
) {
  m_textRenderer.measureCursorStops(scale, text, fontSize, byteOffsets, outStops, font);
}

void RenderContext::measureTextCursorStopsWrappedScaled(
    float scale, std::string_view text, float fontSize, const std::vector<std::size_t>& byteOffsets, float maxWidth,
    std::vector<TextCursorStop>& outStops, const TextFont& font
) {
  m_textRenderer.measureCursorStopsWrapped(scale, text, fontSize, byteOffsets, maxWidth, outStops, font);
}

std::unique_ptr<TextSelectionLayout> RenderContext::makeTextSelectionLayoutScaled(
    float scale, std::string_view text, float fontSize, const TextFont& font, float maxWidth, int maxLines,
    TextAlign align, TextEllipsize ellipsize, bool markup
) {
  return m_textRenderer.makeTextSelectionLayout(
      scale, text, fontSize, font, maxWidth, maxLines, align, ellipsize, markup
  );
}

void RenderContext::measureTextCharSpansScaled(
    float scale, std::string_view text, float fontSize, const std::vector<std::size_t>& byteOffsets,
    std::vector<TextCharSpan>& outSpans, const TextFont& font
) {
  m_textRenderer.measureCharSpans(scale, text, fontSize, byteOffsets, outSpans, font);
}

TextMetrics RenderContext::measureGlyphScaled(float scale, char32_t codepoint, float fontSize) {
  auto m = m_glyphRenderer.measureGlyph(scale, codepoint, fontSize);
  return TextMetrics{
      .width = m.width,
      .left = m.left,
      .right = m.right,
      .top = m.top,
      .bottom = m.bottom,
      .inkTop = m.top,
      .inkBottom = m.bottom,
      .inkLeft = m.left,
      .inkRight = m.right
  };
}

TextureManager& RenderContext::textureManager() {
  makeCurrentNoSurface();
  return m_backend->textureManager();
}

void RenderContext::redrawBuffersNextFrame() noexcept { ++m_bufferGeneration; }

void RenderContext::invalidateGlyphTexturesNextFrame() noexcept {
  redrawBuffersNextFrame();
  m_glyphTexturesDirty = true;
}

void RenderContext::invalidateGpuResourcesNextFrame() noexcept {
  ++m_gpuResourceGeneration;
  invalidateGlyphTexturesNextFrame();
}

void RenderContext::handleGraphicsReset(RenderGraphicsResetStatus status) {
  if (m_graphicsResetPending) {
    return;
  }
  m_graphicsResetPending = true;
  m_shared->reportGraphicsReset(status, "render");
}

void RenderContext::renderNode(
    float renderScale, const Node* node, const Mat3& parentTransform, float parentOpacity, float sw, float sh, float bw,
    float bh, float clipLeft, float clipTop, float clipRight, float clipBottom, bool hasClip, bool ignoreNodeOpacity,
    bool parentPaintContained
) {
  if (!node->visible()) {
    return;
  }

  const Mat3 worldTransform = parentTransform * nodeLocalTransform(node);
  const float effectiveOpacity = ignoreNodeOpacity ? parentOpacity : parentOpacity * node->opacity();
  float boundsLeft = 0.0F;
  float boundsTop = 0.0F;
  float boundsRight = 0.0F;
  float boundsBottom = 0.0F;
  Node::transformedBounds(node, worldTransform, boundsLeft, boundsTop, boundsRight, boundsBottom);

  const bool paintContained = parentPaintContained || node->paintContained();
  if (paintContained
      && hasClip
      && node->type() != NodeType::RenderProxy
      && node->width() > 0.0F
      && node->height() > 0.0F
      && (boundsRight + kPaintCullSlack <= clipLeft
          || boundsLeft - kPaintCullSlack >= clipRight
          || boundsBottom + kPaintCullSlack <= clipTop
          || boundsTop - kPaintCullSlack >= clipBottom)) {
    return;
  }

  if (m_recordingTarget != nullptr && m_backend->textureManager().heldBytes() > kMostHeldBytes) {
    stopRecording();
  }
  if (m_recordingTarget != nullptr) {
    m_frame->setSource(node);
  }
  if (hasClip) {
    m_backend->setScissor(scissorForClip(sw, sh, bw, bh, clipLeft, clipTop, clipRight, clipBottom));
  } else {
    m_backend->disableScissor();
  }

  switch (node->type()) {
  case NodeType::Rect: {
    const auto* rect = static_cast<const RectNode*>(node);
    auto style = rect->style();
    style.fill.a *= effectiveOpacity;
    style.border.a *= effectiveOpacity;
    for (auto& stop : style.gradientStops) {
      stop.color.a *= effectiveOpacity;
    }
    m_backend->drawRect(sw, sh, node->width(), node->height(), style, worldTransform);
    break;
  }
  case NodeType::Text: {
    const auto* text = static_cast<const TextNode*>(node);
    if (!text->text().empty()) {
      const TextFont& font = text->font();
      if (text->hasShadow()) {
        auto shadowColor = text->shadowColor();
        shadowColor.a *= effectiveOpacity;
        const Mat3 shadowTransform = worldTransform * Mat3::translation(text->shadowOffsetX(), text->shadowOffsetY());
        m_textRenderer.draw(
            renderScale, sw, sh, 0.0F, 0.0F, text->text(), text->fontSize() * m_frameTextScale, shadowColor,
            shadowTransform, font, text->maxWidth(), text->maxLines(), text->textAlign(), text->ellipsize(),
            text->useMarkup(), {renderScale, renderScale}
        );
      }
      auto color = text->color();
      color.a *= effectiveOpacity;
      m_textRenderer.draw(
          renderScale, sw, sh, 0.0F, 0.0F, text->text(), text->fontSize() * m_frameTextScale, color, worldTransform,
          font, text->maxWidth(), text->maxLines(), text->textAlign(), text->ellipsize(), text->useMarkup(),
          {renderScale, renderScale}
      );
    }
    break;
  }
  case NodeType::Image: {
    const auto* img = static_cast<const ImageNode*>(node);
    if (img->textureId() != 0) {
      // Rotated, skewed, or scaled transforms keep their fractional origin; snapping them jumps whole pixels per frame.
      Mat3 imageTransform = worldTransform;
      if (isUnitAxisAligned(imageTransform)) {
        imageTransform.m[6] = snapToBufferPixel(imageTransform.m[6], renderScale);
        imageTransform.m[7] = snapToBufferPixel(imageTransform.m[7], renderScale);
      }
      m_backend->drawImage(
          RenderImageDraw{
              .texture = img->textureId(),
              .surfaceWidth = sw,
              .surfaceHeight = sh,
              .width = node->width(),
              .height = node->height(),
              .tint = img->tint(),
              .saturation = img->saturation(),
              .monochromeTint = img->monochromeTint(),
              .alphaMaskTint = img->alphaMaskTint(),
              .opacity = effectiveOpacity,
              .radius = img->radius(),
              .borderColor = img->borderColor(),
              .borderWidth = img->borderWidth(),
              .fitMode = static_cast<RenderImageFitMode>(img->fitMode()),
              .textureWidth = static_cast<float>(img->textureWidth()),
              .textureHeight = static_cast<float>(img->textureHeight()),
              .transform = imageTransform,
              .scrim = img->scrim(),
          }
      );
    }
    break;
  }
  case NodeType::Glyph: {
    const auto* icon = static_cast<const GlyphNode*>(node);
    if (icon->codepoint() != 0) {
      if (icon->hasShadow()) {
        auto shadowColor = icon->shadowColor();
        shadowColor.a *= effectiveOpacity;
        const Mat3 shadowTransform = worldTransform * Mat3::translation(icon->shadowOffsetX(), icon->shadowOffsetY());
        m_glyphRenderer.drawGlyph(
            renderScale, sw, sh, 0.0F, 0.0F, icon->codepoint(), icon->fontSize(), shadowColor, shadowTransform
        );
      }
      auto color = icon->color();
      color.a *= effectiveOpacity;
      m_glyphRenderer.drawGlyph(
          renderScale, sw, sh, 0.0F, 0.0F, icon->codepoint(), icon->fontSize(), color, worldTransform
      );
    }
    break;
  }
  case NodeType::Spinner: {
    const auto* spinner = static_cast<const SpinnerNode*>(node);
    auto style = spinner->style();
    style.color.a *= effectiveOpacity;
    m_backend->drawSpinner(sw, sh, node->width(), node->height(), style, worldTransform);
    break;
  }
  case NodeType::RenderProxy: {
    const auto* proxy = static_cast<const RenderProxyNode*>(node);
    const Node* source = proxy->source();
    bool sourceContainsProxy = false;
    for (const Node* current = node; current != nullptr; current = current->parent()) {
      if (current == source) {
        sourceContainsProxy = true;
        break;
      }
    }
    if (source != nullptr && !sourceContainsProxy) {
      const Mat3 sourceParent = worldTransform
          * Mat3::translation(-(source->x() + source->translateX()), -(source->y() + source->translateY()));
      renderNode(
          renderScale, source, sourceParent, effectiveOpacity, sw, sh, bw, bh, clipLeft, clipTop, clipRight, clipBottom,
          hasClip, true, false
      );
    }
    return;
  }
  case NodeType::CustomDraw:
    drawCustom(
        *static_cast<const CustomDrawNode*>(node),
        CustomDrawContext{
            .surfaceWidth = sw,
            .surfaceHeight = sh,
            .pixelScaleX = renderScale > 0.0F ? renderScale : 1.0F,
            .pixelScaleY = renderScale > 0.0F ? renderScale : 1.0F,
            .transform = worldTransform,
            .opacity = effectiveOpacity,
            .width = node->width(),
            .height = node->height(),
        }
    );
    break;
  case NodeType::Base:
    break;
  }

  // Fast path: children are already in zIndex order (the common case: most
  // callers never touch zIndex, or set it identically across siblings). Skip
  // allocating/sorting a side vector and iterate the child list directly.
  // Only fall back to the sorted copy when there's an actual out-of-order
  // pair, which removes a per-node heap allocation from every rendered frame.
  const auto& children = node->children();
  bool childrenSorted = true;
  for (std::size_t i = 1; i < children.size(); ++i) {
    if (children[i]->zIndex() < children[i - 1]->zIndex()) {
      childrenSorted = false;
      break;
    }
  }

  std::vector<const Node*> orderedChildren;
  if (!childrenSorted) {
    orderedChildren.reserve(children.size());
    for (const auto& child : children) {
      orderedChildren.push_back(child.get());
    }
    std::ranges::stable_sort(orderedChildren, [](const Node* a, const Node* b) { return a->zIndex() < b->zIndex(); });
  }

  float childClipLeft = clipLeft;
  float childClipTop = clipTop;
  float childClipRight = clipRight;
  float childClipBottom = clipBottom;
  bool childHasClip = hasClip;

  if (node->clipChildren()) {
    childClipLeft = hasClip ? std::max(childClipLeft, boundsLeft) : boundsLeft;
    childClipTop = hasClip ? std::max(childClipTop, boundsTop) : boundsTop;
    childClipRight = hasClip ? std::min(childClipRight, boundsRight) : boundsRight;
    childClipBottom = hasClip ? std::min(childClipBottom, boundsBottom) : boundsBottom;
    childHasClip = true;
  }

  if (childHasClip && (childClipRight <= childClipLeft || childClipBottom <= childClipTop)) {
    return;
  }

  if (childrenSorted) {
    for (const auto& child : children) {
      renderNode(
          renderScale, child.get(), worldTransform, effectiveOpacity, sw, sh, bw, bh, childClipLeft, childClipTop,
          childClipRight, childClipBottom, childHasClip, false, paintContained
      );
    }
  } else {
    for (const auto* child : orderedChildren) {
      renderNode(
          renderScale, child, worldTransform, effectiveOpacity, sw, sh, bw, bh, childClipLeft, childClipTop,
          childClipRight, childClipBottom, childHasClip, false, paintContained
      );
    }
  }
}

void RenderContext::cleanup() {
  if (m_backend != nullptr) {
    // Need a current context to destroy GL resources, but we may not have a surface.
    m_backend->makeCurrentNoSurface();
  }

  // Text renderers first: they destroy GL textures and need a current context.
  m_textRenderer.cleanup();
  m_glyphRenderer.cleanup();

  if (m_backend != nullptr) {
    m_backend->cleanup();
    m_backend.reset();
  }
}
