#include "fs/cancel_token.h"
#include "pdf_fixture.h"
#include "slow_pdf_tools.h"
#include "temp_folder.h"
#include "test_check.h"
#include "thumbnails/pdf_pages.h"

#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <print>
#include <string>
#include <string_view>
#include <thread>
#include <unistd.h>
#include <vector>

// The PDF reader behind the Workbench preview: the document's page count and shapes from pdfinfo, and one page at a
// time from pdftoppm, both in the resource-limited provider process. Fixtures are real PDF files.
namespace {
  namespace fs = std::filesystem;
  using luciole::PdfFailure;
  using luciole::PdfSource;

  PdfSource write(const luciole::test::TempFolder& folder, const std::string& name, const std::string& bytes) {
    const auto path = folder.path() / name;
    std::ofstream(path, std::ios::binary) << bytes;
    return {.path = path.string(), .size = fs::file_size(path), .modified = std::nullopt};
  }

  void theInfoTextIsParsedPageByPage() {
    const auto info = luciole::parsePdfInfo(
        "Title:           Notes\n"
        "Pages:           3\n"
        "Encrypted:       no\n"
        "Page    1 size:  595.276 x 841.89 pts (A4)\n"
        "Page    1 rot:   0\n"
        "Page    2 size:  200 x 100 pts\n"
        "Page    2 rot:   90\n"
        "Page    3 size:  300 x 100 pts\n"
        "Page    3 rot:   270\n"
        "File size:       1000 bytes\n"
    );
    TEST_CHECK(info.has_value());
    TEST_CHECK(info->pages == 3);
    TEST_CHECK(info->pageSize == "595.276 x 841.89 pts (A4)");
    TEST_CHECK(info->shapes.size() == 3);
    TEST_CHECK(info->shapes[0].width == 595.276F && info->shapes[0].height == 841.89F);
    // A rotated page is shown on its side, so its shape is turned.
    TEST_CHECK(info->shapes[1].width == 100 && info->shapes[1].height == 200);
    TEST_CHECK(info->shapes[2].width == 100 && info->shapes[2].height == 300);
  }

  void textWithoutPagesIsRefused() {
    TEST_CHECK(!luciole::parsePdfInfo("Title: x\n").has_value());
    TEST_CHECK(!luciole::parsePdfInfo("Pages: 0\n").has_value());
    TEST_CHECK(!luciole::parsePdfInfo("Pages: many\n").has_value());
    TEST_CHECK(!luciole::parsePdfInfo("Pages: 2\nPage 1 size: -5 x 10 pts\n").has_value());
  }

  void pagesWithoutAShapeTakeTheFirstOnes() {
    const auto info = luciole::parsePdfInfo("Pages: 3\nPage    1 size:  200 x 300 pts\nPage    1 rot:   0\n");
    TEST_CHECK(info && info->shapes.size() == 3);
    TEST_CHECK(info->shapes[2].width == 200 && info->shapes[2].height == 300);
  }

  void aHugeCountKeepsOnlyTheShapesItCanLayOut() {
    std::string text = "Pages:           2100\n";
    for (int page = 1; page <= 2100; ++page) {
      text += std::format("Page {:4} size:  100 x 200 pts\n", page);
    }
    const auto info = luciole::parsePdfInfo(text);
    TEST_CHECK(info && info->pages == 2100);
    TEST_CHECK(info->shapes.size() == luciole::kMaxPdfPages);
  }

  void aRealDocumentGivesItsShapes(const luciole::test::TempFolder& folder) {
    const auto source = write(
        folder, "mixed.pdf",
        luciole::test::pdf::document(
            {{.width = 200, .height = 300, .rgb = {255, 0, 0}},
             {.width = 300, .height = 200, .rgb = {0, 255, 0}},
             {.width = 100, .height = 100, .rgb = {0, 0, 255}}}
        )
    );
    const auto info = luciole::readPdfInfo(source, luciole::CancelToken{});
    TEST_CHECK(info.has_value());
    TEST_CHECK(info->pages == 3 && info->shapes.size() == 3);
    TEST_CHECK(info->shapes[1].width == 300 && info->shapes[1].height == 200);
    TEST_CHECK(info->pageSize == "200 x 300 pts");
  }

