#include "ui/workbench/pdf_page_feed.h"

#include "fs/background_job.h"

#include <algorithm>
#include <utility>

namespace luciole {
  PdfPageFeed::PdfPageFeed(PdfSource source, std::function<void()> arrived)
      : m_source(std::move(source)), m_arrived(std::move(arrived)) {}

  PdfPageFeed::~PdfPageFeed() {
    for (const auto& [page, job] : m_running) {
      job.token.cancel();
    }
  }

  void PdfPageFeed::want(const std::vector<Wish>& wishes) {
    const auto count = std::min(wishes.size(), kMostWished);
    const auto wished = [&](std::size_t page, int side) {
      return std::any_of(wishes.begin(), wishes.begin() + static_cast<std::ptrdiff_t>(count), [&](const Wish& wish) {
        return wish.page == page && wish.side == side;
      });
    };
    // Bounded by kMostRendering.
    for (auto job = m_running.begin(); job != m_running.end();) {
      if (wished(job->first, job->second.side)) {
        ++job;
      } else {
        job->second.token.cancel();
        job = m_running.erase(job);
      }
    }
    // Bounded by kMostWished.
    for (std::size_t i = 0; i < count && m_running.size() < kMostRendering; ++i) {
      if (!m_running.contains(wishes[i].page)) {
        start(wishes[i]);
      }
    }
  }

  void PdfPageFeed::start(const Wish& wish) {
    auto& job = m_running[wish.page];
    job = {.token = CancelToken{}, .side = wish.side, .serial = ++m_serial};
    runJob<std::expected<LoadedImageFile, PdfFailure>>(
        job.token,
        [source = m_source, wish, token = job.token] { return renderPdfPage(source, wish.page + 1, wish.side, token); },
        [this, alive = std::weak_ptr<int>(m_lifetime), wish,
         serial = job.serial](JobResult<std::expected<LoadedImageFile, PdfFailure>> result) {
          if (alive.expired()) {
            return;
          }
          arrive(
              wish.page, serial,
              {.page = wish.page,
               .side = wish.side,
               .image = result ? std::move(*result) : std::unexpected(PdfFailure::Unreadable)}
          );
        }
    );
  }

  void PdfPageFeed::arrive(std::size_t page, std::uint64_t serial, Arrived result) {
    const auto job = m_running.find(page);
    if (job == m_running.end() || job->second.serial != serial) {
      return; // cancelled, or asked for again since
    }
    m_running.erase(job);
    m_done.push_back(std::move(result));
    if (m_arrived) {
      m_arrived();
    }
  }

  std::vector<PdfPageFeed::Arrived> PdfPageFeed::take() { return std::exchange(m_done, {}); }
} // namespace luciole
