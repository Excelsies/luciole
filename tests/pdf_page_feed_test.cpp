#include "pdf_fixture.h"
#include "temp_folder.h"
#include "test_check.h"
#include "ui/workbench/pdf_page_feed.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <glib.h>
#include <print>
#include <string>
#include <thread>
#include <vector>

// The renders of a PDF's pages as a preview wants them: two at a time, in the provider process, the pages no longer
// wanted cancelled before they come. Every file is a real PDF.
namespace {
  namespace fs = std::filesystem;
  using luciole::PdfPageFeed;
  using Clock = std::chrono::steady_clock;

  struct Rig {
    std::size_t notices = 0;
    PdfPageFeed feed;
    std::vector<PdfPageFeed::Arrived> got;

    explicit Rig(luciole::PdfSource source) : feed(std::move(source), [this] { ++notices; }) {}

    // Runs the main context for `span`, taking what arrives.
    void run(std::chrono::milliseconds span) {
      const auto end = Clock::now() + span;
      while (Clock::now() < end) {
        while (g_main_context_iteration(nullptr, FALSE) != FALSE) {
        }
        for (auto& arrived : feed.take()) {
          got.push_back(std::move(arrived));
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
      }
    }
    // Runs until `count` pages have arrived; fails after ten seconds.
    void until(std::size_t count) {
      const auto deadline = Clock::now() + std::chrono::seconds(10);
      while (got.size() < count) {
        TEST_CHECK(Clock::now() < deadline);
        run(std::chrono::milliseconds(5));
      }
    }
    // Wishes for `all` again and again, as a view does, leaving out the pages that came, until every one has.
    void fill(const std::vector<PdfPageFeed::Wish>& all) {
      const auto deadline = Clock::now() + std::chrono::seconds(10);
      for (;;) {
        std::vector<PdfPageFeed::Wish> unmet;
        for (const auto& wish : all) {
          if (!has(wish)) {
            unmet.push_back(wish);
          }
        }
        if (unmet.empty()) {
          return;
        }
        TEST_CHECK(Clock::now() < deadline);
        feed.want(unmet);
        run(std::chrono::milliseconds(5));
      }
    }
    bool has(std::size_t page) const {
      for (const auto& arrived : got) {
        if (arrived.page == page) {
          return true;
        }
      }
      return false;
    }
    bool has(const PdfPageFeed::Wish& wish) const {
      for (const auto& arrived : got) {
        if (arrived.page == wish.page && arrived.side == wish.side && arrived.tile == wish.tile) {
          return true;
        }
      }
      return false;
    }
  };

  luciole::PdfSource write(const luciole::test::TempFolder& folder, const std::string& name, std::size_t pages) {
    const auto path = folder.path() / name;
    std::ofstream(path, std::ios::binary) << luciole::test::pdf::plain(pages);
    return {.path = path.string(), .size = fs::file_size(path), .modified = std::nullopt};
  }

  // Three wishes start two renders; the third starts when one has been taken.
  void atMostTwoRenderAtOnce(const luciole::test::TempFolder& folder) {
    Rig rig(write(folder, "two.pdf", 6));
    rig.feed.want({{.page = 0, .side = 200}, {.page = 1, .side = 200}, {.page = 2, .side = 200}});
    TEST_CHECK(rig.feed.rendering() == PdfPageFeed::kMostRendering);
    rig.until(1);
    TEST_CHECK(rig.notices >= 1);
    // The wishes are stated again without the page that came, and the next one starts.
    rig.fill({{.page = 0, .side = 200}, {.page = 1, .side = 200}, {.page = 2, .side = 200}});
    TEST_CHECK(rig.has(0) && rig.has(1) && rig.has(2) && rig.got.size() == 3);
    for (const auto& arrived : rig.got) {
      TEST_CHECK(arrived.image.has_value() && arrived.side == 200 && arrived.image->width > 0);
      // A4 at 200 pixels on the long side: 200 high and about 141 wide.
      TEST_CHECK(arrived.image->height == 200 && arrived.image->width >= 140 && arrived.image->width <= 142);
    }
    TEST_CHECK(rig.feed.rendering() == 0);
  }

  // A page no longer wished is cancelled and never arrives; the same page at another side is another job.
  void aPageNotWishedAnyMoreNeverArrives(const luciole::test::TempFolder& folder) {
    Rig rig(write(folder, "drop.pdf", 40));
    rig.feed.want({{.page = 30, .side = 1024}, {.page = 31, .side = 1024}});
    TEST_CHECK(rig.feed.rendering() == 2);
    rig.feed.want({});
    TEST_CHECK(rig.feed.rendering() == 0);
    rig.run(std::chrono::milliseconds(600));
    TEST_CHECK(rig.got.empty());
    rig.feed.want({{.page = 5, .side = 100}});
    rig.feed.want({{.page = 5, .side = 300}});
    TEST_CHECK(rig.feed.rendering() == 1);
    rig.until(1);
    TEST_CHECK(rig.got.front().side == 300 && rig.got.front().image && rig.got.front().image->width > 100);
    rig.run(std::chrono::milliseconds(300));
    TEST_CHECK(rig.got.size() == 1);
  }