  void aLockedDocumentSaysSo(const luciole::test::TempFolder& folder) {
    const auto info = luciole::readPdfInfo(write(folder, "locked.pdf", luciole::test::pdf::locked()), {});
    TEST_CHECK(!info.has_value() && info.error() == PdfFailure::Encrypted);
  }

  void aDamagedDocumentIsUnreadable(const luciole::test::TempFolder& folder) {
    const auto info = luciole::readPdfInfo(write(folder, "cut.pdf", luciole::test::pdf::damaged()), {});
    TEST_CHECK(!info.has_value() && info.error() == PdfFailure::Unreadable);
    const auto missing = luciole::readPdfInfo({.path = (folder.path() / "none.pdf").string()}, {});
    TEST_CHECK(!missing.has_value() && missing.error() == PdfFailure::Unreadable);
  }

  void aLargeDocumentAndAChangedOneAreRefused(const luciole::test::TempFolder& folder) {
    auto source = write(folder, "big.pdf", luciole::test::pdf::plain(2));
    source.maxBytes = 100;
    const auto big = luciole::readPdfInfo(source, {});
    TEST_CHECK(!big.has_value() && big.error() == PdfFailure::TooLarge);
    auto changed = write(folder, "moved.pdf", luciole::test::pdf::plain(2));
    changed.size = *changed.size + 1;
    const auto moved = luciole::readPdfInfo(changed, {});
    TEST_CHECK(!moved.has_value() && moved.error() == PdfFailure::Changed);
    const auto page = luciole::renderPdfPage(changed, 1, 100, {});
    TEST_CHECK(!page.has_value() && page.error() == PdfFailure::Changed);
  }

  void aCancelledReadDoesNotRun(const luciole::test::TempFolder& folder) {
    const auto source = write(folder, "cancel.pdf", luciole::test::pdf::plain(2));
    const luciole::CancelToken token;
    token.cancel();
    TEST_CHECK(luciole::readPdfInfo(source, token).error() == PdfFailure::Cancelled);
    TEST_CHECK(luciole::renderPdfPage(source, 1, 100, token).error() == PdfFailure::Cancelled);
  }

  // A helper that runs out of time says so, not that the file is damaged.
  void aRenderThatRunsOutOfTimeIsTold(const luciole::test::TempFolder& folder) {
    const auto source = write(folder, "slow.pdf", luciole::test::pdf::plain(2));
    std::expected<luciole::PdfInfo, PdfFailure> info = std::unexpected(PdfFailure::Cancelled);
    std::expected<LoadedImageFile, PdfFailure> page = std::unexpected(PdfFailure::Cancelled);
    std::expected<LoadedImageFile, PdfFailure> tile = std::unexpected(PdfFailure::Cancelled);
    {
      const luciole::test::SlowPdfTools slow({"pdfinfo", "pdftoppm"}, 300);
      info = luciole::readPdfInfo(source, {});
      page = luciole::renderPdfPage(source, 1, 100, {});
      tile = luciole::renderPdfTile(source, 1, 5000, {.x = 0, .y = 0, .width = 100, .height = 100}, {});
    }
    TEST_CHECK(!info.has_value() && info.error() == PdfFailure::TimedOut);
    TEST_CHECK(!page.has_value() && page.error() == PdfFailure::TimedOut);
    TEST_CHECK(!tile.has_value() && tile.error() == PdfFailure::TimedOut);
  }

  // The pixel at the middle of a rendered page, as red, green and blue.
  std::array<int, 3> middle(const LoadedImageFile& image) {
    const auto at = (static_cast<std::size_t>(image.height / 2) * static_cast<std::size_t>(image.width)
                     + static_cast<std::size_t>(image.width / 2))
        * 4;
    return {image.rgba[at], image.rgba[at + 1], image.rgba[at + 2]};
  }

