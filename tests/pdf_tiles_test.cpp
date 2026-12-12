#include "test_check.h"
#include "thumbnails/pdf_pages.h"
#include "ui/workbench/pdf_tile_store.h"
#include "ui/workbench/pdf_tiles.h"
#include "ui/workbench/workbench_preferences.h"

#include <cmath>
#include <print>
#include <vector>

// The grid a page's tiles lie on and where each tile is drawn: tiles cover the page with no gap or overlap, on device
// pixels, at every zoom step of the size control and at output scales 1, 1.25 and 2.
namespace {
  using luciole::PdfTileGrid;

  void gridsFollowTheShapeOfThePage() {
    // A4 at 4,000 pixels on the longer side: 4,000 high, 2,827 wide (595 / 842 of 4,000, rounded up as the renderer
    // does).
    const auto portrait = luciole::pdfTileGrid(842.0F / 595.0F, 4000);
    TEST_CHECK(portrait.height == 4000 && portrait.width == 2827);
    TEST_CHECK(portrait.columns == 6 && portrait.rows == 8);
    const auto landscape = luciole::pdfTileGrid(595.0F / 842.0F, 4000);
    TEST_CHECK(landscape.width == 4000 && landscape.height == 2827);
    TEST_CHECK(landscape.columns == 8 && landscape.rows == 6);
    // A page that is exactly one tile wide has one column, and one pixel more has two.
    TEST_CHECK(luciole::pdfTileGrid(2.0F, 1024).columns == 1);
    TEST_CHECK(luciole::pdfTileGrid(1.0F / 1.0F, 513).columns == 2);
  }

  void rectsCutTheLastTileAtThePageEdge() {
    const auto grid = luciole::pdfTileGrid(842.0F / 595.0F, 4000);
    const auto first = luciole::pdfTileRect(grid, 0, 0);
    TEST_CHECK(first.x == 0 && first.y == 0 && first.width == 513 && first.height == 513);
    const auto last = luciole::pdfTileRect(grid, grid.columns - 1, grid.rows - 1);
    TEST_CHECK(last.x == 2560 && last.width == 267);
    TEST_CHECK(last.y == 3584 && last.height == 4000 - 3584);
  }

  void theTilesOfARegionAreTheOnesItTouches() {
    const auto grid = luciole::pdfTileGrid(842.0F / 595.0F, 4000);
    // One pixel inside the corner of a tile touches it; one pixel before the next does not.
    const auto one = luciole::visibleTiles(grid, 10, 10, 511, 511);
    TEST_CHECK(one.size() == 1 && one[0].column == 0 && one[0].row == 0);
    const auto across = luciole::visibleTiles(grid, 500, 500, 520, 520);
    TEST_CHECK(across.size() == 4);
    TEST_CHECK(luciole::visibleTiles(grid, -500, -500, -1, -1).empty());
    TEST_CHECK(luciole::visibleTiles(grid, 99999, 0, 100000, 10).empty());
    // A region of the whole page gives every tile, and never more than the bound.
    const auto all = luciole::visibleTiles(grid, 0, 0, 1e9F, 1e9F);
    TEST_CHECK(all.size() == static_cast<std::size_t>(grid.columns * grid.rows));
    const auto huge = luciole::pdfTileGrid(1.0F, luciole::kMaxPdfTileScale);
    TEST_CHECK(luciole::visibleTiles(huge, 0, 0, 1e9F, 1e9F).size() == luciole::kMostPdfTiles);
  }

  bool onDevicePixels(float logical, float scale) {
    const float device = logical * scale;
    return std::fabs(device - std::round(device)) < 0.01F;
  }

  // Each tile reaches one pixel into its neighbor, every edge is on a device pixel, the tiles end where the page's
  // pixels do, and that is within two device pixels of the size the page is shown at.
  void tilesMeetOnDevicePixels() {
    int checked = 0;
    for (const float scale : {1.0F, 1.25F, 2.0F}) {
      for (const int percent : luciole::kPreviewSizes) {
        for (const float pane : {700.0F, 1100.0F, 1900.0F}) {
          for (const float ratio : {842.0F / 595.0F, 595.0F / 842.0F}) {
            const float width = (pane - 24.0F) * static_cast<float>(percent) / 100.0F;
            const float height = width * ratio;
            const int side = luciole::pdfTileScaleFor(width, height, scale);
            if (side == 0) {
              continue; // shown whole
            }
            ++checked;
            const auto grid = luciole::pdfTileGrid(ratio, side);
            TEST_CHECK(std::fabs(static_cast<float>(grid.width) - (width * scale)) < 2.0F);
            TEST_CHECK(std::fabs(static_cast<float>(grid.height) - (height * scale)) < 2.0F);
            for (int row = 0; row < grid.rows; ++row) {
              for (int column = 0; column < grid.columns; ++column) {
                const auto at = luciole::pdfTilePlace(grid, column, row, scale);
                TEST_CHECK(onDevicePixels(at.x, scale) && onDevicePixels(at.y, scale));
                TEST_CHECK(onDevicePixels(at.width, scale) && onDevicePixels(at.height, scale));
                TEST_CHECK(at.width > 0 && at.height > 0);
                if (column + 1 < grid.columns) {
                  // Each tile reaches one pixel into the next, whose own edge is drawn over it.
                  TEST_NEAR(
                      at.x + at.width, luciole::pdfTilePlace(grid, column + 1, row, scale).x + (1.0F / scale), 0.001F
                  );
                } else {
                  TEST_NEAR((at.x + at.width) * scale, static_cast<float>(grid.width), 0.01F);
                }
                if (row + 1 < grid.rows) {
                  TEST_NEAR(
                      at.y + at.height, luciole::pdfTilePlace(grid, column, row + 1, scale).y + (1.0F / scale), 0.001F
                  );
                } else {
                  TEST_NEAR((at.y + at.height) * scale, static_cast<float>(grid.height), 0.01F);
                }
              }
            }
          }
        }
      }
    }
    TEST_CHECK(checked > 40);
  }

