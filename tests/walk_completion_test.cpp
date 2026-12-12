// Folder completion on the shared walk engine, which the measure walk builds on without any change to the engine:
// each scheduled folder gets a FolderDone that every task below it keeps alive. The tests walk real generated trees
// and compare what the visitor saw with what the generator wrote, which no part of the walk produces. They fail when
// the engine stops passing FolderTask::parent through, or changes when a task is destroyed.
#include "fs/cancel_token.h"
#include "fs/parallel_tree_walk.h"
#include "fs/posix_fd.h"
#include "fs/walk_completion.h"
#include "temp_folder.h"
#include "test_check.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <fcntl.h>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <print>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <vector>

namespace {
  namespace fs = std::filesystem;
  using luciole::CompletionSlot;
  using luciole::FolderDone;
  using luciole::FolderTask;
  using luciole::ParallelTreeWalk;
  using luciole::WalkThreads;
  using u64 = std::uint64_t;
  namespace completion = luciole::walk_completion;

  // What the generator wrote: direct entries per folder, keyed by the folder's path below the root.
  using Oracle = std::map<std::string, std::size_t>;

  struct Shape {
    int fanout, levels, files;
  };

  void build(const fs::path& folder, const std::string& rel, int level, const Shape& shape, Oracle& oracle) {
    fs::create_directories(folder);
    std::size_t entries = 0;
    for (int i = 0; i < shape.files; ++i, ++entries) {
      std::ofstream(folder / ("f" + std::to_string(i))) << 'x';
    }
    if (level < shape.levels) {
      for (int i = 0; i < shape.fanout; ++i, ++entries) {
        const auto name = "d" + std::to_string(i);
        build(folder / name, rel.empty() ? name : std::format("{}/{}", rel, name), level + 1, shape, oracle);
      }
    }
    oracle[rel] = entries;
  }

  // Direct entries of a folder plus everything below it.
  std::size_t subtreeEntries(const Oracle& oracle, const std::string& rel) {
    std::size_t total = 0;
    for (const auto& [path, count] : oracle) {
      if (rel.empty() || path == rel || path.starts_with(rel + "/")) {
        total += count;
      }
    }
    return total;
  }

  struct Worker : luciole::WalkThread {
    u64 visits = 0;
  };

  // Records every completion with the order it happened in. finished() runs under the walk's queue mutex at times, so
  // it only stores into preallocated atomics. Folder number n owns slot n.
  class Run final : public luciole::TreeWalkVisitor, public luciole::FolderDoneSink {
  public:
    Run(fs::path root, std::size_t capacity, const luciole::CancelToken& token)
        : m_root(std::move(root)), m_token(token), m_slots(capacity), m_fires(capacity), m_doneAt(capacity),
          m_lastVisit(capacity), m_direct(capacity), m_limitedAtFire(capacity), m_cancelledAtFire(capacity),
          m_failedAt(capacity), m_paths(capacity), m_parents(capacity, 0) {}

    std::unique_ptr<luciole::WalkThread> startThread() override { return std::make_unique<Worker>(); }
    void visit(
        luciole::WalkThread& thread, const FolderTask& listed, const std::shared_ptr<const luciole::OpenFolder>& folder,
        std::string_view name, const struct stat& value
    ) override {
      if (!m_walk->reserveItem()) {
        return;
      }
      ++static_cast<Worker&>(thread).visits;
      const auto id = listed.node;
      ++m_direct[id];
      m_lastVisit[id].store(m_clock.fetch_add(1) + 1);
      if (m_cancelAfter != 0 && m_seen.fetch_add(1) + 1 == m_cancelAfter) {
        m_token.cancel();
      }
      if (!S_ISDIR(value.st_mode)) {
        return;
      }
      if (m_beforeSchedule) {
        m_beforeSchedule(name);
      }
      const auto child = m_nextId.fetch_add(1);
      TEST_CHECK(child < m_paths.size());
      m_paths[child] = listed.path.empty() ? std::string(name) : listed.path + "/" + std::string(name);
      m_parents[child] = id;
      auto done = std::make_shared<FolderDone>(completion::doneOf(listed), *this, m_slots[child]);
      m_walk->schedule(
          thread,
          {.parent = completion::pin(folder, std::move(done)),
           .name = std::string(name),
           .baseline = value,
           .depth = listed.depth + 1,
           .path = m_paths[child],
           .node = child}
      );
    }
    void failed(luciole::WalkThread&, const FolderTask* task, const luciole::FileError&) override {
      if (task != nullptr) {
        m_failedAt[task->node].store(true);
      } else {
        ++m_otherErrors;
      }
    }
    void idle(luciole::WalkThread&) override {}
    void finished(CompletionSlot& slot) noexcept override {
      const auto id = static_cast<std::size_t>(&slot - m_slots.data());
      m_fires[id].fetch_add(1);
      m_limitedAtFire[id] = m_walk->limited();
      m_cancelledAtFire[id] = m_token.cancelled();
      m_doneAt[id].store(m_clock.fetch_add(1) + 1);
    }