  void eachPageIsRenderedAloneAtTheSideAsked(const luciole::test::TempFolder& folder) {
    const auto source = write(
        folder, "colors.pdf",
        luciole::test::pdf::document(
            {{.width = 200, .height = 300, .rgb = {255, 0, 0}},
             {.width = 300, .height = 200, .rgb = {0, 255, 0}},
             {.width = 100, .height = 100, .rgb = {0, 0, 255}}}
        )
    );
    const auto second = luciole::renderPdfPage(source, 2, 90, {});
    TEST_CHECK(second.has_value());
    // 300 by 200 points at 90 pixels across: 60 high, which the renderer rounds up to 61.
    TEST_CHECK(second->width == 90 && second->height >= 60 && second->height <= 61);
    TEST_CHECK((middle(*second) == std::array{0, 255, 0}));
    const auto third = luciole::renderPdfPage(source, 3, 50, {});
    TEST_CHECK(third && third->width == 50 && third->height == 50 && (middle(*third) == std::array{0, 0, 255}));
    const auto first = luciole::renderPdfPage(source, 1, 300, {});
    TEST_CHECK(first && first->width == 200 && first->height == 300 && (middle(*first) == std::array{255, 0, 0}));
  }

  void aPageThatIsNotThereFails(const luciole::test::TempFolder& folder) {
    const auto source = write(folder, "two.pdf", luciole::test::pdf::plain(2));
    TEST_CHECK(luciole::renderPdfPage(source, 3, 100, {}).error() == PdfFailure::Unreadable);
    TEST_CHECK(luciole::renderPdfPage(source, 0, 100, {}).error() == PdfFailure::Unreadable);
    TEST_CHECK(luciole::renderPdfPage(source, 1, 0, {}).error() == PdfFailure::Unreadable);
    TEST_CHECK(luciole::renderPdfPage(source, 1, luciole::kMaxPdfPageSide + 1, {}).error() == PdfFailure::Unreadable);
  }

  // The renderer rounds the other side of a square 6000 point page at 1,792 pixels up to 1,793: the page still comes.
  void aPageTheRendererRoundsUpStillComes(const luciole::test::TempFolder& folder) {
    const auto source = write(
        folder, "round.pdf", luciole::test::pdf::document({{.width = 6000, .height = 6000, .rgb = {200, 40, 40}}})
    );
    for (const int side : {1792, 1800}) {
      const auto page = luciole::renderPdfPage(source, 1, side, {});
      TEST_CHECK(page.has_value());
      TEST_CHECK(page && page->height >= side && page->height <= side + 2 && page->width <= side + 2);
    }
  }

  void aLongDocumentKeepsItsRealCountAndLaysOutTheFirstPages(const luciole::test::TempFolder& folder) {
    const auto source = write(folder, "long.pdf", luciole::test::pdf::plain(2100));
    const auto info = luciole::readPdfInfo(source, {});
    TEST_CHECK(info && info->pages == 2100 && info->shapes.size() == luciole::kMaxPdfPages);
    const auto last = luciole::renderPdfPage(source, 2100, 40, {});
    TEST_CHECK(last.has_value());
  }

  // Pages as large as the preview asks for: 1,100 and 2,048 pixels on the longer side, with the right size and colors.
  void largePagesRenderAtTheSideAsked(const luciole::test::TempFolder& folder) {
    const auto source = write(
        folder, "large.pdf",
        luciole::test::pdf::document(
            {{.width = 200, .height = 300, .rgb = {255, 0, 0}}, {.width = 300, .height = 200, .rgb = {0, 255, 0}}}
        )
    );
    const auto mid = luciole::renderPdfPage(source, 1, 1100, {});
    TEST_CHECK(mid.has_value());
    TEST_CHECK(
        mid->height == 1100 && mid->width >= 733 && mid->width <= 734 && (middle(*mid) == std::array{255, 0, 0})
    );
    const auto top = luciole::renderPdfPage(source, 2, luciole::kMaxPdfPageSide, {});
    TEST_CHECK(top.has_value());
    TEST_CHECK(top->width == 2048 && top->height >= 1365 && top->height <= 1366);
    TEST_CHECK((middle(*top) == std::array{0, 255, 0}));
    // Near the far corner the page is still filled.
    const auto corner = ((static_cast<std::size_t>(top->height - 8) * static_cast<std::size_t>(top->width))
                         + static_cast<std::size_t>(top->width - 8))
        * 4;
    TEST_CHECK(top->rgba[corner] == 0 && top->rgba[corner + 1] == 255 && top->rgba[corner + 2] == 0);
  }

