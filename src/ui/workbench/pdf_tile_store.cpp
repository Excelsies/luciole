#include "ui/workbench/pdf_tile_store.h"

#include "render/core/texture_manager.h"
#include "ui/workbench/pdf_tiles.h"

#include <algorithm>
#include <cmath>

namespace luciole {
  namespace {
    std::size_t bytesOf(const TextureHandle& texture) {
      return static_cast<std::size_t>(texture.width) * static_cast<std::size_t>(texture.height) * 4;
    }
  } // namespace

  const TextureHandle* PdfTileStore::find(const Key& key) const {
    const auto found = m_tiles.find(key);
    return found == m_tiles.end() ? nullptr : &found->second;
  }

  int PdfTileStore::sideOf(std::size_t page) const {
    const auto found = std::ranges::find_if(m_tiles, [&](const auto& tile) { return tile.first.page == page; });
    return found == m_tiles.end() ? 0 : found->first.side;
  }

  std::vector<std::pair<PdfTileStore::Key, TextureHandle>> PdfTileStore::of(std::size_t page, int side) const {
    std::vector<std::pair<Key, TextureHandle>> out;
    for (const auto& [key, texture] : m_tiles) {
      if (key.page == page && key.side == side) {
        out.emplace_back(key, texture);
      }
    }
    return out;
  }

  void PdfTileStore::drop(std::map<Key, TextureHandle>::iterator at, TextureManager& textures) {
    m_bytes -= bytesOf(at->second);
    textures.unload(at->second);
    m_tiles.erase(at);
  }

  void PdfTileStore::put(const Key& key, const TextureHandle& texture, TextureManager& textures) {
    if (const auto found = m_tiles.find(key); found != m_tiles.end()) {
      drop(found, textures);
    }
    m_tiles.emplace(key, texture);
    m_bytes += bytesOf(texture);
  }

  bool PdfTileStore::keep(const std::vector<Key>& wanted, TextureManager& textures) {
    bool freed = false;
    // A failure is forgotten once its tile is no longer wanted, so it is asked again only after leaving and coming
    // back; bounded by the failures held.
    std::erase_if(m_failed, [&](const Key& key) { return std::ranges::find(wanted, key) == wanted.end(); });
    // Bounded by the tiles held.
    for (auto it = m_tiles.begin(); it != m_tiles.end();) {
      if (std::ranges::find(wanted, it->first) == wanted.end()) {
        const auto next = std::next(it);
        drop(it, textures);
        it = next;
        freed = true;
      } else {
        ++it;
      }
    }
    // Bounded by the tiles held: each pass frees one, the one wanted last.
    while (m_tiles.size() > kMostPdfTiles || m_bytes > kMostPdfTileBytes) {
      std::size_t farthest = 0;
      auto victim = m_tiles.end();
      for (auto it = m_tiles.begin(); it != m_tiles.end(); ++it) {
        const auto rank = static_cast<std::size_t>(std::ranges::find(wanted, it->first) - wanted.begin());
        if (victim == m_tiles.end() || rank >= farthest) {
          farthest = rank;
          victim = it;
        }
      }
      drop(victim, textures);
      freed = true;
    }
    return freed;
  }

  std::vector<PdfPlannedTile>
  planPdfTiles(const std::vector<PdfTilePage>& pages, float viewWidth, float viewHeight, float scale) {
    struct Candidate {
      PdfPlannedTile tile;
      float distance = 0;
    };
    std::vector<Candidate> found;
    const auto reach = static_cast<float>(kPdfTileSide);
    // Bounded by the pages in view, each by kMostPdfTiles.
    for (const auto& page : pages) {
      const int side = pdfTileScaleFor(page.width, page.height, scale);
      if (side == 0) {
        continue;
      }
      const auto grid = pdfTileGrid(page.height / page.width, side);
      const float pixels = static_cast<float>(grid.width) / page.width; // the page's pixels per logical pixel
      for (const auto& at : visibleTiles(
               grid, (-page.left * pixels) - reach, (-page.top * pixels) - reach,
               ((viewWidth - page.left) * pixels) + reach, ((viewHeight - page.top) * pixels) + reach
           )) {
        const auto rect = pdfTileRect(grid, at.column, at.row);
        const float x = page.left + ((static_cast<float>(rect.x) + (static_cast<float>(rect.width) / 2)) / pixels);
        const float y = page.top + ((static_cast<float>(rect.y) + (static_cast<float>(rect.height) / 2)) / pixels);
        found.push_back(
            {.tile = {.key = {.page = page.page, .side = side, .column = at.column, .row = at.row}, .rect = rect},
             .distance = std::hypot(x - (viewWidth / 2), y - (viewHeight / 2))}
        );
      }
    }
    std::ranges::stable_sort(found, {}, &Candidate::distance);
    found.resize(std::min(found.size(), kMostPdfTiles));
    std::vector<PdfPlannedTile> out;
    out.reserve(found.size());
    for (const auto& candidate : found) {
      out.push_back(candidate.tile);
    }
    return out;
  }

  void PdfTileStore::releaseAll(TextureManager* textures) {
    if (textures != nullptr) {
      for (auto& [key, texture] : m_tiles) {
        textures->unload(texture);
      }
    }
    m_tiles.clear();
    m_failed.clear();
    m_bytes = 0;
  }
} // namespace luciole
