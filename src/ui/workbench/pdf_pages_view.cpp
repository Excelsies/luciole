#include "ui/workbench/pdf_pages_view.h"

#include "i18n/i18n.h"
#include "render/core/render_styles.h"
#include "render/core/renderer.h"
#include "render/core/texture_manager.h"
#include "render/scene/image_node.h"
#include "render/scene/input_area.h"
#include "render/scene/rect_node.h"
#include "ui/browser/preview_layout.h"
#include "ui/browser/preview_picture_style.h"
#include "ui/builders.h"
#include "ui/controls/card_style.h"
#include "ui/controls/label.h"
#include "ui/controls/preview_frame.h"
#include "ui/controls/scrollbar.h"
#include "ui/palette.h"
#include "ui/style.h"
#include "ui/workbench/column_preview_card.h"

#include <algorithm>
#include <cmath>
#include <ranges>
#include <wayland-client-protocol.h>

namespace luciole {
  namespace {
    // Sides asked of the provider come in steps, so a small zoom step does not render every page again.
    constexpr int kSideStep = 128;
    constexpr float kDetailsGap = Style::spaceSm;

    PdfPageSpacing spacing() {
      return {.side = kPreviewImageInset, .gap = kPreviewImageInset, .edge = kPreviewImageInset};
    }

    std::string sentenceFor(PdfFailure failure) {
      switch (failure) {
      case PdfFailure::Changed:
        return i18n::tr("ui.pdf-pages-view.this-file-changed-select-it-again");
      case PdfFailure::TimedOut:
        return i18n::tr("ui.pdf-pages-view.this-page-took-too-long-to-draw");
      default:
        return i18n::tr("ui.pdf-pages-view.this-page-could-not-be-shown");
      }
    }

    RoundedRectStyle boxStyle() {
      auto style = preview_picture::outline();
      style.fill = resolveColorSpec(colorSpecFromRole(ColorRole::SurfaceContainerHigh));
      return style;
    }
  } // namespace

  PdfPagesView::PdfPagesView(PdfSource source)
      : m_layout(spacing()), m_feed(std::move(source), [this] { needFrame(); }) {
    setClipChildren(true);
    m_layer = addChild(std::make_unique<Node>());
    m_layer->setClipChildren(true);
    m_layer->setHitTestVisible(false);
    m_area = static_cast<InputArea*>(addChild(std::make_unique<InputArea>()));
    m_area->setOnAxisHandler([this](const InputArea::PointerData& pointer) {
      const float delta = pointer.scrollDelta(Style::scrollWheelStep);
      if (pointer.axis == WL_POINTER_AXIS_HORIZONTAL_SCROLL) {
        scrollTo(m_scrollX + delta, m_scrollY);
        return maxScrollX() > 0;
      }
      scrollTo(m_scrollX, m_scrollY + delta);
      return maxScrollY() > 0;
    });
    m_verticalBar = static_cast<Scrollbar*>(addChild(std::make_unique<Scrollbar>()));
    m_verticalBar->setOnScrollChanged([this](float offset) { scrollTo(m_scrollX, offset); });
    m_horizontalBar = static_cast<Scrollbar*>(addChild(std::make_unique<Scrollbar>()));
    m_horizontalBar->setOrientation(ScrollOrientation::Horizontal);
    m_horizontalBar->setOnScrollChanged([this](float offset) { scrollTo(offset, m_scrollY); });
    m_layer->addChild(m_card.release());
  }

  PdfPagesView::~PdfPagesView() {
    m_settle.stop();
    releaseAll();
  }

  void PdfPagesView::needFrame() {
    if (onFrameNeeded && visible()) {
      onFrameNeeded();
    }
  }

  void PdfPagesView::hold() {
    m_hold = true;
    m_failed.clear(); // a changed layout asks again, once
    m_tileFailureLogged.clear();
    m_settle.start(kSettle, [this] {
      m_hold = false;
      needFrame();
    });
  }

  void PdfPagesView::setDocument(const PdfInfo& info, const std::vector<std::pair<std::string, std::string>>& facts) {
    releaseAll();
    m_failed.clear();
    m_sideCap.clear();
    m_timeouts.clear();
    m_tileFailureLogged.clear();
    m_wanted.clear();
    m_layout.setShapes(info.shapes);
    m_card.setFacts(facts);
    m_scrollX = 0;
    m_scrollY = 0;
    hold();
    markLayoutDirty();
    needFrame();
  }

