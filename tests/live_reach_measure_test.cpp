#include "browser/live_reach.h"
#include "browser/workbench_model.h"
#include "event_loop/glib_poll_source.h"
#include "fs/shared_folder_totals.h"
#include "shared_totals_rig.h"
#include "temp_folder.h"
#include "test_check.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <format>
#include <functional>
#include <optional>
#include <poll.h>
#include <print>
#include <ranges>
#include <string>
#include <vector>

// A change below the direct children of the folder a Workbench shows changes the measure of the child that holds it,
// in the picture and in the Size cell of the list's row, and the other children are not walked again.
namespace {
  namespace fs = std::filesystem;
  using namespace luciole::test::shared;
  using luciole::BrowserController;
  using luciole::DirectoryStatus;
  using luciole::LiveReach;
  using luciole::Location;
  using luciole::WorkbenchModel;

  constexpr std::size_t kAdded = 4096;
  constexpr std::size_t kOld = 100;

  Location at(const fs::path& path) { return Location::fromPath(path.native()); }

  // open/B/y, open/C/x/g
  struct Tree {
    Tree() {
      put(root / "B" / "y", kOld);
      put(root / "C" / "x" / "g", kOld);
    }
    luciole::test::TempFolder tempFolder{"luciole-live-reach-measure"};
    fs::path root = tempFolder.path();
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

  // A page on the tree: its browser, the model of its measure and the reach between them.
  struct Page {
    explicit Page(Tree& tree) : rig(gate), model(rig.cache, {.ancestorLevels = 0}) {
      browser.open(at(tree.root));
      pump.until([&] { return browser.model().snapshot().status == DirectoryStatus::Ready; });
      model.setLocation(at(tree.root));
      reach.attach({.model = &model, .cache = &rig.cache, .columns = nullptr});
      reach.setLive(true, false);
      pump.until([&] { return settled(); });
    }
    ~Page() { reach.attach({}); }
    Page(const Page&) = delete;
    Page& operator=(const Page&) = delete;

    bool settled() const { return model.snapshot() && !model.measuring(); }
    double bytes(const std::string& name) const {
      const auto snapshot = model.snapshot();
      const auto id = snapshot->node(name);
      TEST_CHECK(id != luciole::workbench::kNoNode);
      return snapshot->tree.nodes[id].bytes;
    }
    // The Size cell's number of a row of the list, as the shared totals answer it.
    std::uint64_t listed(const fs::path& folder) {
      Call call(rowOf(folder));
      const auto answer = call.wait();
      TEST_CHECK(answer.has_value());
      return answer->bytes;
    }

    Gate gate;
    Rig rig;
    WorkbenchModel model;
    BrowserController browser{{}, false, true};
    LiveReach reach{browser};
    Pump pump;
  };

  void aFileMadeTwoLevelsDownChangesTheChildsSizeInTheWorkbench() {
    Tree tree;
    Page page(tree);
    const double before = page.bytes("C");
    const double other = page.bytes("B");
    TEST_CHECK(page.rig.cache.own(at(tree.root / "B")).table == nullptr); // B was never walked alone
    put(tree.root / "C" / "x" / "f", kAdded);
    page.reach.mutated(std::vector<Location>{at(tree.root / "C" / "x" / "f")});
    page.pump.until([&] { return page.settled() && page.bytes("C") == before + kAdded; });
    TEST_CHECK(page.bytes("B") == other);
    TEST_CHECK(page.rig.cache.own(at(tree.root / "B")).table == nullptr); // and it was not walked now
    TEST_CHECK(page.rig.cache.own(at(tree.root / "C")).table != nullptr);
  }

  void theListRowAgreesAfterTheChildWalk() {
    Tree tree;
    Page page(tree);
    const auto before = page.listed(tree.root / "C");
    TEST_CHECK(before == kOld);
    put(tree.root / "C" / "x" / "f", kAdded);
    page.reach.mutated(std::vector<Location>{at(tree.root / "C" / "x" / "f")});
    page.pump.until([&] { return page.settled() && page.bytes("C") == static_cast<double>(before + kAdded); });
    TEST_CHECK(page.listed(tree.root / "C") == before + kAdded);
  }

  void aNoticeTooLargeToNameMeasuresTheFolderAgain() {
    Tree tree;
    constexpr int kChildren = 17;
    std::vector<Location> changed;
    for (int i = 0; i < kChildren; ++i) {
      put(tree.root / std::format("g{:02}", i) / "x" / "g", kOld);
    }
    Page page(tree);
    for (int i = 0; i < kChildren; ++i) {
      const auto file = tree.root / std::format("g{:02}", i) / "x" / "f";
      put(file, kAdded);
      changed.push_back(at(file));
    }
    page.reach.mutated(changed);
    page.pump.until([&] {
      return page.settled() && std::ranges::all_of(std::views::iota(0, kChildren), [&](int i) {
               return page.bytes(std::format("g{:02}", i)) == static_cast<double>(kOld + kAdded);
             });
    });
  }

  // The Size cell the list's browser holds for the row, asked as the bound row asks until the number is there.
  void theSizeCellAsksAgainWhenTheChildsWalkEnds() {
    Tree tree;
    Page page(tree);
    page.browser.setFolderSizeEnabled(true);
    const auto& model = page.browser.model();
    const auto row = *std::ranges::find_if(model.rows(), [&](auto id) { return model.entry(id)->name == "C"; });
    const auto cell = [&]() -> std::optional<std::uint64_t> {
      page.browser.requestFolderSize(row);
      const auto* totals = page.browser.folderSize(row);
      return totals && !totals->partial() ? std::optional(totals->bytes) : std::nullopt;
    };
    page.pump.until([&] { return cell() == kOld; });
    put(tree.root / "C" / "x" / "f", kAdded);
    page.reach.mutated(std::vector<Location>{at(tree.root / "C" / "x" / "f")});
    page.pump.until([&] { return cell() == kOld + kAdded; });
  }
} // namespace

int main() {
  aFileMadeTwoLevelsDownChangesTheChildsSizeInTheWorkbench();
  theListRowAgreesAfterTheChildWalk();
  theSizeCellAsksAgainWhenTheChildsWalkEnds();
  aNoticeTooLargeToNameMeasuresTheFolderAgain();
  std::println("live-reach-measure: all checks passed");
  return 0;
}