    // Walks the generated tree like a product walker: pins the root, schedules it, drains, finishes.
    void walk(ParallelTreeWalk& engine) {
      m_walk = &engine;
      auto pinned = luciole::checkedFd(::open(m_root.c_str(), O_PATH | O_NOFOLLOW | O_CLOEXEC));
      const auto value = luciole::statFd(pinned.get());
      Worker worker;
      {
        auto folder = std::make_shared<const luciole::OpenFolder>(std::move(pinned), value, nullptr);
        auto done = std::make_shared<FolderDone>(nullptr, *this, m_slots[0]);
        engine.schedule(
            worker,
            {.parent = completion::pin(folder, std::move(done)),
             .name = ".",
             .baseline = value,
             .depth = 0,
             .path = {},
             .node = 0}
        );
      }
      engine.drain(worker);
      engine.finish();
    }

    struct Summary {
      std::size_t created = 0, exact = 0, notTrusted = 0, notTrustedButFinished = 0, failedFolders = 0,
                  exactButUnfinished = 0;
    };
    // Checks every property that holds in each scenario and returns the counts the scenario then asserts on.
    Summary verify(const Oracle& oracle) const {
      Summary summary;
      summary.created = m_nextId.load();
      std::vector<u64> lastSub(summary.created), entriesSub(summary.created);
      for (std::size_t id = 0; id < summary.created; ++id) {
        lastSub[id] = m_lastVisit[id].load();
        entriesSub[id] = m_direct[id];
        TEST_CHECK(m_fires[id].load() == 1); // exactly once
      }
      for (std::size_t id = summary.created; id-- > 1;) { // a child's number is above its parent's
        TEST_CHECK(m_parents[id] < id);
        lastSub[m_parents[id]] = std::max(lastSub[m_parents[id]], lastSub[id]);
        entriesSub[m_parents[id]] += entriesSub[id];
      }
      for (std::size_t id = 0; id < summary.created; ++id) {
        TEST_CHECK(lastSub[id] < m_doneAt[id].load()); // after every entry below it was visited
        const bool finished = entriesSub[id] == subtreeEntries(oracle, m_paths[id]);
        summary.failedFolders += m_failedAt[id].load() ? 1 : 0;
        if (m_limitedAtFire[id] || m_cancelledAtFire[id]) {
          ++summary.notTrusted;
          summary.notTrustedButFinished += finished;
        } else {
          ++summary.exact;
          summary.exactButUnfinished += !finished; // zero unless a folder below was unreadable or replaced
        }
      }
      return summary;
    }

    ParallelTreeWalk* m_walk = nullptr;
    std::function<void(std::string_view)> m_beforeSchedule;
    u64 m_cancelAfter = 0;
    std::atomic<u64> m_otherErrors = 0;

  private:
    fs::path m_root;
    const luciole::CancelToken& m_token;
    std::vector<CompletionSlot> m_slots;
    std::atomic<u64> m_clock = 0, m_seen = 0;
    std::atomic<std::uint32_t> m_nextId = 1;
    std::vector<std::atomic<u64>> m_fires, m_doneAt, m_lastVisit, m_direct;
    std::vector<std::atomic<bool>> m_limitedAtFire, m_cancelledAtFire, m_failedAt;
    std::vector<std::string> m_paths;
    std::vector<std::uint32_t> m_parents;
  };

  const Shape kBig{.fanout = 8, .levels = 3, .files = 20}; // 585 folders, 10,925 entries: well past 4,096
  const Shape kSmall{.fanout = 3, .levels = 2, .files = 4};
  constexpr std::size_t kCapacity = 700;

  struct Outcome {
    Run::Summary summary;
    bool limited = false;
    std::size_t helpers = 0;
    u64 changes = 0;
  };

  Outcome walkTree(
      const fs::path& root, const Oracle& oracle, WalkThreads threads, std::size_t items, u64 cancelAfter = 0,
      const std::function<void(std::string_view)>& beforeSchedule = {}
  ) {
    const luciole::CancelToken token;
    Run run(root, kCapacity, token);
    run.m_cancelAfter = cancelAfter;
    run.m_beforeSchedule = beforeSchedule;
    ParallelTreeWalk engine(run, token, {.items = items, .threads = threads});
    run.walk(engine);
    Outcome outcome;
    outcome.summary = run.verify(oracle);
    outcome.limited = engine.limited();
    outcome.helpers = engine.helperThreads().size();
    outcome.changes = engine.takeChanges();
    return outcome;
  }

  constexpr std::size_t kNoLimit = static_cast<std::size_t>(-1);
  const WalkThreads kModes[] = {WalkThreads::One, WalkThreads::OverlapDiskReads};
  constexpr std::size_t kRepeats = 20; // parallel runs are repeated so timing differences get a chance to show

