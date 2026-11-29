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

  PdfPageFeed::Key PdfPageFeed::keyOf(const Wish& wish) {
    return {wish.page, wish.tile ? wish.tile->x : -1, wish.tile ? wish.tile->y : -1};
  }

  void PdfPageFeed::want(const std::vector<Wish>& wishes) {
    const auto count = std::min(wishes.size(), kMostWished);
    const auto wished = [&](const Wish& job) {
      return std::any_of(wishes.begin(), wishes.begin() + static_cast<std::ptrdiff_t>(count), [&](const Wish& wish) {
        return wish == job;
      });
    };
    // Bounded by kMostRendering.
    for (auto job = m_running.begin(); job != m_running.end();) {
      if (wished(job->second.wish)) {
        ++job;
      } else {
        job->second.token.cancel();
        job = m_running.erase(job);
      }
    }
    // Bounded by kMostWished.
    for (std::size_t i = 0; i < count && m_running.size() < kMostRendering; ++i) {
      if (!m_running.contains(keyOf(wishes[i]))) {
        start(wishes[i]);
      }
    }
  }

  void PdfPageFeed::start(const Wish& wish) {
    const auto key = keyOf(wish);
    auto& job = m_running[key];
    job = {.token = CancelToken{}, .wish = wish, .serial = ++m_serial};
    using Render = std::expected<LoadedImageFile, PdfFailure>;
    runJob<Render>(
        job.token,
        [source = m_source, wish, token = job.token]() -> Render {
          return wish.tile ? renderPdfTile(source, wish.page + 1, wish.side, *wish.tile, token)
                           : renderPdfPage(source, wish.page + 1, wish.side, token);
        },
        [this, alive = std::weak_ptr<int>(m_lifetime), wish, key, serial = job.serial](JobResult<Render> result) {
          if (alive.expired()) {
            return;
          }
          arrive(
              key, serial,
              {.page = wish.page,
               .side = wish.side,
               .tile = wish.tile,
               .image = result ? std::move(*result) : std::unexpected(PdfFailure::Unreadable)}
          );
        }
    );
  }

  void PdfPageFeed::arrive(const Key& key, std::uint64_t serial, Arrived result) {
    const auto job = m_running.find(key);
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
