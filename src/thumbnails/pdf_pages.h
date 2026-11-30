#pragma once

#include "fs/cancel_token.h"
#include "model/thumbnail_options.h"
#include "render/core/image_decoder.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace luciole {
  // Pages of one document the Workbench preview lays out; a longer document shows its first pages.
  inline constexpr std::size_t kMaxPdfPages = 2000;
  // The longest side of one rendered page, in pixels. A page that needs more is scaled up from this.
  inline constexpr int kMaxPdfPageSide = kMaxPreviewImageSide;

  // The step of the grid a page is cut into tiles on, in pixels, and the pixels a tile reaches into the next on its
  // right and below: the picture of a tile has soft edges, so the next tile's edge is drawn over the same pixels
  // and no seam shows. And the longest side of the page a tile may be cut from: the page rendered at that side is
  // never made whole.
  inline constexpr int kPdfTileSide = 512;
  inline constexpr int kPdfTileOverlap = 1;
  inline constexpr int kMaxPdfTileScale = 16384;

  // A page's size in points as it is shown, a rotated page on its side.
  struct PdfShape {
    float width = 0;
    float height = 0;
  };

  struct PdfInfo {
    std::size_t pages = 0;        // as the document states
    std::vector<PdfShape> shapes; // the first min(pages, kMaxPdfPages) pages
    std::string pageSize;         // the first page's size in pdfinfo's words, such as "595 x 842 pts (A4)"
  };

  // The shapes and the count in pdfinfo's text for a run with -f 1 -l kMaxPdfPages. A page whose line is missing takes
  // the shape of the last one before it. Without a count or a first shape, or with a size that is not positive and
  // finite, there is no answer.
  std::optional<PdfInfo> parsePdfInfo(std::string_view text);

  enum class PdfFailure : std::uint8_t {
    Unreadable, // damaged, not a PDF, or a page that is not there
    Encrypted,  // it asks for a password
    TooLarge,   // past the preview size limit
    TimedOut,   // the renderer used up its time or processor limit, which says nothing of the file
    Changed,    // the file is not the one listed any more
    Cancelled,
  };

  // The file to read, and what the listing said of it.
  struct PdfSource {
    std::string path;
    std::optional<std::uint64_t> size = std::nullopt;     // bytes; a file of another size has changed
    std::optional<std::uint64_t> modified = std::nullopt; // seconds since the epoch
    std::uint64_t maxBytes = 64ULL * 1024 * 1024;
  };

  // Both run in the resource-limited provider process (pdfinfo, pdftoppm) and block, so they belong on a worker
  // thread. A cancelled `token` stops the helper.
  std::expected<PdfInfo, PdfFailure> readPdfInfo(const PdfSource& source, const CancelToken& token);
  // Page `page`, counted from 1, scaled so its longer side is `side` pixels, `side` from 1 to kMaxPdfPageSide.
  std::expected<LoadedImageFile, PdfFailure>
  renderPdfPage(const PdfSource& source, std::size_t page, int side, const CancelToken& token);

  // A rectangle of a page's pixels, from its top left corner, at most kPdfTileSide + kPdfTileOverlap on a side.
  struct PdfTileRect {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    bool operator==(const PdfTileRect&) const = default;
  };
  // The part `rect` of page `page`, counted from 1, as it would be if it were rendered whole with its longer side
  // `side` pixels, `side` from 1 to kMaxPdfTileScale: the same pixels, cut out by the renderer, so the memory is the
  // tile's. A rectangle that reaches past the page's right or bottom edge is cut there; one that starts outside the
  // page is refused, as the renderer would give the whole page for it. Blocking, as renderPdfPage.
  std::expected<LoadedImageFile, PdfFailure>
  renderPdfTile(const PdfSource& source, std::size_t page, int side, const PdfTileRect& rect, const CancelToken& token);
} // namespace luciole
