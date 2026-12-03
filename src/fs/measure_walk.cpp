#include "fs/measure_totals.h"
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
  using luciole::measure_totals::add;
  using luciole::measure_totals::blockBytes;
  using luciole::measure_walk::Acc;
  using luciole::measure_walk::Closed;
  using luciole::measure_walk::RecordState;
  using luciole::measure_walk::Worker;
  namespace completion = luciole::walk_completion;

  // Keeps record numbers below kNoMeasureRecord: a record needs at least one examined entry.
  constexpr std::uint64_t kMaxEntries = 0xFFFFFFF0U;
  // A thread looks at the clock for a progress table once per this many entries.
  constexpr std::uint32_t kCheckEvery = 64;

  luciole::DirectoryStamp stampOf(const struct stat& info) {
    return {info.st_dev,          info.st_ino,         info.st_mtim.tv_sec,
            info.st_mtim.tv_nsec, info.st_ctim.tv_sec, info.st_ctim.tv_nsec};
  }

  luciole::MeasureTable failure(luciole::FileError error) { return {.records = {}, .error = std::move(error)}; }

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

  struct Created {
    std::uint32_t index = 0;
    RecordState* state = nullptr;
  };

  // The walk. Shared objects and who writes them:
  //  - m_states (the records): appended under m_recordsMutex by whichever thread meets a folder; each RecordState is
  //    immutable once published, except `closed` (the completion, written once) and `gone`.
  //  - m_workers: appended under m_workersMutex at a thread's first call; read by snapshots under the same mutex.
  //  - each Worker's accumulators: written by its own thread, under its mutex while m_progress exists.
  //  - m_lists and the progress callback: under m_progressMutex.
  //  - m_entryFailures, m_tooDeep, m_nextProgress: atomics.
  class Walker final : public luciole::TreeWalkVisitor, public luciole::FolderDoneSink {
  public:
    Walker(const luciole::MeasureOptions& options, const luciole::MeasureProgress& progress)
        : m_options(options), m_progress(progress), m_progressOn(static_cast<bool>(progress)),
          m_walk(
              *this, options.cancel,
              {.items = static_cast<std::size_t>(std::min(options.entryBudget, kMaxEntries)),
               .depth = static_cast<std::size_t>(options.maxDepth) + 1,
               .deadline = options.deadline == std::chrono::steady_clock::time_point::max()
                   ? std::nullopt
                   : std::optional(options.deadline),
               .threads = luciole::WalkThreads::PerCore}
          ) {}
    // Tasks an exception left in the main thread's stash release their pins here, while the walk their completions
    // read is still alive.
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
      track(m_main);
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
      track(worker);
      if (worker.stashInode != listed.baseline.st_ino || worker.stashDevice != listed.baseline.st_dev) {
        enterStashed(worker); // the listing the folders were met in has ended
        worker.stashDevice = listed.baseline.st_dev;
        worker.stashInode = listed.baseline.st_ino;
      }
      if (m_walk.stopped() || !m_walk.reserveItem()) {
        return;
      }
      std::optional<FolderTask> next;
      {
        const Hold hold(worker, m_progressOn);
        auto& acc = accOf(worker, listed.node);
        if (listed.path.empty()) {
          ++acc.items; // an entry of the record's own folder
        }
        if (S_ISDIR(value.st_mode)) {
          next = enter(worker, acc, listed, folder, name, value);
        } else {
          addFile(worker, acc, listed, name, value);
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
      track(worker);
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
      const Hold hold(worker, m_progressOn);
      auto& acc = accOf(worker, task->node);
      // Opened without following links: a folder replaced by a file reads as not a directory, by a symlink as a loop.
      const bool vanished = error.kind == luciole::FileErrorKind::Missing
          || error.kind == luciole::FileErrorKind::NotDirectory
          || error.kind == luciole::FileErrorKind::WouldRecurse;
      if (vanished) {
        gone(worker, acc, *task);
        return;
      }
      ++acc.unreadable;
      acc.cut = true;
      acc.unreadableSelf = acc.unreadableSelf || task->path.empty();
    }

    void idle(luciole::WalkThread& thread) override {
      auto& worker = static_cast<Worker&>(thread);
      track(worker);
      enterStashed(worker);
    }

    void finished(luciole::CompletionSlot& slot) noexcept override {
      static_cast<RecordState&>(slot).close(
          !m_walk.limited() && !m_options.cancel.cancelled() ? Closed::Exact : Closed::Inexact
      );
    }

  private:
    // Lists `worker` for snapshots at its thread's first call; only that thread calls this for it.
    void track(Worker& worker) {
      if (worker.listed) {
        return;
      }
      const std::scoped_lock lock(m_workersMutex);
      m_workers.push_back(&worker);
      worker.listed = true;
    }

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

    // The accumulator of `record` on this thread; consecutive entries of one folder find it without a lookup.
    static Acc& accOf(Worker& worker, std::uint32_t record) {
      if (worker.last == nullptr || worker.lastRecord != record) {
        const auto [slot, fresh] = worker.slots.try_emplace(record, worker.accs.size());
        if (fresh) {
          try {
            worker.accs.push_back({.record = record, .acc = {}});
          } catch (...) {
            worker.slots.erase(slot); // no slot may point past the end
            throw;
          }
        }
        worker.last = &worker.accs[slot->second].acc;
        worker.lastRecord = record;
      }
      return *worker.last;
    }

    Created createRecord(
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
      const std::scoped_lock lock(m_recordsMutex);
      if (m_states.size() >= kMaxEntries) {
        throw std::length_error("too many records");
      }
      m_states.push_back(std::move(state));
      return {.index = static_cast<std::uint32_t>(m_states.size() - 1), .state = m_states.back().get()};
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

    // The pointer every folder met in one listing is stashed with: it pins the listed folder and holds that folder's
    // completion. The stash only ever holds the folders of the listing in progress, so its last task has it.
    static std::shared_ptr<const luciole::OpenFolder>
    stashPin(const Worker& worker, const FolderTask& listed, const std::shared_ptr<const luciole::OpenFolder>& folder) {
      return worker.stash.empty() ? completion::pin(folder, completion::doneOf(listed)) : worker.stash.back().parent;
    }

    // A folder with a record of its own finishes when everything below it has: it is given its completion when it is
    // entered, below its parent's.
    void attachCompletion(FolderTask& task) {
      RecordState* state = nullptr;
      {
        const std::scoped_lock lock(m_recordsMutex);
        state = m_states[task.node].get();
      }
      const auto& held = completion::heldBy(task.parent);
      auto done = std::make_shared<luciole::FolderDone>(held.done, *this, *state);
      task.parent = completion::pin(held.folder, std::move(done));
    }

    void addFile(Worker& worker, Acc& acc, const FolderTask& listed, std::string_view name, const struct stat& value) {
      const bool sized = S_ISREG(value.st_mode) || S_ISLNK(value.st_mode);
      const std::uint64_t apparent = sized ? static_cast<std::uint64_t>(std::max<off_t>(value.st_size, 0)) : 0;
      const auto allocated = blockBytes(static_cast<std::uint64_t>(value.st_blocks));
      const std::int64_t modified = value.st_mtim.tv_sec;
      acc.below.newest = std::max(acc.below.newest, modified);
      if (value.st_nlink > 1) {
        acc.linked = true;
        const luciole::measure_walk::LinkName link{
            .inode = value.st_ino,
            .apparentBytes = apparent,
            .allocatedBytes = allocated,
            .record = listed.node,
            .direct = luciole::measure_walk::kNoDirect
        };
        if (listed.path.empty()) {
          worker.links.addDirect(link, name, modified, S_ISLNK(value.st_mode));
        } else {
          worker.links.add(link);
        }
        return;
      }
      acc.below.apparentBytes = add(acc.below.apparentBytes, apparent);
      acc.below.allocatedBytes = add(acc.below.allocatedBytes, allocated);
      acc.below.files = add(acc.below.files, 1);
      if (listed.path.empty()) {
        luciole::measure_walk::offer(
            acc,
            {.name = std::string(name),
             .apparentBytes = apparent,
             .allocatedBytes = allocated,
             .modified = modified,
             .hidden = name.starts_with('.'),
             .symlink = S_ISLNK(value.st_mode)},
            m_options.fileCap
        );
      }
    }

    // A folder that vanished between its listing and its opening is not there: its blocks and its entry leave the
    // totals it was added to.
    void gone(Worker& worker, Acc& acc, const FolderTask& task) {
      acc.goneAllocated = add(acc.goneAllocated, blockBytes(static_cast<std::uint64_t>(task.baseline.st_blocks)));
      if (task.path.empty()) {
        RecordState* state = nullptr;
        {
          const std::scoped_lock lock(m_recordsMutex);
          state = m_states[task.node].get();
        }
        state->gone.store(true, std::memory_order_relaxed);
        accOf(worker, state->parent).goneItems += 1;
      } else if (task.path.find('\0') == std::string::npos) {
        acc.goneItems += 1; // an entry of the record's own folder
      }
    }

    // Builds a progress table when the interval and the pace have passed: checked after every kCheckEvery entries, or
    // at once when `listed`.
    void tick(Worker& worker, bool listed = false) {
      if (!m_progressOn || (!listed && ++worker.sinceCheck < kCheckEvery)) {
        return;
      }
      worker.sinceCheck = 0;
      if (m_options.cancel.cancelled()) {
        return;
      }
      if (std::chrono::steady_clock::now().time_since_epoch().count()
          < m_nextProgress.load(std::memory_order_relaxed)) {
        return;
      }
      std::unique_lock lock(m_progressMutex, std::try_to_lock);
      if (!lock.owns_lock()) {
        return; // another thread is publishing
      }
      // Read again under the lock: a thread that passed the check with this one may have published since.
      const auto now = std::chrono::steady_clock::now();
      if (now.time_since_epoch().count() < m_nextProgress.load(std::memory_order_relaxed)) {
        return;
      }
      m_progress(snapshot(false));
      const auto ended = std::chrono::steady_clock::now();
      const auto due = std::max(now + m_options.progressInterval, ended + (ended - now) * m_options.progressPace);
      m_nextProgress.store(due.time_since_epoch().count(), std::memory_order_relaxed);
    }

    // The table as the walk stands. A final one is built after the walk, a partial one from any thread.
    luciole::MeasureTable snapshot(bool final) {
      std::vector<RecordState*> records;
      {
        const std::scoped_lock lock(m_recordsMutex);
        records.reserve(m_states.size());
        for (const auto& state : m_states) {
          records.push_back(state.get());
        }
      }
      std::vector<Worker*> workers;
      {
        const std::scoped_lock lock(m_workersMutex);
        workers = m_workers;
      }
      luciole::measure_walk::WalkFacts facts{
          .entries = m_walk.reservedItems(),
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
    const luciole::MeasureProgress& m_progress;
    const bool m_progressOn;
    dev_t m_rootDevice = 0;
    std::mutex m_recordsMutex;
    std::vector<std::unique_ptr<RecordState>> m_states;
    std::mutex m_workersMutex;
    std::vector<Worker*> m_workers;
    std::mutex m_progressMutex;
    luciole::measure_walk::FileLists m_lists;
    std::atomic<std::int64_t> m_nextProgress = 0;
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

std::optional<luciole::DirectoryStamp> luciole::directoryStamp(const Location& folder) {
  const auto path = folder.isNative() ? folder.nativePath() : std::nullopt;
  struct stat info{};
  if (!path || ::stat(path->c_str(), &info) != 0 || !S_ISDIR(info.st_mode)) {
    return std::nullopt;
  }
  return stampOf(info);
}