  void PdfPagesView::setTextSize(float size) {
    if (!std::isfinite(size) || size <= 0 || size == m_textSize) {
      return;
    }
    m_textSize = size;
    m_card.setTextSize(size);
    markLayoutDirty();
  }

  template <typename Change> void PdfPagesView::reflow(Change&& change, bool holdsRequests) {
    const auto place = m_layout.placeAt(m_scrollY);
    const float across = m_layout.contentWidth() > 0 ? (m_scrollX + (m_viewWidth / 2)) / m_layout.contentWidth() : 0.5F;
    if (!change()) {
      return;
    }
    m_scrollY = m_layout.yOf(place);
    m_scrollX = (across * m_layout.contentWidth()) - (m_viewWidth / 2);
    clampScroll();
    if (holdsRequests) {
      hold();
    }
    markLayoutDirty();
    needFrame();
  }

  void PdfPagesView::setZoom(float zoom) {
    if (!std::isfinite(zoom) || zoom <= 0) {
      return;
    }
    m_zoom = std::clamp(zoom, kMinZoom, kMaxZoom);
    reflow([&] { return m_layout.setZoom(m_zoom); });
  }

  void PdfPagesView::setShown(bool shown) {
    if (shown == m_shown) {
      return;
    }
    m_shown = shown;
    if (!shown) {
      m_feed.want({});
      releaseAll();
    }
    markLayoutDirty();
    needFrame();
  }

  float PdfPagesView::maxScrollX() const noexcept { return std::max(0.0F, m_layout.contentWidth() - m_viewWidth); }

  float PdfPagesView::maxScrollY() const noexcept {
    const float content = m_layout.height() + (m_detailsHeight > 0 ? kDetailsGap + m_detailsHeight : 0.0F);
    return std::max(0.0F, content - m_viewHeight);
  }

  void PdfPagesView::clampScroll() {
    m_scrollX = std::clamp(std::isfinite(m_scrollX) ? m_scrollX : 0.0F, 0.0F, maxScrollX());
    m_scrollY = std::clamp(std::isfinite(m_scrollY) ? m_scrollY : 0.0F, 0.0F, maxScrollY());
  }

  void PdfPagesView::scrollTo(float x, float y) {
    const float before = m_scrollX + m_scrollY;
    const float beforeX = m_scrollX;
    m_scrollX = std::isfinite(x) ? x : m_scrollX;
    m_scrollY = std::isfinite(y) ? y : m_scrollY;
    clampScroll();
    if (m_scrollX + m_scrollY != before || m_scrollX != beforeX) {
      markLayoutDirty();
      needFrame();
    }
  }

  // The longer side, in pixels, a page needs at its current size.
  int PdfPagesView::sideFor(std::size_t page) const {
    const float scale = m_renderer != nullptr ? m_renderer->renderScale() : 1.0F;
    const float longer = std::max(m_layout.pageWidth(), m_layout.pageHeight(page)) * std::max(0.01F, scale);
    const int raw = static_cast<int>(std::ceil(std::min(longer, static_cast<float>(kMaxPdfPageSide))));
    const auto cap = m_sideCap.find(page);
    const int side = std::clamp(((raw + kSideStep - 1) / kSideStep) * kSideStep, kSmallestSide, kMaxPdfPageSide);
    return cap == m_sideCap.end() ? side : std::min(side, cap->second);
  }