  // Only the first kMostWished wishes count: with them all for one page, the page after them starts nothing.
  void wishesPastTheLimitAreIgnored(const luciole::test::TempFolder& folder) {
    Rig rig(write(folder, "many.pdf", 40));
    std::vector<PdfPageFeed::Wish> wishes(PdfPageFeed::kMostWished, PdfPageFeed::Wish{.page = 0, .side = 64});
    wishes.push_back({.page = 5, .side = 64});
    rig.feed.want(wishes);
    TEST_CHECK(rig.feed.rendering() == 1);
    wishes.insert(wishes.begin(), {.page = 5, .side = 64});
    rig.feed.want(wishes);
    TEST_CHECK(rig.feed.rendering() == 2);
  }

  luciole::PdfSource writeRuled(const luciole::test::TempFolder& folder) {
    const auto path = folder.path() / "ruled.pdf";
    std::ofstream(path, std::ios::binary) << luciole::test::pdf::ruled();
    return {.path = path.string(), .size = fs::file_size(path), .modified = std::nullopt};
  }

  // A tile is a job of its own, beside the whole page and the other tiles of its page, and the two renders at once
  // are shared among all of them.
  void tilesShareTheTwoRenders(const luciole::test::TempFolder& folder) {
    Rig rig(writeRuled(folder));
    const std::vector<PdfPageFeed::Wish> wishes{
        {.page = 0, .side = 2048},
        {.page = 0, .side = 6000, .tile = luciole::PdfTileRect{.x = 0, .y = 0, .width = 512, .height = 512}},
        {.page = 0, .side = 6000, .tile = luciole::PdfTileRect{.x = 512, .y = 0, .width = 512, .height = 512}},
    };
    rig.feed.want(wishes);
    TEST_CHECK(rig.feed.rendering() == PdfPageFeed::kMostRendering);
    rig.fill(wishes);
    TEST_CHECK(rig.got.size() == 3);
    for (const auto& arrived : rig.got) {
      TEST_CHECK(arrived.image.has_value());
      if (arrived.tile) {
        TEST_CHECK(arrived.side == 6000 && arrived.image->width == 512 && arrived.image->height == 512);
      } else {
        TEST_CHECK(arrived.side == 2048 && arrived.image->height == 2048);
      }
    }
    TEST_CHECK(rig.feed.rendering() == 0);
  }

  // A tile wished at another scale, or no longer wished, is cancelled and never arrives.
  void aStaleTileNeverArrives(const luciole::test::TempFolder& folder) {
    Rig rig(writeRuled(folder));
    const luciole::PdfTileRect rect{.x = 1024, .y = 1024, .width = 512, .height = 512};
    rig.feed.want({{.page = 0, .side = 12000, .tile = rect}});
    rig.feed.want({{.page = 0, .side = 13000, .tile = rect}});
    TEST_CHECK(rig.feed.rendering() == 1);
    rig.feed.want(
        {{.page = 0, .side = 13000, .tile = luciole::PdfTileRect{.x = 0, .y = 0, .width = 512, .height = 512}}}
    );
    TEST_CHECK(rig.feed.rendering() == 1);
    rig.feed.want({});
    TEST_CHECK(rig.feed.rendering() == 0);
    rig.run(std::chrono::milliseconds(800));
    TEST_CHECK(rig.got.empty());
    // A tile that fails arrives as an error and leaves the other jobs alone.
    rig.feed.want({{.page = 0, .side = luciole::kMaxPdfTileScale + 1, .tile = rect}, {.page = 0, .side = 100}});
    rig.until(2);
    TEST_CHECK(rig.got.size() == 2);
    for (const auto& arrived : rig.got) {
      TEST_CHECK(arrived.tile.has_value() != arrived.image.has_value());
    }
  }

  // A file that is gone says so for its page; a page that fails does not stop the others.
  void aFailureArrivesAsAnError(const luciole::test::TempFolder& folder) {
    const auto source = write(folder, "gone.pdf", 3);
    Rig rig(source);
    fs::remove(source.path);
    rig.feed.want({{.page = 0, .side = 100}});
    rig.until(1);
    TEST_CHECK(!rig.got.front().image.has_value() && rig.got.front().image.error() == luciole::PdfFailure::Unreadable);
  }

  // A feed destroyed with renders in flight stops them and never calls back.
  void aDestroyedFeedStaysSilent(const luciole::test::TempFolder& folder) {
    std::size_t notices = 0;
    {
      PdfPageFeed feed(write(folder, "end.pdf", 20), [&notices] { ++notices; });
      feed.want({{.page = 10, .side = 1024}, {.page = 11, .side = 1024}});
    }
    for (int i = 0; i < 100; ++i) {
      while (g_main_context_iteration(nullptr, FALSE) != FALSE) {
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    TEST_CHECK(notices == 0);
  }
} // namespace

int main() {
  const luciole::test::TempFolder folder("pdf-page-feed");
  atMostTwoRenderAtOnce(folder);
  aPageNotWishedAnyMoreNeverArrives(folder);
  wishesPastTheLimitAreIgnored(folder);
  tilesShareTheTwoRenders(folder);
  aStaleTileNeverArrives(folder);
  aFailureArrivesAsAnError(folder);
  aDestroyedFeedStaysSilent(folder);
  std::println("pdf-page-feed: all checks passed");
  return 0;
}
