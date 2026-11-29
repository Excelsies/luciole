#include "ui/workbench/pdf_tiles.h"

#include "ui/workbench/pdf_page_layout.h"

#include <algorithm>
#include <cmath>

namespace luciole {
  namespace {
    // The renderer rounds a size up, but not a size that is a whole number to within floating point error.
    constexpr double kRoundingSlack = 1e-3;

    int pixelsFor(double value) { return std::max(1, static_cast<int>(std::ceil(value - kRoundingSlack))); }

    int tilesAcross(int pixels) { return (pixels + kPdfTileSide - 1) / kPdfTileSide; }
  } // namespace

  int pdfTileScaleFor(float width, float height, float scale) {
    if (!std::isfinite(width)
        || !std::isfinite(height)
        || !std::isfinite(scale)
        || width <= 0
        || height <= 0
        || scale <= 0) {
      return 0;
    }
    const double device = static_cast<double>(std::max(width, height)) * static_cast<double>(scale);
    if (device > static_cast<double>(kMaxPdfTileScale)) {
      return kMaxPdfTileScale;
    }
    const int side = pixelsFor(device);
    return side <= kMaxPdfPageSide ? 0 : side;
  }

  PdfTileGrid pdfTileGrid(float ratio, int side) {
    side = std::clamp(side, 1, kMaxPdfTileScale);
    const double shape = std::clamp(
        std::isfinite(ratio) ? static_cast<double>(ratio) : 1.0, static_cast<double>(PdfPageLayout::kMinRatio),
        static_cast<double>(PdfPageLayout::kMaxRatio)
    );
    PdfTileGrid grid{.side = side};
    if (shape >= 1.0) {
      grid.height = side;
      grid.width = pixelsFor(side / shape);
    } else {
      grid.width = side;
      grid.height = pixelsFor(side * shape);
    }
    grid.columns = tilesAcross(grid.width);
    grid.rows = tilesAcross(grid.height);
    return grid;
  }

  PdfTileRect pdfTileRect(const PdfTileGrid& grid, int column, int row) {
    const int x = column * kPdfTileSide;
    const int y = row * kPdfTileSide;
    return {
        .x = x,
        .y = y,
        .width = std::clamp(grid.width - x, 1, kPdfTileSide),
        .height = std::clamp(grid.height - y, 1, kPdfTileSide)
    };
  }

  std::vector<PdfTileIndex> visibleTiles(const PdfTileGrid& grid, float left, float top, float right, float bottom) {
    std::vector<PdfTileIndex> out;
    if (!(right > left) || !(bottom > top)) {
      return out;
    }
    const auto first = [](float edge) { return std::max(0.0F, std::floor(edge / static_cast<float>(kPdfTileSide))); };
    const auto last = [](float edge, int count) {
      return std::min(static_cast<float>(count), std::ceil(edge / static_cast<float>(kPdfTileSide)));
    };
    const int column0 = static_cast<int>(first(left));
    const int column1 = static_cast<int>(last(right, grid.columns));
    const int row0 = static_cast<int>(first(top));
    const int row1 = static_cast<int>(last(bottom, grid.rows));
    // Bounded by the grid's rows and columns, and by kMostPdfTiles.
    for (int row = row0; row < row1; ++row) {
      for (int column = column0; column < column1; ++column) {
        if (out.size() == kMostPdfTiles) {
          return out;
        }
        out.push_back({.column = column, .row = row});
      }
    }
    return out;
  }

  PdfTilePlace
  pdfTilePlace(const PdfTileGrid& grid, int column, int row, float pageWidth, float pageHeight, float scale) {
    // An edge in device pixels: the tile's edge among the page's pixels, scaled to the page's device size.
    const auto edge = [&](int pixel, int total, float logical) {
      const double device = static_cast<double>(logical) * static_cast<double>(scale);
      return std::round(static_cast<double>(std::min(pixel, total)) * device / static_cast<double>(total));
    };
    const double x0 = edge(column * kPdfTileSide, grid.width, pageWidth);
    const double x1 = edge((column + 1) * kPdfTileSide, grid.width, pageWidth);
    const double y0 = edge(row * kPdfTileSide, grid.height, pageHeight);
    const double y1 = edge((row + 1) * kPdfTileSide, grid.height, pageHeight);
    const double per = 1.0 / static_cast<double>(scale);
    return {
        .x = static_cast<float>(x0 * per),
        .y = static_cast<float>(y0 * per),
        .width = static_cast<float>((x1 - x0) * per),
        .height = static_cast<float>((y1 - y0) * per),
    };
  }
} // namespace luciole
