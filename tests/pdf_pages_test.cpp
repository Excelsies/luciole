#include "fs/cancel_token.h"
#include "pdf_fixture.h"
#include "temp_folder.h"
#include "test_check.h"
#include "thumbnails/pdf_pages.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <print>
#include <string>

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

  void aLongDocumentKeepsItsRealCountAndLaysOutTheFirstPages(const luciole::test::TempFolder& folder) {
    const auto source = write(folder, "long.pdf", luciole::test::pdf::plain(2100));
    const auto info = luciole::readPdfInfo(source, {});
    TEST_CHECK(info && info->pages == 2100 && info->shapes.size() == luciole::kMaxPdfPages);
    const auto last = luciole::renderPdfPage(source, 2100, 40, {});
    TEST_CHECK(last.has_value());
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
  eachPageIsRenderedAloneAtTheSideAsked(folder);
  aPageThatIsNotThereFails(folder);
  aLongDocumentKeepsItsRealCountAndLaysOutTheFirstPages(folder);
  std::println("pdf-pages: all checks passed");
  return 0;
}