  bool sameRegion(const LoadedImageFile& tile, const LoadedImageFile& page, int x, int y) {
    for (int row = 0; row < tile.height; ++row) {
      for (int column = 0; column < tile.width; ++column) {
        for (int channel = 0; channel < 4; ++channel) {
          const auto at = [&](const LoadedImageFile& image, int px, int py) {
            return image.rgba
                [((static_cast<std::size_t>(py) * static_cast<std::size_t>(image.width)) + static_cast<std::size_t>(px))
                     * 4
                 + static_cast<std::size_t>(channel)];
          };
          if (at(tile, column, row) != at(page, x + column, y + row)) {
            return false;
          }
        }
      }
    }
    return true;
  }

  // poppler cuts a rectangle out of the page at the same scale pixel for pixel: a tile is the part of the whole page
  // rendered at that side, and a tile that reaches past the page is cut at its edge.
  void aTileIsTheSameRegionOfTheWholePage(const luciole::test::TempFolder& folder) {
    const auto source = write(folder, "ruled.pdf", luciole::test::pdf::ruled());
    const int side = luciole::kMaxPdfPageSide;
    const auto whole = luciole::renderPdfPage(source, 1, side, {});
    TEST_CHECK(whole.has_value());
    for (const auto& [x, y] : {std::pair{0, 0}, std::pair{512, 1024}, std::pair{333, 777}}) {
      const auto tile = luciole::renderPdfTile(source, 1, side, {.x = x, .y = y, .width = 512, .height = 512}, {});
      TEST_CHECK(tile.has_value());
      TEST_CHECK(tile->width == 512 && tile->height == 512);
      TEST_CHECK(sameRegion(*tile, *whole, x, y));
    }
    // The page is 1,448 wide at this side: the tile at 1,024 has what is left, 424 pixels.
    const auto edge = luciole::renderPdfTile(source, 1, side, {.x = 1024, .y = 1536, .width = 512, .height = 512}, {});
    TEST_CHECK(edge.has_value() && edge->width == whole->width - 1024 && edge->height == whole->height - 1536);
    TEST_CHECK(sameRegion(*edge, *whole, 1024, 1536));
  }

  // Past the cap of a whole page the same cut is what shows more pixels, with no render of the whole.
  void aTileComesFromAPageLargerThanAWholePageCanBe(const luciole::test::TempFolder& folder) {
    const auto source = write(folder, "ruled.pdf", luciole::test::pdf::ruled());
    const auto tile = luciole::renderPdfTile(source, 1, 6000, {.x = 2000, .y = 3000, .width = 512, .height = 512}, {});
    TEST_CHECK(tile.has_value() && tile->width == 512 && tile->height == 512);
    const auto far = luciole::renderPdfTile(
        source, 1, luciole::kMaxPdfTileScale, {.x = 9000, .y = 12000, .width = 512, .height = 512}, {}
    );
    TEST_CHECK(far.has_value() && far->width == 512 && far->height == 512);
  }

  // A rectangle that is not inside the page is not asked of poppler, which gives the whole page for it, and a size or
  // a rectangle out of bounds is refused.
  void tilesOutOfBoundsFail(const luciole::test::TempFolder& folder) {
    const auto source = write(folder, "ruled.pdf", luciole::test::pdf::ruled());
    const auto fails = [&](int side, luciole::PdfTileRect rect, std::size_t page = 1) {
      const auto tile = luciole::renderPdfTile(source, page, side, rect, {});
      return !tile && tile.error() == PdfFailure::Unreadable;
    };
    TEST_CHECK(fails(2048, {.x = 5000, .y = 100, .width = 512, .height = 512}));
    TEST_CHECK(fails(2048, {.x = -1, .y = 0, .width = 512, .height = 512}));
    TEST_CHECK(fails(2048, {.x = 0, .y = 0, .width = 0, .height = 512}));
    TEST_CHECK(fails(2048, {.x = 0, .y = 0, .width = 514, .height = 512}));
    TEST_CHECK(!fails(2048, {.x = 0, .y = 0, .width = 513, .height = 513}));
    TEST_CHECK(fails(luciole::kMaxPdfTileScale + 1, {.x = 0, .y = 0, .width = 512, .height = 512}));
    TEST_CHECK(fails(0, {.x = 0, .y = 0, .width = 512, .height = 512}));
    TEST_CHECK(fails(2048, {.x = 0, .y = 0, .width = 512, .height = 512}, 2));
    TEST_CHECK(fails(2048, {.x = 0, .y = 0, .width = 512, .height = 512}, 0));
    luciole::CancelToken cancelled;
    cancelled.cancel();
    const auto tile = luciole::renderPdfTile(source, 1, 2048, {.x = 0, .y = 0, .width = 512, .height = 512}, cancelled);
    TEST_CHECK(!tile && tile.error() == PdfFailure::Cancelled);
  }

