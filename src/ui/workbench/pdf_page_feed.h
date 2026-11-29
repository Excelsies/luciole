#pragma once

#include "fs/cancel_token.h"
#include "thumbnails/pdf_pages.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <tuple>
#include <vector>

namespace luciole {
  // Renders the pages of one document a preview wants, and the tiles of its pages, a few at a time in the provider
  // process, off the main context. Nothing is queued: the owner states what it wants whenever that changes, and a job
  // for a page or a tile it stopped wanting is cancelled, so one scrolled past before its turn is never rendered. A
  // page and each tile of it are jobs of their own, and the renders at once are shared among them. Main context
  // only.
  class PdfPageFeed {
  public:
    // Renders at once, and wishes counted at once.
    static constexpr std::size_t kMostRendering = 2;
    static constexpr std::size_t kMostWished = 64;

    struct Wish {
      std::size_t page = 0; // from 0
      // The longer side in pixels of the page as rendered: 1 to kMaxPdfPageSide for a whole page, 1 to
      // kMaxPdfTileScale for the page a tile is cut from.
      int side = 0;
      // The part of that page to render; none for the whole page.
      std::optional<PdfTileRect> tile = std::nullopt;
      bool operator==(const Wish&) const = default;
    };
    struct Arrived {
      std::size_t page = 0;
      int side = 0;
      std::optional<PdfTileRect> tile = std::nullopt;
      std::expected<LoadedImageFile, PdfFailure> image;
    };

    // `arrived` runs, on the main context, when a page has come, so the owner can take it.
    PdfPageFeed(PdfSource source, std::function<void()> arrived);
    ~PdfPageFeed();
    PdfPageFeed(const PdfPageFeed&) = delete;
    PdfPageFeed& operator=(const PdfPageFeed&) = delete;
    PdfPageFeed(PdfPageFeed&&) = delete;
    PdfPageFeed& operator=(PdfPageFeed&&) = delete;

    // What is wanted now, most wanted first; wishes past kMostWished are ignored. A job for another page, side or
    // tile is cancelled. The first wishes without a job start, while fewer than kMostRendering run.
    void want(const std::vector<Wish>& wishes);
    // The pages that came since the last call.
    std::vector<Arrived> take();
    std::size_t rendering() const noexcept { return m_running.size(); }
    // Renders started since construction, cancelled ones included.
    std::uint64_t started() const noexcept { return m_serial; }

  private:
    // A job is the page and the corner of its tile, or -1 -1 for the whole page.
    using Key = std::tuple<std::size_t, int, int>;
    static Key keyOf(const Wish& wish);
    struct Job {
      CancelToken token;
      Wish wish;
      std::uint64_t serial = 0;
    };
    void start(const Wish& wish);
    void arrive(const Key& key, std::uint64_t serial, Arrived result);

    PdfSource m_source;
    std::function<void()> m_arrived;
    std::map<Key, Job> m_running;
    std::vector<Arrived> m_done;
    std::uint64_t m_serial = 0;
    std::shared_ptr<int> m_lifetime = std::make_shared<int>(0);
  };
} // namespace luciole