  // The pages to render, most wanted first: of those in or half a viewport from the viewport, the nearest to its
  // middle, at most kMostTextures; those that hold no picture of the size they need.
  std::vector<PdfPageFeed::Wish> PdfPagesView::wishes() {
    const float reach = m_viewHeight / 2;
    const auto window = m_layout.visible(m_scrollY - reach, m_scrollY + m_viewHeight + reach);
    const float middle = m_scrollY + (m_viewHeight / 2);
    m_wanted.clear();
    // Bounded by PdfPageLayout::kMostInBand.
    for (std::size_t page = window.first; page < window.last; ++page) {
      m_wanted.push_back(page);
    }
    const auto distance = [&](std::size_t page) {
      return std::fabs(m_layout.pageTop(page) + (m_layout.pageHeight(page) / 2) - middle);
    };
    std::ranges::sort(m_wanted, {}, distance);
    m_wanted.resize(std::min(m_wanted.size(), kMostTextures));
    std::vector<PdfPageFeed::Wish> out;
    // The tiles come after the pages' pictures, which are the placeholders under them.
    std::vector<PdfPageFeed::Wish> tiles;
    const auto shown = m_layout.visible(m_scrollY, m_scrollY + m_viewHeight);
    std::vector<PdfTilePage> inView;
    // Bounded by PdfPageLayout::kMostInBand.
    for (std::size_t page = shown.first; page < shown.last; ++page) {
      inView.push_back(
          {.page = page,
           .left = m_layout.pageLeft() - m_scrollX,
           .top = m_layout.pageTop(page) - m_scrollY,
           .width = m_layout.pageWidth(),
           .height = m_layout.pageHeight(page)}
      );
    }
    m_tilesWanted.clear();
    // Bounded by kMostPdfTiles.
    for (const auto& planned :
         planPdfTiles(inView, m_viewWidth, m_viewHeight, m_renderer != nullptr ? m_renderer->renderScale() : 1.0F)) {
      m_tilesWanted.push_back(planned.key);
      if (!m_tiles.has(planned.key) && !m_tiles.failed(planned.key)) {
        tiles.push_back({.page = planned.key.page, .side = planned.key.side, .tile = planned.rect});
      }
    }
    for (const auto page : m_wanted) {
      const auto have = m_resident.find(page);
      const int side = sideFor(page);
      if (!m_failed.contains(page) && (have == m_resident.end() || have->second.side < side)) {
        out.push_back({.page = page, .side = side});
      }
    }
    out.insert(out.end(), tiles.begin(), tiles.end());
    return out;
  }

  void PdfPagesView::update() {
    if (m_renderer == nullptr || !m_shown || m_layout.count() == 0 || m_viewHeight <= 0) {
      return;
    }
    const bool arrived = takeArrivals();
    const auto wanted = wishes();
    m_feed.want(m_hold ? std::vector<PdfPageFeed::Wish>{} : wanted);
    if (evict() || arrived) {
      markLayoutDirty();
    }
  }

  bool PdfPagesView::takeArrivals() {
    auto& textures = m_renderer->textureManager();
    bool changed = false;
    // Bounded by what the feed finished since the last frame.
    for (auto& arrived : m_feed.take()) {
      if (arrived.tile) {
        changed = takeTile(arrived) || changed;
        continue;
      }
      if (std::ranges::find(m_wanted, arrived.page) == m_wanted.end()) {
        continue; // scrolled away while it rendered
      }
      changed = true;
      if (!arrived.image) {
        noteFailure(arrived);
        continue;
      }
      const auto& image = *arrived.image;
      auto texture = textures.loadFromRgba(image.rgba.data(), image.width, image.height);
      if (!texture.valid()) {
        m_failed[arrived.page] = PdfFailure::Unreadable;
        continue;
      }
      release(arrived.page);
      m_resident[arrived.page] = {.texture = texture, .side = arrived.side};
      // A page of another shape than its listing says takes its real one.
      const float slack = std::max(0.005F, 1.5F / static_cast<float>(std::min(image.width, image.height)));
      const float ratio = static_cast<float>(image.height) / static_cast<float>(image.width);
      // A page's real shape moves the boxes, not what is being rendered: running renders and failures stand.
      reflow([&] { return m_layout.correct(arrived.page, ratio, slack); }, false);
    }
    return changed;
  }

  void PdfPagesView::release(std::size_t page) {
    const auto found = m_resident.find(page);
    if (found != m_resident.end()) {
      m_renderer->textureManager().unload(found->second.texture);
      m_resident.erase(found);
    }
  }

  void PdfPagesView::releaseAll() {
    if (m_renderer != nullptr) {
      for (auto& [page, resident] : m_resident) {
        m_renderer->textureManager().unload(resident.texture);
      }
    }
    m_resident.clear();
    m_tiles.releaseAll(m_renderer != nullptr ? &m_renderer->textureManager() : nullptr);
  }

