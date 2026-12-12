#include "browser/live_reach.h"
#include "browser/workbench_model.h"
#include "event_loop/glib_poll_source.h"
#include "shared_totals_rig.h"
#include "temp_folder.h"
#include "test_check.h"

#include <chrono>
#include <filesystem>
#include <functional>
#include <poll.h>
#include <print>
#include <string>
#include <vector>

// A change beside the folder a Workbench shows, in a folder above it, reaches the strip of that folder: its count of
// entries and its size follow, after the walk of that folder, which a walk that took long is not asked for again.
namespace {
  namespace fs = std::filesystem;
  using namespace luciole::test::shared;
  using luciole::BrowserController;
  using luciole::DirectoryStatus;
  using luciole::LiveReach;
  using luciole::Location;
  using luciole::WorkbenchModel;

  constexpr std::size_t kAdded = 4096;

  Location at(const fs::path& path) { return Location::fromPath(path.native()); }

  // base/anc/{open/C/f, sib}
  struct Tree {
    Tree() {
      put(anc / "open" / "C" / "f", 10);
      put(anc / "sib", 10);
    }
    luciole::test::TempFolder tempFolder{"luciole-live-reach-levels"};
    fs::path base = tempFolder.path();
    fs::path anc = base / "anc";
    fs::path open = anc / "open";
  };

  class Pump {
  public:
    void until(const std::function<bool()>& done) {
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
      while (!done()) {
        TEST_CHECK(std::chrono::steady_clock::now() < deadline);
        std::vector<pollfd> fds;
        const auto start = m_source.addPollFds(fds);
        const int requested = m_source.pollTimeoutMs();
        TEST_CHECK(::poll(fds.data(), fds.size(), requested < 0 ? 5 : std::min(requested, 5)) >= 0);
        m_source.dispatch(fds, start);
      }
    }

  private:
    GlibPollSource m_source;
  };

  struct Page {
    explicit Page(Tree& tree) : rig(gate), model(rig.cache, {.ancestorLevels = 1}) {
      browser.open(at(tree.open));
      pump.until([&] { return browser.model().snapshot().status == DirectoryStatus::Ready; });
      model.setLocation(at(tree.open));
      reach.attach({.model = &model, .cache = &rig.cache, .columns = nullptr});
      reach.setLive(true, false);
      pump.until([&] { return strip() != nullptr && !strip()->partial && settled(); });
    }
    ~Page() { reach.attach({}); }
    Page(const Page&) = delete;
    Page& operator=(const Page&) = delete;

    bool settled() const { return model.snapshot() && !model.measuring() && rig.service.status().running == 0; }
    // The strip of the folder above the open one.
    const luciole::workbench::Node* strip() const {
      const auto snapshot = model.snapshot();
      return snapshot && !snapshot->tree.ancestors.empty() ? &snapshot->tree.nodes[snapshot->tree.ancestors[0]]
                                                           : nullptr;
    }
    std::size_t listed() const {
      const auto snapshot = model.snapshot();
      return luciole::workbench::children(snapshot->tree, snapshot->tree.ancestors[0]).size();
    }

    Gate gate;
    Rig rig;
    WorkbenchModel model;
    BrowserController browser{{}, false, true};
    LiveReach reach{browser};
    Pump pump;
  };

  void aSiblingMadeInAnAncestorUpdatesItsStripCount() {
    Tree tree;
    Page page(tree);
    TEST_CHECK(page.strip()->items == 2 && page.listed() == 2);
    const double before = page.strip()->bytes;
    put(tree.anc / "new", kAdded);
    page.reach.mutated(std::vector<Location>{at(tree.anc / "new")});
    page.pump.until([&] {
      return page.settled() && page.strip()->items == 3 && page.listed() == 3 && page.strip()->bytes == before + kAdded;
    });
  }

  void aFileMadeInTheOpenFolderUpdatesTheAncestorsSize() {
    Tree tree;
    Page page(tree);
    const double before = page.strip()->bytes;
    put(tree.open / "new", kAdded);
    page.reach.mutated(std::vector<Location>{at(tree.open / "new")});
    page.pump.until([&] { return page.settled() && page.strip()->bytes == before + kAdded; });
    TEST_CHECK(page.strip()->items == 2);
  }

  void aChangeAboveEveryLevelShownIsNotHeld() {
    Tree tree;
    Page page(tree);
    put(tree.base / "elsewhere", 10);
    page.reach.mutated(std::vector<Location>{at(tree.base / "elsewhere")});
    TEST_CHECK(!page.reach.pending());
  }
} // namespace

int main() {
  aSiblingMadeInAnAncestorUpdatesItsStripCount();
  aFileMadeInTheOpenFolderUpdatesTheAncestorsSize();
  aChangeAboveEveryLevelShownIsNotHeld();
  std::println("live-reach-levels: all checks passed");
  return 0;
}
