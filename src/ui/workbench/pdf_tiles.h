#pragma once

#include "thumbnails/pdf_pages.h"

#include <cstddef>
#include <vector>

namespace luciole {
  // Tiles kept for a document at once, and the most bytes of their pictures: a tile of kPdfTileSide pixels square is
  // 1 MiB of RGBA, so the two bounds agree for full tiles and the bytes bound is the tighter for the cut ones at a
  // page's edge. Enough for a 4,000 by 2,400 pixel view and a tile of reach around it.
  inline constexpr std::size_t kMostPdfTiles = 64;
  inline constexpr std::size_t kMostPdfTileBytes = 64U * 1024U * 1024U;

  // The tiles one page is cut into at a scale: the page's pixels, as the renderer makes them, in columns and rows of
  // kPdfTileSide.
  struct PdfTileGrid {
    int side = 0; // the longer side in pixels
    int width = 0;
    int height = 0;
    int columns = 0;
    int rows = 0;
  };
  struct PdfTileIndex {
    int column = 0;
    int row = 0;
    bool operator==(const PdfTileIndex&) const = default;
  };

  // The longer side, in pixels, that tiles of a page `width` by `height` logical pixels at output scale `scale`
  // are cut from: the page's own size in device pixels, rounded up; 0 where a whole-page render of at most
  // kMaxPdfPageSide is as large as the page is shown; at most kMaxPdfTileScale. A size that is not positive and finite
  // is 0.
  int pdfTileScaleFor(float width, float height, float scale);
  // The grid of a page whose height over width is `ratio` (clamped to PdfPageLayout's bounds) at `side` pixels on its
  // longer side, its size as the renderer rounds it up. `side` is clamped to [1, kMaxPdfTileScale].
  PdfTileGrid pdfTileGrid(float ratio, int side);
  // The rectangle of tile `column`, `row` in the page's pixels, the last in a row or column cut at the page's edge.
  PdfTileRect pdfTileRect(const PdfTileGrid& grid, int column, int row);
  // The tiles that region [left, right) by [top, bottom) of the page's pixels touches, row by row; at most
  // kMostPdfTiles.
  std::vector<PdfTileIndex> visibleTiles(const PdfTileGrid& grid, float left, float top, float right, float bottom);

  struct PdfTilePlace {
    float x = 0;
    float y = 0;
    float width = 0;
    float height = 0;
  };
  // Where tile `column`, `row` is drawn in a page box `pageWidth` by `pageHeight` logical pixels at output scale
  // `scale`, from the box's corner: each edge rounded to a device pixel from the page's own pixels, so neighbors share
  // their edge, and the tiles end where the page does.
  PdfTilePlace
  pdfTilePlace(const PdfTileGrid& grid, int column, int row, float pageWidth, float pageHeight, float scale);
} // namespace luciole