  // A page that a whole-page picture shows sharp needs no tiles; one shown larger than that does, up to a bound.
  void tilesAreForPagesLargerThanAWholePage() {
    TEST_CHECK(luciole::pdfTileScaleFor(500, 700, 2.0F) == 0);   // 1,400 pixels
    TEST_CHECK(luciole::pdfTileScaleFor(1024, 1024, 2.0F) == 0); // 2,048: the whole page is as large
    TEST_CHECK(luciole::pdfTileScaleFor(1025, 1000, 2.0F) == 2050);
    TEST_CHECK(luciole::pdfTileScaleFor(3000, 4000, 2.0F) == 8000);
    TEST_CHECK(luciole::pdfTileScaleFor(30000, 40000, 2.0F) == luciole::kMaxPdfTileScale);
    TEST_CHECK(luciole::pdfTileScaleFor(0, 0, 1.0F) == 0);
    TEST_CHECK(luciole::pdfTileScaleFor(std::nanf(""), 3000, 1.0F) == 0);
  }
  // The tiles asked for are those that touch the view and a tile's width around it, nearest the middle first, and
  // none for a page a whole-page picture serves.
  void theTilesPlannedAreTheOnesNearTheView() {
    // A page 2,208 by 3,125 logical pixels at scale 1, its corner far up and to the left: the view is inside it.
    const luciole::PdfTilePage big{.page = 3, .left = -1500, .top = -1000, .width = 2208, .height = 3125};
    const auto planned = luciole::planPdfTiles({big}, 760, 500, 1.0F);
    TEST_CHECK(!planned.empty() && planned.size() <= luciole::kMostPdfTiles);
    // The view covers pixels 1,500 to 2,260 across and 1,000 to 1,500 down: columns 2 to 4 and rows 1 to 2, with a
    // tile around.
    for (const auto& tile : planned) {
      TEST_CHECK(tile.key.page == 3 && tile.key.side == 3125);
      TEST_CHECK(tile.key.column >= 1 && tile.key.column <= 5 && tile.key.row >= 0 && tile.key.row <= 3);
      TEST_CHECK(tile.rect.x == tile.key.column * 512 && tile.rect.y == tile.key.row * 512);
    }
    // The middle of the view, pixel (1,880, 1,250), is in column 3, row 2: that tile comes first.
    TEST_CHECK(planned.front().key.column == 3 && planned.front().key.row == 2);
    const auto small = luciole::PdfTilePage{.page = 0, .left = 12, .top = 12, .width = 376, .height = 532};
    TEST_CHECK(luciole::planPdfTiles({small}, 400, 500, 1.0F).empty());
    TEST_CHECK(luciole::planPdfTiles({}, 400, 500, 1.0F).empty());
    // Many pages in view still give no more than the bound.
    std::vector<luciole::PdfTilePage> pages;
    pages.reserve(10);
    for (std::size_t page = 0; page < 10; ++page) {
      pages.push_back(
          {.page = page, .left = -3000, .top = static_cast<float>(page) * 40, .width = 8000, .height = 8000}
      );
    }
    TEST_CHECK(luciole::planPdfTiles(pages, 4000, 2400, 1.0F).size() == luciole::kMostPdfTiles);
  }
} // namespace

int main() {
  gridsFollowTheShapeOfThePage();
  rectsCutTheLastTileAtThePageEdge();
  theTilesOfARegionAreTheOnesItTouches();
  tilesMeetOnDevicePixels();
  tilesAreForPagesLargerThanAWholePage();
  theTilesPlannedAreTheOnesNearTheView();
  std::println("pdf-tiles: all checks passed");
  return 0;
}