  // Only the wanted pages, at most kMostTextures, keep their pictures, and the tiles wanted their own bounds.
  bool PdfPagesView::evict() {
    bool released = false;
    // Bounded by the pictures held.
    for (auto it = m_resident.begin(); it != m_resident.end();) {
      if (std::ranges::find(m_wanted, it->first) == m_wanted.end()) {
        m_renderer->textureManager().unload(it->second.texture);
        it = m_resident.erase(it);
        released = true;
      } else {
        ++it;
      }
    }
    return m_tiles.keep(m_tilesWanted, m_renderer->textureManager()) || released;
  }

  std::vector<std::size_t> PdfPagesView::residentPages() const {
    std::vector<std::size_t> pages;
    for (const auto& [page, resident] : m_resident) {
      pages.push_back(page);
    }
    return pages;
  }

  std::size_t PdfPagesView::textureBytes() const noexcept {
    std::size_t bytes = 0;
    for (const auto& [page, resident] : m_resident) {
      bytes += static_cast<std::size_t>(resident.texture.width) * static_cast<std::size_t>(resident.texture.height) * 4;
    }
    return bytes;
  }

  std::pair<int, int> PdfPagesView::pictureSize(std::size_t page) const {
    const auto found = m_resident.find(page);
    return found == m_resident.end() ? std::pair(0, 0)
                                     : std::pair(found->second.texture.width, found->second.texture.height);
  }

  std::optional<PdfFailure> PdfPagesView::failure(std::size_t page) const {
    const auto found = m_failed.find(page);
    return found == m_failed.end() ? std::nullopt : std::optional(found->second);
  }

  const PreviewFrame* PdfPagesView::frameOf(std::size_t page) const {
    for (std::size_t i = 0; i < m_slotsShown; ++i) {
      if (m_slots[i].page == page) {
        return m_slots[i].frame;
      }
    }
    return nullptr;
  }

  PdfPagesView::Slot& PdfPagesView::slot(std::size_t index) {
    if (index == m_slots.size()) {
      Slot made;
      made.box = static_cast<RectNode*>(m_layer->addChild(std::make_unique<RectNode>()));
      made.frame = static_cast<PreviewFrame*>(m_layer->addChild(std::make_unique<PreviewFrame>(kColumnPreviewSurface)));
      made.note = static_cast<Label*>(m_layer->addChild(std::make_unique<Label>()));
      made.note->setUseMarkup(false);
      made.note->setFontSize(m_textSize);
      made.note->setColor(colorSpecFromRole(ColorRole::OnSurfaceVariant));
      made.note->setTextAlign(TextAlign::Center);
      m_slots.push_back(made);
    }
    return m_slots[index];
  }

  void PdfPagesView::doInvalidateGpuResources(Renderer& renderer) {
    m_renderer = &renderer;
    m_resident.clear(); // the pictures went with the context: the pages are asked for again
    m_failed.clear();
    m_tiles.releaseAll(nullptr);
    markLayoutDirty();
    needFrame();
  }

  LayoutSize PdfPagesView::doMeasure(Renderer& /*renderer*/, const LayoutConstraints& constraints) {
    return constraints.constrain(
        {constraints.hasMaxWidth ? constraints.maxWidth : width(),
         constraints.hasMaxHeight ? constraints.maxHeight : height()}
    );
  }

  void PdfPagesView::doLayout(Renderer& renderer) {
    m_renderer = &renderer;
    const float w = width();
    const float h = height();
    m_viewHeight = h;
    if (w != m_viewWidth) {
      m_viewWidth = w;
      reflow([&] { return m_layout.setWidth(w); });
    }
    m_layer->setPosition(0, 0);
    m_layer->setFrameSize(w, h);
    m_area->setPosition(0, 0);
    m_area->setFrameSize(w, h);
    // The card is as wide as the pages' margins leave, and does not scroll sideways.
    const float cardWidth = std::max(1.0F, w - (2 * kPreviewImageInset));
    const float cardHeight = m_card.fit(renderer, cardWidth);
    m_detailsHeight = cardHeight;
    clampScroll();
    placeSlots(renderer);
    if (cardHeight > 0) {
      m_card.node().arrange(
          renderer, {kPreviewImageInset, m_layout.height() + kDetailsGap - m_scrollY, cardWidth, cardHeight}
      );
    }
    layoutBars(renderer);
  }

