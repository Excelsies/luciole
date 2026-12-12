#include "browser/live_reach.h"
#include "browser/lookahead_columns.h"
#include "browser/workbench_model.h"
#include "event_loop/glib_poll_source.h"
#include "temp_folder.h"
#include "test_check.h"

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <glib.h>
#include <poll.h>
#include <print>
#include <string>
#include <vector>

// A settled Workbench model does no work at rest: no timer or source is pending in the main context, no walk is
// queued or running, and the picture does not change. The two trees are the shapes the walker finds hardest: one
// folder of many files and many small folders.
namespace {
  namespace fs = std::filesystem;
  using luciole::Location;
  using luciole::MeasureCache;
  using luciole::SubtreeMeasureService;
  using luciole::WorkbenchModel;

  constexpr int kQuietIterations = 50;
  constexpr int kFlatFiles = 5000;
  constexpr int kManyFolders = 2000;
  constexpr int kFilesInFolder = 5;
  constexpr int kTesterFolders = 600;

  class Pump {
  public:
    void until(const std::function<bool()>& done) {
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
      while (!done()) {
        TEST_CHECK(std::chrono::steady_clock::now() < deadline);
        once();
      }
    }
    void once() {
      std::vector<pollfd> fds;
      const auto start = m_source.addPollFds(fds);
      const int requested = m_source.pollTimeoutMs();
      TEST_CHECK(::poll(fds.data(), fds.size(), requested < 0 ? 5 : std::min(requested, 5)) >= 0);
      m_source.dispatch(fds, start);
    }
    // No timer is armed and no source is ready: the context would sleep until a file descriptor wakes it.
    bool timerFree() {
      std::vector<pollfd> fds;
      (void)m_source.addPollFds(fds);
      return m_source.pollTimeoutMs() < 0;
    }

  private:
    GlibPollSource m_source;
  };

  bool idle(const SubtreeMeasureService& service) {
    const auto status = service.status();
    return status.queued + status.running == 0;
  }

  void writeFiles(const fs::path& folder, int count) {
    fs::create_directories(folder);
    for (int i = 0; i < count; ++i) {
      std::ofstream(folder / std::format("f{:04}", i)) << "x";
    }
  }

  // What the page asks of its listing besides the Workbench: polling as the page switches it on, and the Size and Items
  // cells of every row, as the list's columns do.
  struct Page {
    bool polling = false;
    bool cells = false;
  };

  void checkRest(const fs::path& root, const std::string& column, Page page = {}) {
    SubtreeMeasureService service({});
    MeasureCache cache(service);
    WorkbenchModel model(cache, {.ancestorLevels = 2});
    Pump pump;
    // The page's side of the Workbench: its listing, the columns ahead and the reach between them, all live.
    luciole::BrowserController browser({}, false, true);
    browser.setFolderSizeEnabled(page.cells);
    luciole::LookaheadColumns columns({}, false, true);
    luciole::LiveReach reach(browser);
    reach.attach({.model = &model, .cache = &cache, .columns = &columns});
    reach.setLive(true, false);
    browser.setUpdatesDeferred(false);
    browser.setPollingActive(page.polling);
    browser.open(Location::fromPath(root.native()));
    columns.follow(
        {.target = luciole::WorkbenchEntry{
             .location = Location::fromPath((column.empty() ? root : root / column).native()), .folder = true
         }}
    );
    model.setLocation(Location::fromPath(root.native()));
    TEST_CHECK(model.measuring());
    // A quiet run: nothing is measuring, no walk is queued, no timer is armed, and no dispatch happens.
    int quiet = 0;
    const auto cellsPending = [&] {
      bool pending = false;
      for (const auto id : browser.model().rows()) {
        if (page.cells) {
          browser.requestFolderSize(id);
          browser.requestFolderItems(id);
        }
        const auto* entry = browser.model().knownEntry(id);
        pending = pending
            || (page.cells
                && entry != nullptr
                && entry->type == luciole::FileType::Directory
                && (browser.folderItems(id) == nullptr || browser.folderSize(id) == nullptr));
      }
      return pending;
    };
    pump.until([&] {
      const bool still = !model.snapshot()
          || browser.model().snapshot().status != luciole::DirectoryStatus::Ready
          || cellsPending()
          || model.measuring()
          || !idle(service)
          || !pump.timerFree()
          || g_main_context_pending(nullptr) != FALSE;
      quiet = still ? 0 : quiet + 1;
      return quiet >= kQuietIterations;
    });
    TEST_CHECK(!reach.pending() && !reach.armed());
    const auto serial = model.serial();
    const auto tables = cache.tables();
    for (int i = 0; i < kQuietIterations; ++i) {
      pump.once();
      TEST_CHECK(pump.timerFree());
      TEST_CHECK(idle(service));
      TEST_CHECK(!model.measuring());
      TEST_CHECK(!reach.armed());
    }
    TEST_CHECK(model.serial() == serial);
    TEST_CHECK(cache.tables() == tables);
  }
} // namespace

int main() {
  luciole::test::TempFolder folder{"luciole-workbench-idle"};
  const auto flat = folder.path() / "flat";
  writeFiles(flat, kFlatFiles);
  checkRest(flat, "");
  const auto many = folder.path() / "many";
  for (int i = 0; i < kManyFolders; ++i) {
    writeFiles(many / std::format("d{:04}", i), kFilesInFolder);
  }
  checkRest(many, "d0000");
  // The page as a user has it: 600 subfolders, the Items and Size cells asked for, the listing polled.
  const auto folders = folder.path() / "folders";
  for (int i = 0; i < kTesterFolders; ++i) {
    writeFiles(folders / std::format("d{:04}", i), kFilesInFolder);
  }
  checkRest(folders, "d0000", {.polling = true, .cells = true});
  std::println("workbench-idle: ok");
  return 0;
}
