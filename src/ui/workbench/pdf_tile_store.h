#pragma once

#include "render/core/texture_handle.h"
#include "thumbnails/pdf_pages.h"

#include <compare>
#include <cstddef>
#include <map>
#include <set>
#include <utility>
#include <vector>

class TextureManager;

namespace luciole {
  // The pictures of the tiles a PdfPagesView holds, within kMostPdfTiles and kMostPdfTileBytes (pdf_tiles.h), and the
  // tiles whose render failed. A tile is named by its page, the longer side of the page it is cut from, and its place
  // in that page's grid, so a tile of another scale is another tile. Main context only.
  class PdfTileStore {
  public:
    struct Key {
      std::size_t page = 0;
      int side = 0;
      int column = 0;
      int row = 0;
      auto operator<=>(const Key&) const = default;
    };

    bool has(const Key& key) const { return m_tiles.contains(key); }
    bool failed(const Key& key) const { return m_failed.contains(key); }
    const TextureHandle* find(const Key& key) const;
    // The side of the tiles held for `page`, or 0.
    int sideOf(std::size_t page) const;
    // The tiles held for `page` at `side`, in grid order.
    std::vector<std::pair<Key, TextureHandle>> of(std::size_t page, int side) const;
    std::size_t count() const noexcept { return m_tiles.size(); }
    std::size_t bytes() const noexcept { return m_bytes; }
    std::size_t failedCount() const noexcept { return m_failed.size(); }

    // Holds `texture` for `key`, in place of any before it.
    void put(const Key& key, const TextureHandle& texture, TextureManager& textures);
    void fail(const Key& key) { m_failed.insert(key); }
    // Forgets the failures of tiles not in `wanted`, so a tile that fails is asked for again only once it has left
    // them and come back, never while it stays in. Frees every tile not in `wanted`, then the farthest until the count
    // and the bytes are within bounds; `wanted` is ordered nearest first. True when a picture was freed.
    bool keep(const std::vector<Key>& wanted, TextureManager& textures);
    // Frees every tile and forgets the failures; `textures` is null when the pictures went with their context.
    void releaseAll(TextureManager* textures);

  private:
    void drop(std::map<Key, TextureHandle>::iterator at, TextureManager& textures);

    std::map<Key, TextureHandle> m_tiles;
    std::set<Key> m_failed;
    std::size_t m_bytes = 0;
  };

  // A page in view: its box in the view's coordinates, in logical pixels.
  struct PdfTilePage {
    std::size_t page = 0;
    float left = 0;
    float top = 0;
    float width = 0;
    float height = 0;
  };
  struct PdfPlannedTile {
    PdfTileStore::Key key;
    PdfTileRect rect;
  };
  // The tiles the pages in view need at output scale `scale`, nearest the middle of the view first, at most
  // kMostPdfTiles: for each page shown larger than a whole-page render, the tiles that touch the view and a tile's
  // width around it.
  std::vector<PdfPlannedTile>
  planPdfTiles(const std::vector<PdfTilePage>& pages, float viewWidth, float viewHeight, float scale);
} // namespace luciole