  // Every folder reports once, after every entry below it, and the oracle's entry counts match.
  void complete(const fs::path& root, const Oracle& oracle) {
    for (const auto mode : kModes) {
      const auto outcome = walkTree(root, oracle, mode, kNoLimit);
      TEST_CHECK(!outcome.limited && outcome.changes == 0);
      TEST_CHECK(outcome.summary.created == oracle.size());
      TEST_CHECK(outcome.summary.exact == oracle.size() && outcome.summary.notTrusted == 0);
      TEST_CHECK(outcome.summary.exactButUnfinished == 0);
      TEST_CHECK((mode == WalkThreads::One) == (outcome.helpers == 0));
    }
  }

  // A folder that cannot be opened still reports once; the visitor learns of it through failed(). The folder and the
  // three above it (d3/d5, d3, the root) report untouched with entries unseen.
  void unreadable(const fs::path& root, const Oracle& oracle) {
    const auto locked = root / "d3" / "d5" / "d2";
    fs::permissions(locked, fs::perms::none);
    for (const auto mode : kModes) {
      const auto outcome = walkTree(root, oracle, mode, kNoLimit);
      TEST_CHECK(outcome.summary.created == oracle.size());
      TEST_CHECK(outcome.summary.failedFolders == 1);
      TEST_CHECK(outcome.summary.exact == oracle.size() && outcome.summary.exactButUnfinished == 4);
    }
    fs::permissions(locked, fs::perms::owner_all);
  }

  // The item limit abandons listings; every completion still fires once, and the walk's own flag tells which ones to
  // distrust: fired with the flag clear means the whole subtree was seen.
  void itemLimit(const fs::path& root, const Oracle& oracle) {
    for (const auto mode : kModes) {
      bool sawUnfinishedAfterLimit = false;
      for (std::size_t repeat = 0; repeat < (mode == WalkThreads::One ? 1U : kRepeats); ++repeat) {
        const auto outcome = walkTree(root, oracle, mode, 5000);
        TEST_CHECK(outcome.limited && outcome.summary.exactButUnfinished == 0);
        TEST_CHECK(outcome.summary.notTrusted > 0 && outcome.summary.exact < oracle.size());
        sawUnfinishedAfterLimit |= outcome.summary.notTrusted > outcome.summary.notTrustedButFinished;
      }
      TEST_CHECK(sawUnfinishedAfterLimit); // a completion fired after the limit can be for an unfinished folder
    }
  }

  void cancelled(const fs::path& root, const Oracle& oracle) {
    for (const auto mode : kModes) {
      for (std::size_t repeat = 0; repeat < (mode == WalkThreads::One ? 1U : kRepeats); ++repeat) {
        const auto outcome = walkTree(root, oracle, mode, kNoLimit, 6000);
        TEST_CHECK(outcome.summary.notTrusted > 0 && outcome.summary.exact < oracle.size());
        TEST_CHECK(outcome.summary.exactButUnfinished == 0);
      }
    }
  }

  // A folder replaced between its stat and its open is skipped by the engine without a callback, so its completion
  // fires like any other. Only the walk-wide change count tells, and a measure walk must treat a count above zero as
  // "some folder below was not seen".
  void replacedFolder(const fs::path& root, Oracle oracle) {
    fs::create_directories(root / "victim");
    std::ofstream(root / "victim" / "a") << 'x';
    std::ofstream(root / "victim" / "b") << 'x';
    oracle["victim"] = 2;
    oracle[""] += 1;
    const auto outcome = walkTree(root, oracle, WalkThreads::One, kNoLimit, 0, [&](std::string_view name) {
      if (name == "victim") {
        fs::rename(root / "victim", root / "victim.old");
        fs::create_directory(root / "victim");
      }
    });
    TEST_CHECK(outcome.changes == 2); // the skipped folder, and the root whose entries changed under the listing
    TEST_CHECK(outcome.summary.failedFolders == 0);
    // The replaced folder and the root report as untouched although the folder's two entries were never visited.
    TEST_CHECK(outcome.summary.exactButUnfinished == 2);
  }
} // namespace

int main() {
  if (::geteuid() == 0) {
    std::println("a folder with mode 000 stays readable to the superuser; skipped");
    return 77;
  }
  luciole::test::TempFolder temp("walk-completion");
  Oracle big;
  build(temp.path() / "big", {}, 0, kBig, big);
  Oracle small;
  build(temp.path() / "small", {}, 0, kSmall, small);
  complete(temp.path() / "big", big);
  unreadable(temp.path() / "big", big);
  itemLimit(temp.path() / "big", big);
  cancelled(temp.path() / "big", big);
  replacedFolder(temp.path() / "small", small);
  std::println("Walk completion checks passed");
  return 0;
}