  void PdfPagesView::placeSlots(Renderer& renderer) {
    const auto window = m_shown ? m_layout.visible(m_scrollY, m_scrollY + m_viewHeight) : PdfPageLayout::Window{};
    m_slotsShown = window.last - window.first;
    const float left = m_layout.pageLeft() - m_scrollX;
    for (std::size_t i = 0; i < m_slots.size() || i < m_slotsShown; ++i) {
      auto& place = slot(i);
      const bool used = i < m_slotsShown;
      place.box->setVisible(false);
      place.frame->setVisible(used);
      place.note->setVisible(false);
      if (!used) {
        continue;
      }
      const std::size_t page = window.first + i;
      place.page = page;
      const float top = m_layout.pageTop(page) - m_scrollY;
      const float pageWidth = m_layout.pageWidth();
      const float pageHeight = m_layout.pageHeight(page);
      const auto have = m_resident.find(page);
      const auto tiled = placeTiles(place, page, left, top);
      if (have != m_resident.end() || tiled) {
        const auto texture = have != m_resident.end() ? have->second.texture : TextureHandle{};
        place.frame->setTexture(texture.id);
        place.frame->image().setTextureSize(texture.width, texture.height);
        place.frame->setPicture(0, 0, pageWidth, pageHeight);
        place.frame->arrange(
            renderer, {tiled ? tiled->first : left, tiled ? tiled->second : top, pageWidth, pageHeight}
        );
        continue;
      }
      place.frame->setTexture({});
      place.box->setVisible(true);
      place.box->setStyle(boxStyle());
      place.box->setPosition(left, top);
      place.box->setFrameSize(pageWidth, pageHeight);
      if (const auto failed = failure(page)) {
        place.note->setVisible(true);
        place.note->setFontSize(m_textSize);
        place.note->setText(sentenceFor(*failed));
        // In the part of the box that is in view: a box taller or wider than the view has its middle out of it.
        const float inLeft = std::max(left, 0.0F);
        const float inTop = std::max(top, 0.0F);
        const float inWidth = std::max(1.0F, std::min(left + pageWidth, m_viewWidth) - inLeft);
        const float inHeight = std::max(1.0F, std::min(top + pageHeight, m_viewHeight) - inTop);
        place.note->setMaxWidth(std::max(1.0F, inWidth - (2 * Style::spaceSm)));
        place.note->measure(renderer);
        // ...but never outside the box itself: a sliver in view is smaller than the sentence.
        const float noteX = inLeft + std::round((inWidth - place.note->width()) / 2);
        const float noteY = inTop + std::round((inHeight - place.note->height()) / 2);
        place.note->arrange(
            renderer,
            {std::clamp(noteX, left, std::max(left, left + pageWidth - place.note->width())),
             std::clamp(noteY, top, std::max(top, top + pageHeight - place.note->height())), place.note->width(),
             place.note->height()}
        );
      }
    }
  }

  void PdfPagesView::layoutBars(Renderer& renderer) {
    const float thickness = Style::scrollbarWidth;
    const bool vertical = maxScrollY() > 0;
    const bool horizontal = maxScrollX() > 0;
    m_verticalBar->setVisible(vertical);
    m_horizontalBar->setVisible(horizontal);
    if (vertical) {
      const float content = m_viewHeight + maxScrollY();
      m_verticalBar->update(m_viewHeight, content, m_scrollY);
      m_verticalBar->arrange(
          renderer, {m_viewWidth - thickness, 0, thickness, m_viewHeight - (horizontal ? thickness : 0.0F)}
      );
    }
    if (horizontal) {
      m_horizontalBar->update(m_viewWidth, m_layout.contentWidth(), m_scrollX);
      m_horizontalBar->arrange(
          renderer, {0, m_viewHeight - thickness, m_viewWidth - (vertical ? thickness : 0.0F), thickness}
      );
    }
  }
} // namespace luciole