  // A page of random pixels makes a PNG over 8 MiB at the largest side; it still comes.
  void aNoisyPageBeyondTheThumbnailCacheLimitComes(const luciole::test::TempFolder& folder) {
    const auto source = write(folder, "noisy.pdf", luciole::test::pdf::noisy(1448, 2048));
    const auto page = luciole::renderPdfPage(source, 1, luciole::kMaxPdfPageSide, {});
    TEST_CHECK(page.has_value());
    TEST_CHECK(page->height == 2048 && page->width >= 1447 && page->width <= 1449);
    TEST_CHECK(page->rgba.size() == static_cast<std::size_t>(page->width) * 2048U * 4U);
  }

  // A document encrypted with an empty user password opens and renders like any other.
  void anOwnerLockedDocumentOpens(const luciole::test::TempFolder& folder) {
    const auto source = write(folder, "owner.pdf", luciole::test::pdf::ownerLocked());
    const auto info = luciole::readPdfInfo(source, {});
    TEST_CHECK(info.has_value() && info->pages == 1);
    const auto page = luciole::renderPdfPage(source, 1, 200, {});
    TEST_CHECK(page.has_value() && (middle(*page) == std::array{255, 0, 0}));
  }

  // Direct children of this process, found through /proc by their parent.
  std::vector<int> childrenOfThisProcess() {
    std::vector<int> found;
    for (const auto& entry : fs::directory_iterator("/proc")) {
      const auto name = entry.path().filename().string();
      if (name.find_first_not_of("0123456789") != std::string::npos) {
        continue;
      }
      std::ifstream stat(entry.path() / "stat");
      std::string line;
      std::getline(stat, line);
      const auto close = line.rfind(')');
      if (close == std::string::npos || close + 4 > line.size()) {
        continue;
      }
      // After the name: a state letter, a space, the parent's id.
      const std::string_view rest = std::string_view(line).substr(close + 2);
      int parent = 0;
      if (rest[1] == ' '
          && std::from_chars(rest.data() + 2, rest.data() + rest.size(), parent).ec == std::errc{}
          && parent == ::getpid()
          && rest[0] != 'Z') {
        found.push_back(std::stoi(name));
      }
    }
    return found;
  }

