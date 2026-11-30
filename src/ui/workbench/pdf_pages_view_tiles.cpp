#include "core/log.h"
#include "render/core/renderer.h"
#include "render/core/texture_manager.h"
#include "render/scene/image_node.h"
#include "ui/controls/label.h"
#include "ui/controls/preview_frame.h"
#include "ui/workbench/pdf_pages_view.h"
#include "ui/workbench/pdf_tiles.h"

#include <algorithm>
#include <cmath>
#include <string>

// The tiles of PdfPagesView: taking a rendered one in, and drawing the ones held over a page's picture.
namespace luciole {
  namespace {
    const Logger kLog("pdf-tiles");
    // The most times a page's picture is asked again at half the size after it ran out of time.
    constexpr int kMostHalvings = 2;

    std::string_view reasonIn(PdfFailure reason) {
      switch (reason) {
      case PdfFailure::TimedOut:
        return "timed out";
      case PdfFailure::Changed:
        return "the file changed";
      case PdfFailure::TooLarge:
        return "too large";
      case PdfFailure::Encrypted:
        return "needs a password";
      case PdfFailure::Cancelled:
        return "cancelled";
      case PdfFailure::Unreadable:
        break;
      }
      return "unreadable";
    }
  } // namespace

  bool PdfPagesView::takeTile(PdfPageFeed::Arrived& arrived) {
    const PdfTileStore::Key key{
        .page = arrived.page,
        .side = arrived.side,
        .column = arrived.tile->x / kPdfTileSide,
        .row = arrived.tile->y / kPdfTileSide
    };
    if (std::ranges::find(m_tilesWanted, key) == m_tilesWanted.end()) {
      return false; // scrolled or zoomed away while it rendered
    }
    auto& textures = m_renderer->textureManager();
    if (arrived.image) {
      const auto& image = *arrived.image;
      const auto texture = textures.loadFromRgba(image.rgba.data(), image.width, image.height);
      if (texture.valid()) {
        m_tiles.put(key, texture, textures);
        return true;
      }
    }
    // The placeholder stays; the failure is written once, and the mark holds while the tile is wanted.
    const auto reason = arrived.image ? PdfFailure::Unreadable : arrived.image.error();
    if (m_tileFailureLogged.emplace(key.page, reason).second) {
      kLog.warn("tiles of page {} at {} pixels could not be rendered: {}", key.page + 1, key.side, reasonIn(reason));
    }
    ++m_tileFailures;
    m_tiles.fail(key);
    return true;
  }

  void PdfPagesView::noteFailure(const PdfPageFeed::Arrived& arrived) {
    const auto reason = arrived.image.error();
    if (reason == PdfFailure::TimedOut && arrived.side > kSmallestSide && ++m_timeouts[arrived.page] <= kMostHalvings) {
      m_sideCap[arrived.page] = std::max(kSmallestSide, arrived.side / 2);
      kLog.warn("page {} timed out at {} pixels, drawn at {}", arrived.page + 1, arrived.side, m_sideCap[arrived.page]);
      return; // asked again at the smaller size by the next frame
    }
    kLog.warn("page {} at {} pixels could not be rendered: {}", arrived.page + 1, arrived.side, reasonIn(reason));
    m_failed[arrived.page] = reason;
  }

  const Label* PdfPagesView::noteLabelOf(std::size_t page) const {
    for (std::size_t i = 0; i < m_slotsShown; ++i) {
      if (m_slots[i].page == page && m_slots[i].note->visible()) {
        return m_slots[i].note;
      }
    }
    return nullptr;
  }

  std::string PdfPagesView::noteOf(std::size_t page) const {
    const auto* note = noteLabelOf(page);
    return note != nullptr ? note->text() : std::string();
  }

  std::optional<std::pair<float, float>>
  PdfPagesView::placeTiles(Slot& place, std::size_t page, float left, float top) {
    const float scale = std::max(0.01F, m_renderer->renderScale());
    const float width = m_layout.pageWidth();
    const float height = m_layout.pageHeight(page);
    const int side = pdfTileScaleFor(width, height, scale);
    const auto held = side > 0 ? m_tiles.of(page, side) : std::vector<std::pair<PdfTileStore::Key, TextureHandle>>{};
    if (held.empty()) {
      place.frame->setOverlays(0);
      return std::nullopt;
    }
    const auto grid = pdfTileGrid(height / width, side);
    // Bounded by kMostPdfTiles.
    for (std::size_t i = 0; i < held.size(); ++i) {
      const auto& [key, texture] = held[i];
      const auto at = pdfTilePlace(grid, key.column, key.row, scale);
      auto& image = place.frame->overlay(i);
      image.setTextureId(texture.id);
      image.setTextureSize(texture.width, texture.height);
      image.setPosition(at.x, at.y);
      image.setFrameSize(at.width, at.height);
    }
    place.frame->setOverlays(held.size());
    // The page's own corner on a device pixel, so its tiles' pixels meet the screen's.
    return std::pair{std::round(left * scale) / scale, std::round(top * scale) / scale};
  }
} // namespace luciole
