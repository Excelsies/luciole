#include "fs/measure_totals.h"
#include "fs/measure_walk_entries.h"
#include "fs/measure_walk_progress.h"
#include "fs/measure_walk_records.h"
#include "fs/measure_walk_state.h"
#include "fs/native_listing.h"
#include "fs/posix_fd.h"
#include "fs/subtree_measure_walk.h"
#include "i18n/i18n.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <fcntl.h>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <utility>
#include <vector>

namespace {
  using luciole::FolderTask;
  using luciole::kNoMeasureRecord;
  using luciole::MeasureFile;
  using luciole::sumNames;
  using luciole::measure_totals::add;
  using luciole::measure_totals::blockBytes;
  using luciole::measure_walk::Acc;
  using luciole::measure_walk::accOf;
  using luciole::measure_walk::addFile;
  using luciole::measure_walk::Closed;
  using luciole::measure_walk::nameCounters;
  using luciole::measure_walk::ProgressPace;
  using luciole::measure_walk::Records;
  using luciole::measure_walk::RecordState;
  using luciole::measure_walk::Worker;
  using luciole::measure_walk::WorkerList;
  namespace completion = luciole::walk_completion;

  constexpr std::uint64_t kMaxEntries = Records::kMost;

  luciole::MeasureStamp stampOf(const struct stat& info) {
    return {info.st_dev,          info.st_ino,         info.st_mtim.tv_sec,
            info.st_mtim.tv_nsec, info.st_ctim.tv_sec, info.st_ctim.tv_nsec};
  }

  luciole::MeasureTable failure(luciole::FileError error) { return {.records = {}, .error = std::move(error)}; }

  // The state of a folder's record as the walk meets it; one never entered is closed at once.
  std::unique_ptr<RecordState> newRecordState(
      std::string_view name, std::uint32_t parent, std::uint32_t depth, const struct stat& info, bool other,
      bool tooDeep
  ) {
    auto state = std::make_unique<RecordState>();
    state->name = std::string(name);
    state->parent = parent;
    state->depth = depth;
    state->stamp = stampOf(info);
    state->otherFilesystem = other;
    state->tooDeep = tooDeep;
    if (!other) {
      state->ownAllocated = blockBytes(static_cast<std::uint64_t>(info.st_blocks));
      state->ownNewest = info.st_mtim.tv_sec;
    }
    if (other || tooDeep) {
      state->close(Closed::Exact); // never entered, so nothing more will happen to it
    }
    return state;
  }

  // The pointer every folder met in one listing is stashed with: it pins the listed folder and holds that folder's
  // completion. The stash only ever holds the folders of the listing in progress, so its last task has it.
  std::shared_ptr<const luciole::OpenFolder>
  stashPin(const Worker& worker, const FolderTask& listed, const std::shared_ptr<const luciole::OpenFolder>& folder) {
    return worker.stash.empty() ? completion::pin(folder, completion::doneOf(listed)) : worker.stash.back().parent;
  }

  // Holds a thread's mutex while a progress callback exists, so a snapshot never reads what the thread is writing.
  class Hold {
  public:
    Hold(Worker& worker, bool on) : m_lock(worker.mutex, std::defer_lock) {
      if (on) {
        m_lock.lock();
      }
    }

  private:
    std::unique_lock<std::mutex> m_lock;
  };

  using Created = Records::Added;

  // The walk. Shared objects and who writes them:
  //  - m_records: appended under its own mutex by whichever thread meets a folder; each RecordState is immutable once
  //    published, except `closed` (the completion, written once) and `gone`.
  //  - m_workers: appended under its own mutex at a thread's first call; read by snapshots under the same mutex.
  //  - each Worker's accumulators: written by its own thread, under its mutex while a progress callback exists.
  //  - m_lists and the progress callback: under the lock of m_pace.
  //  - m_entryFailures, m_tooDeep, m_entries: atomics.
  class Walker final : public luciole::TreeWalkVisitor, public luciole::FolderDoneSink {
  public:
    Walker(const luciole::MeasureOptions& options, const luciole::MeasureProgress& progress)
        : m_options(options), m_pace(options, progress), m_entries(options.entryBudget, kMaxEntries),
          m_walk(
              *this, options.cancel,
              {.items = m_entries.traversalLimit(),
               .depth = static_cast<std::size_t>(options.maxDepth) + 1,
               .deadline = options.deadline == std::chrono::steady_clock::time_point::max()
                   ? std::nullopt
                   : std::optional(options.deadline),
               .threads = luciole::WalkThreads::PerCore}
          ) {}
    // Stashed tasks release their pins here, while the walk their completions read is alive.
    ~Walker() { m_main.stash.clear(); }
    Walker(const Walker&) = delete;
    Walker& operator=(const Walker&) = delete;

