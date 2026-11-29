#pragma once

#include "fs/cancel_token.h"
#include "thumbnails/pdf_pages.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <unordered_map>
#include <vector>

namespace luciole {
  // Renders the pages of one document a preview wants, a few at a time in the provider process, off the main
  // context. Nothing is queued: the owner states the pages it wants whenever that changes, and a job for a page it
  // stopped wanting is cancelled, so a page scrolled past before its turn is never rendered. Main context only.
  class PdfPageFeed {
  public:
    // Pages rendering at once, and pages wished for at once.
    static constexpr std::size_t kMostRendering = 2;
    static constexpr std::size_t kMostWished = 16;

    struct Wish {
      std::size_t page = 0; // from 0
      int side = 0;         // the longer side in pixels, 1 to kMaxPdfPageSide
    };
    struct Arrived {
      std::size_t page = 0;
      int side = 0;
      std::expected<LoadedImageFile, PdfFailure> image;
    };

    // `arrived` runs, on the main context, when a page has come, so the owner can take it.
    PdfPageFeed(PdfSource source, std::function<void()> arrived);
    ~PdfPageFeed();
    PdfPageFeed(const PdfPageFeed&) = delete;
    PdfPageFeed& operator=(const PdfPageFeed&) = delete;
    PdfPageFeed(PdfPageFeed&&) = delete;
    PdfPageFeed& operator=(PdfPageFeed&&) = delete;

    // The pages wanted now, most wanted first; those past kMostWished are ignored. A job for another page or another
    // side is cancelled. The first wishes without a job start, while fewer than kMostRendering run.
    void want(const std::vector<Wish>& wishes);
    // The pages that came since the last call.
    std::vector<Arrived> take();
    std::size_t rendering() const noexcept { return m_running.size(); }
    // Renders started since construction, cancelled ones included.
    std::uint64_t started() const noexcept { return m_serial; }

  private:
    struct Job {
      CancelToken token;
      int side = 0;
      std::uint64_t serial = 0;
    };
    void start(const Wish& wish);
    void arrive(std::size_t page, std::uint64_t serial, Arrived result);

    PdfSource m_source;
    std::function<void()> m_arrived;
    std::unordered_map<std::size_t, Job> m_running;
    std::vector<Arrived> m_done;
    std::uint64_t m_serial = 0;
    std::shared_ptr<int> m_lifetime = std::make_shared<int>(0);
  };
} // namespace luciole