  // A render cancelled while its helper runs stops the helper: no child of this process is left.
  void aCancelledRenderLeavesNoHelper(const luciole::test::TempFolder& folder) {
    const auto source = write(folder, "slow.pdf", luciole::test::pdf::noisy(3000, 4200));
    const luciole::CancelToken token;
    std::optional<std::expected<LoadedImageFile, PdfFailure>> result;
    std::thread worker([&] { result = luciole::renderPdfPage(source, 1, luciole::kMaxPdfPageSide, token); });
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
    while (childrenOfThisProcess().empty() && std::chrono::steady_clock::now() < deadline) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    TEST_CHECK(!childrenOfThisProcess().empty());
    token.cancel();
    worker.join();
    TEST_CHECK(result && !result->has_value() && result->error() == PdfFailure::Cancelled);
    const auto gone = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (!childrenOfThisProcess().empty() && std::chrono::steady_clock::now() < gone) {
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    TEST_CHECK(childrenOfThisProcess().empty());
  }

  // Text from a hostile or odd pdfinfo.
  void hostileInfoTextIsHandled() {
    using luciole::parsePdfInfo;
    // Sizes that are not finite or not usable refuse the text; huge ones are kept as they are.
    TEST_CHECK(!parsePdfInfo("Pages: 1\nPage 1 size: nan x 10 pts\n"));
    TEST_CHECK(!parsePdfInfo("Pages: 1\nPage 1 size: inf x 10 pts\n"));
    TEST_CHECK(!parsePdfInfo("Pages: 1\nPage 1 size: 10 x 0 pts\n"));
    const auto huge = parsePdfInfo("Pages: 1\nPage 1 size: 1e30 x 1e-30 pts\n");
    TEST_CHECK(!huge || (std::isfinite(huge->shapes[0].width) && std::isfinite(huge->shapes[0].height)));
    // A turn that is not a quarter turn leaves the shape; -90 is a quarter turn.
    auto turned = parsePdfInfo(
        "Pages: 2\nPage 1 size: 100 x 200 pts\nPage 1 rot: 45\nPage 2 size: 100 x 200 pts\nPage 2 rot: -90\n"
    );
    TEST_CHECK(turned && turned->shapes[0].width == 100 && turned->shapes[1].width == 200);
    // A page past the limit and a page 0 are ignored; pages out of order land where they belong.
    const auto stray = parsePdfInfo(
        "Pages: 2\nPage 5000 size: 7 x 7 pts\nPage 0 size: 7 x 7 pts\nPage 2 size: 30 x 40 pts\nPage 1 size: 10 x 20 "
        "pts\n"
    );
    TEST_CHECK(stray && stray->shapes.size() == 2 && stray->shapes[0].width == 10 && stray->shapes[1].width == 30);
    // The last count wins; a count that is not a number refuses.
    const auto repeated = parsePdfInfo("Pages: 9\nPages: 2\nPage 1 size: 10 x 20 pts\n");
    TEST_CHECK(repeated && repeated->pages == 2 && repeated->shapes.size() == 2);
    TEST_CHECK(!parsePdfInfo("Pages: 2\nPages: x\nPage 1 size: 10 x 20 pts\n"));
    // Pages without a size line take the one before; without the first, nothing.
    TEST_CHECK(!parsePdfInfo("Pages: 3\nPage 2 size: 10 x 20 pts\n"));
    const auto gaps = parsePdfInfo("Pages: 4\nPage 1 size: 10 x 20 pts\nPage 3 size: 30 x 40 pts\n");
    TEST_CHECK(gaps && gaps->shapes[1].width == 10 && gaps->shapes[2].width == 30 && gaps->shapes[3].width == 30);
    // A count past size_t refuses; a negative one too.
    TEST_CHECK(!parsePdfInfo("Pages: 99999999999999999999999\nPage 1 size: 1 x 1 pts\n"));
    TEST_CHECK(!parsePdfInfo("Pages: -3\nPage 1 size: 1 x 1 pts\n"));
    // Text as large as the output limit, mostly noise, parses in bounded time and keeps its answer.
    std::string big = "Pages: 2\nPage 1 size: 10 x 20 pts\n";
    while (big.size() < 1024U * 1024U) {
      big += "Page 7 rot: 0 junk junk junk junk junk junk junk junk\n";
    }
    const auto atLimit = parsePdfInfo(big);
    TEST_CHECK(atLimit && atLimit->pages == 2);
  }
} // namespace

int main() {
  const luciole::test::TempFolder folder("pdf-pages");
  theInfoTextIsParsedPageByPage();
  textWithoutPagesIsRefused();
  pagesWithoutAShapeTakeTheFirstOnes();
  aHugeCountKeepsOnlyTheShapesItCanLayOut();
  aRealDocumentGivesItsShapes(folder);
  aLockedDocumentSaysSo(folder);
  aDamagedDocumentIsUnreadable(folder);
  aLargeDocumentAndAChangedOneAreRefused(folder);
  aCancelledReadDoesNotRun(folder);
  aRenderThatRunsOutOfTimeIsTold(folder);
  eachPageIsRenderedAloneAtTheSideAsked(folder);
  aPageThatIsNotThereFails(folder);
  aPageTheRendererRoundsUpStillComes(folder);
  aLongDocumentKeepsItsRealCountAndLaysOutTheFirstPages(folder);
  largePagesRenderAtTheSideAsked(folder);
  aTileIsTheSameRegionOfTheWholePage(folder);
  aTileComesFromAPageLargerThanAWholePageCanBe(folder);
  tilesOutOfBoundsFail(folder);
  aNoisyPageBeyondTheThumbnailCacheLimitComes(folder);
  anOwnerLockedDocumentOpens(folder);
  aCancelledRenderLeavesNoHelper(folder);
  hostileInfoTextIsHandled();
  std::println("pdf-pages: all checks passed");
  return 0;
}