    luciole::MeasureTable run(const luciole::Location& root) {
      const auto path = root.isNative() && !root.isTrash() ? root.nativePath() : std::nullopt;
      if (!path) {
        return failure(
            {luciole::FileErrorKind::Unsupported,
             i18n::tr("fs.subtree-measure-walk.only-local-folders-can-be-measured")}
        );
      }
      luciole::Fd fd(::open(path->c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
      struct stat info{};
      struct statfs filesystem{};
      if (!fd.valid() || ::fstat(fd.get(), &info) != 0 || ::fstatfs(fd.get(), &filesystem) != 0) {
        return failure(luciole::errnoError(errno));
      }
      if (luciole::networkFilesystem(filesystem, info.st_dev)) {
        return failure(
            {luciole::FileErrorKind::Unsupported, i18n::tr("fs.subtree-measure-walk.remote-folders-are-not-measured")}
        );
      }
      m_rootDevice = info.st_dev;
      if (!m_walk.firstVisit(info)) {
        throw std::logic_error("the root folder was already visited");
      }
      m_workers.add(m_main);
      const auto created = createRecord(root.basename().value_or("/"), kNoMeasureRecord, 0, info, false, false);
      {
        auto done = std::make_shared<luciole::FolderDone>(nullptr, *this, *created.state);
        auto pinned = std::make_shared<const luciole::OpenFolder>(std::move(fd), info, nullptr);
        m_walk.schedule(
            m_main,
            {.parent = completion::pin(pinned, std::move(done)),
             .name = ".",
             .baseline = info,
             .depth = 0,
             .path = {},
             .node = created.index}
        );
      }
      // Only the root's own listing has run, which the budget cannot end: the engine stops it early only for the
      // deadline.
      if (m_walk.limited()) {
        const Hold hold(m_main, m_pace.on());
        accOf(m_main, created.index).entriesCut = true;
      }
      // Folders met in the last listing of this thread are entered after it, and entering them lists more.
      do {
        enterStashed(m_main);
        m_walk.drain(m_main);
      } while (!m_main.stash.empty());
      m_walk.finish();
      // Every task is gone now, so every completion has been stored.
      return snapshot(true);
    }

    // The engine frees a worker whose thread it could not start, so a worker is listed by its own thread's first call.
    std::unique_ptr<luciole::WalkThread> startThread() override { return std::make_unique<Worker>(); }

    void visit(
        luciole::WalkThread& thread, const FolderTask& listed, const std::shared_ptr<const luciole::OpenFolder>& folder,
        std::string_view name, const struct stat& value
    ) override {
      auto& worker = static_cast<Worker&>(thread);
      m_workers.add(worker);
      if (worker.stashInode != listed.baseline.st_ino || worker.stashDevice != listed.baseline.st_dev) {
        enterStashed(worker); // the listing the folders were met in has ended
        worker.stashDevice = listed.baseline.st_dev;
        worker.stashInode = listed.baseline.st_ino;
      }
      if (m_walk.stopped()) {
        return;
      }
      if (!m_entries.admit(m_walk, listed.depth)) {
        return;
      }
      std::optional<FolderTask> next;
      {
        const Hold hold(worker, m_pace.on());
        auto& acc = accOf(worker, listed.node);
        if (listed.path.empty()) {
          ++acc.items; // an entry of the record's own folder
          acc.names =
              sumNames(acc.names, nameCounters(worker, listed.node, folder->get(), listed.baseline, name, value));
        }
        if (S_ISDIR(value.st_mode)) {
          next = enter(worker, acc, listed, folder, name, value);
        } else {
          addFile(worker, acc, listed, name, value, m_options.fileCap);
        }
      }
      // A progress table shows the folder met and not yet entered.
      tick(worker);
      if (next) {
        worker.stash.push_back(std::move(*next));
      }
    }

    void failed(luciole::WalkThread& thread, const FolderTask* task, const luciole::FileError& error) override {
      auto& worker = static_cast<Worker&>(thread);
      m_workers.add(worker);
      if (error.kind == luciole::FileErrorKind::Cancelled) {
        return;
      }
      if (task == nullptr) {
        // The engine does not say which folder the entry was in, so the failure counts for the whole walk.
        if (error.kind != luciole::FileErrorKind::Missing) {
          m_entryFailures.fetch_add(1, std::memory_order_relaxed);
        }
        return;
      }
      const Hold hold(worker, m_pace.on());
      auto& acc = accOf(worker, task->node);
      // Opened without following links: a folder replaced by a file reads as not a directory, by a symlink as a loop.
      const bool vanished = error.kind == luciole::FileErrorKind::Missing
          || error.kind == luciole::FileErrorKind::NotDirectory
          || error.kind == luciole::FileErrorKind::WouldRecurse;
      if (vanished) {
        gone(worker, acc, *task);
        return;
      }
      ++acc.kinds.unreadable;
      acc.cut = true;
      acc.unreadableSelf = acc.unreadableSelf || task->path.empty();
    }

    void idle(luciole::WalkThread& thread) override {
      auto& worker = static_cast<Worker&>(thread);
      m_workers.add(worker);
      enterStashed(worker);
    }

    void finished(luciole::CompletionSlot& slot) noexcept override {
      static_cast<RecordState&>(slot).close(
          !m_walk.limited() && !m_options.cancel.cancelled() ? Closed::Exact : Closed::Inexact
      );
    }

  private:
    // Enters the folders this thread met in its last listing, each with everything it lists before the next, so a
    // walk the limit ends has met all of a folder's entries before it entered any. A walk that is over, by the limit
    // reached or the deadline or a cancellation, only drops them: their records stay never entered. Each pass takes the
    // folders stashed when it began, and a folder's listing stashes only the folders below it, so the nesting is as
    // deep as the tree.
    void enterStashed(Worker& worker) {
      while (!worker.stash.empty()) {
        auto tasks = std::exchange(worker.stash, {});
        for (auto& task : tasks) {
          if (m_walk.stopped()) {
            continue;
          }
          if (task.path.empty()) {
            attachCompletion(task);
          }
          m_walk.schedule(worker, std::move(task));
          tick(worker, true); // a folder was listed
          enterStashed(worker);
        }
      }
    }

    Created createRecord(
        std::string_view name, std::uint32_t parent, std::uint32_t depth, const struct stat& info, bool other,
        bool tooDeep
    ) {
      return m_records.add(newRecordState(name, parent, depth, info, other, tooDeep));
    }

    // A folder met in `listed`. Returns the task that lists it, or nothing when it is not entered.
    std::optional<FolderTask> enter(
        Worker& worker, Acc& acc, const FolderTask& listed, const std::shared_ptr<const luciole::OpenFolder>& folder,
        std::string_view name, const struct stat& value
    ) {
      const bool other = value.st_dev != m_rootDevice;
      const auto depth = static_cast<std::uint32_t>(listed.depth + 1);
      const bool inRecord = listed.path.empty();
      if (!other && !m_walk.firstVisit(value)) {
        return std::nullopt; // another name of a folder already met
      }
      acc.kinds.folders = add(acc.kinds.folders, 1);
      acc.foldersOmitted = acc.foldersOmitted || (inRecord && depth > m_options.detailDepth);
      const bool tooDeep = !other && depth > m_options.maxDepth;
      Created child{.index = listed.node, .state = nullptr};
      if (inRecord && depth <= m_options.detailDepth) {
        child = createRecord(name, listed.node, depth, value, other, tooDeep);
      }
      if (other) {
        ++acc.otherFilesystems;
        acc.otherFilesystemBelow = true;
        return std::nullopt;
      }
      if (child.state == nullptr) {
        acc.below.allocatedBytes =
            add(acc.below.allocatedBytes, blockBytes(static_cast<std::uint64_t>(value.st_blocks)));
        acc.below.newest = std::max<std::int64_t>(acc.below.newest, value.st_mtim.tv_sec);
      }
      if (tooDeep) {
        acc.cut = true;
        m_tooDeep.store(true, std::memory_order_relaxed);
        return std::nullopt;
      }
      std::string below;
      if (child.state == nullptr) {
        below = inRecord ? std::string(name) : listed.path + '\0' + std::string(name);
      }
      return FolderTask{
          .parent = stashPin(worker, listed, folder),
          .name = std::string(name),
          .baseline = value,
          .depth = depth,
          .path = std::move(below),
          .node = child.index
      };
    }

    // A folder with a record of its own finishes when everything below it has: it is given its completion when it is
    // entered, below its parent's.
    void attachCompletion(FolderTask& task) {
      RecordState* state = m_records.at(task.node);
      const auto& held = completion::heldBy(task.parent);
      auto done = std::make_shared<luciole::FolderDone>(held.done, *this, *state);
      task.parent = completion::pin(held.folder, std::move(done));
    }

    // A folder that vanished between its listing and its opening is not there: its blocks and its entry leave the
    // totals it was added to.
    void gone(Worker& worker, Acc& acc, const FolderTask& task) {
      acc.goneAllocated = add(acc.goneAllocated, blockBytes(static_cast<std::uint64_t>(task.baseline.st_blocks)));
      if (task.path.empty()) {
        RecordState* state = m_records.at(task.node);
        state->gone.store(true, std::memory_order_relaxed);
        auto& parent = accOf(worker, state->parent);
        parent.goneItems += 1;
        parent.goneFolders += 1;
        parent.goneNames = sumNames(
            parent.goneNames,
            nameCounters(worker, state->parent, task.parent->get(), task.baseline, task.name, task.baseline)
        );
      } else {
        acc.goneFolders += 1;
        if (task.path.find('\0') == std::string::npos) {
          acc.goneItems += 1; // an entry of the record's own folder
          acc.goneNames = sumNames(
              acc.goneNames,
              nameCounters(worker, task.node, task.parent->get(), task.baseline, task.name, task.baseline)
          );
        }
      }
    }

    void tick(Worker& worker, bool listed = false) {
      m_pace.tick(worker, listed, [this] { return snapshot(false); });
    }

    // The table as the walk stands. A final one is built after the walk, a partial one from any thread.
    luciole::MeasureTable snapshot(bool final) {
      const auto records = m_records.all();
      const auto workers = m_workers.all();
      luciole::measure_walk::WalkFacts facts{
          .entries = m_entries.examined(m_walk),
          .changed = final ? m_walk.takeChanges() : 0,
          .entryFailures = m_entryFailures.load(std::memory_order_relaxed),
          .limited = m_walk.limited(),
          .cancelled = m_options.cancel.cancelled(),
          .tooDeep = m_tooDeep.load(std::memory_order_relaxed),
          .final = final
      };
      return luciole::measure_walk::buildTable(records, workers, m_options, facts, m_lists);
    }

    const luciole::MeasureOptions& m_options;
    ProgressPace m_pace;
    luciole::measure_walk::EntryCount m_entries;
    dev_t m_rootDevice = 0;
    Records m_records;
    WorkerList m_workers;
    luciole::measure_walk::FileLists m_lists; // read and written by partial tables under the pace's lock only
    std::atomic<std::uint64_t> m_entryFailures = 0;
    std::atomic<bool> m_tooDeep = false;
    // Declared before the walk, so the helpers that read it through m_workers are joined before it is destroyed.
    Worker m_main;
    // Last member: its helpers are joined before anything they use is destroyed.
    luciole::ParallelTreeWalk m_walk;
  };
} // namespace

luciole::MeasureTable
luciole::measureSubtree(const Location& root, const MeasureOptions& options, const MeasureProgress& progress) {
  return Walker(options, progress).run(root);
}

std::optional<luciole::MeasureStamp> luciole::directoryStamp(const Location& folder) {
  const auto path = folder.isNative() ? folder.nativePath() : std::nullopt;
  struct stat info{};
  if (!path || ::stat(path->c_str(), &info) != 0 || !S_ISDIR(info.st_mode)) {
    return std::nullopt;
  }
  return stampOf(info);
}
