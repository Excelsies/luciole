#pragma once

#include "thumbnails/pdf_pages.h"

#include <cstddef>
#include <vector>

namespace luciole {
  // Tiles kept for a document at once, and the most bytes of their pictures: a full tile is 513 pixels square, a
  // little over 1 MiB of RGBA, so the bytes bound is the tighter, at 63 full tiles. Enough for a 4,000 by 2,400 pixel
  // view and a tile of reach around it.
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
  // The rectangle of tile `column`, `row` in the page's pixels: kPdfTileSide pixels on each side and kPdfTileOverlap
  // more into the next tile, cut at the page's edge.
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
  // Where tile `column`, `row` is drawn, from the corner of its page's box, at output scale `scale`: one device pixel
  // for each pixel of the tile, so its pixels meet the screen's, and each tile starts where the step of the grid puts
  // it. The tiles end where the page's pixels do, which is within two device pixels of the box's size, and the box
  // clips what is past it.
  PdfTilePlace pdfTilePlace(const PdfTileGrid& grid, int column, int row, float scale);
} // namespace luciole
