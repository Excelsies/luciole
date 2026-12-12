#include "browser/shared_folder_totals.h"

#include "fs/measure_totals.h"

#include <chrono>
#include <condition_variable>
#include <glib.h>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <utility>

namespace {
  using luciole::FolderTotalsSnapshot;
  using luciole::measure_totals::add;
  using luciole::measure_totals::minus;

  constexpr auto kStep = std::chrono::milliseconds(50); // how often a waiting call looks at its token

  // Runs `work` on the default main context from any thread, never on the caller's: g_main_context_invoke would run
  // it on the caller when the context is free.
  void postToMain(std::function<void()> work) {
    auto* source = g_idle_source_new();
    g_source_set_priority(source, G_PRIORITY_DEFAULT);
    g_source_set_callback(
        source,
        [](gpointer data) -> gboolean {
          (*static_cast<std::function<void()>*>(data))();
          return G_SOURCE_REMOVE;
        },
        new std::function<void()>(std::move(work)),
        [](gpointer data) { delete static_cast<std::function<void()>*>(data); }
    );
    g_source_attach(source, g_main_context_default());
    g_source_unref(source);
  }

  // Whether the row has the modification time the walk saw, when the row knows it.
  bool sameModified(const luciole::DirectoryEntry& row, std::int64_t seconds, std::int64_t nanoseconds) {
    const auto& tags = row.tags;
    return !tags.etag
        || (tags.etagSeconds == static_cast<std::uint64_t>(seconds)
            && tags.etagNanoseconds == static_cast<std::uint64_t>(nanoseconds));
  }

  // Whether the row still is the folder the walk saw: the same device and inode, and the same modification time, when
  // the row knows them.
  bool sameStamp(const luciole::DirectoryEntry& row, const luciole::MeasureStamp& stamp) {
    const auto& tags = row.tags;
    if (tags.identity && (tags.device != stamp.device || tags.inode != stamp.inode)) {
      return false;
    }
    return sameModified(row, stamp.modifiedSeconds, stamp.modifiedNanoseconds);
  }

  struct Counted {
    std::uint64_t bytes = 0;
    std::uint64_t files = 0;
    luciole::MeasureKinds kinds;
    bool cut = false;        // the measure marks it a lower bound
    bool unreadable = false; // the folder itself could not be read
  };

  FolderTotalsSnapshot snapshotOf(const Counted& counted, const luciole::MeasureTable& table) {
    FolderTotalsSnapshot snapshot;
    snapshot.phase = luciole::FolderTotalsPhase::Complete;
    snapshot.bytes = counted.bytes;
    snapshot.overflow = counted.bytes == std::numeric_limits<std::uint64_t>::max();
    snapshot.files = minus(counted.files, add(counted.kinds.links, counted.kinds.special));
    snapshot.folders = counted.kinds.folders;
    snapshot.links = counted.kinds.links;
    snapshot.other = counted.kinds.special;
    snapshot.unavailable = counted.kinds.unreadable;
    snapshot.changed = table.changed;
    // A cut that the walk's limit made, not an unreadable folder, an entry that could not be inspected or a folder that
    // changed. A cut that nothing else explains is counted as an unreadable folder, so the answer stays a lower bound.
    snapshot.limited = counted.cut && (table.truncated || (table.unreadable == 0 && table.changed == 0));
    if (counted.cut && !snapshot.limited && snapshot.unavailable == 0 && snapshot.changed == 0) {
      snapshot.unavailable = 1;
    }
    return snapshot;
  }

  // The answer from a table: declined when the folder itself could not be read, so that upstream's walk reports why,
  // and when the table's limit cut it and the caller's limit is larger.
  std::optional<FolderTotalsSnapshot>
  answerOf(const Counted& counted, const luciole::MeasureTable& table, std::size_t itemLimit, std::size_t limit) {
    if (counted.unreadable) {
      return std::nullopt;
    }
    auto snapshot = snapshotOf(counted, table);
    if (snapshot.limited && itemLimit > limit) {
      return std::nullopt;
    }
    return snapshot;
  }
} // namespace

// What the main context tells a waiting call: an answer, or nothing when the folder is left to the walk.
struct luciole::SharedFolderTotals::Verdict {
  std::optional<FolderTotalsSnapshot> answer;
};

// A call from a worker thread. The worker waits on it; the main context completes it.
struct luciole::SharedFolderTotals::Call {
  std::mutex mutex;
  std::condition_variable changed;
  bool done = false;
  std::optional<FolderTotalsSnapshot> answer;

  bool finished() {
    const std::scoped_lock lock(mutex);
    return done;
  }
  void finish(std::optional<FolderTotalsSnapshot> result) {
    {
      const std::scoped_lock lock(mutex);
      if (done) {
        return;
      }
      answer = std::move(result);
      done = true;
    }
    changed.notify_one();
  }
};

luciole::SharedFolderTotals::SharedFolderTotals(MeasureCache& cache, std::size_t limit)
    : m_cache(&cache), m_limit(limit) {}

std::shared_ptr<luciole::SharedFolderTotals> luciole::SharedFolderTotals::make(MeasureCache& cache, std::size_t limit) {
  const std::shared_ptr<SharedFolderTotals> source(new SharedFolderTotals(cache, limit));
  source->m_listener = cache.addListener([weak = std::weak_ptr<SharedFolderTotals>(source)] {
    if (const auto self = weak.lock()) {
      self->retry();
    }
  });
  return source;
}

void luciole::SharedFolderTotals::setLimit(std::size_t limit) { m_limit = limit; }

void luciole::SharedFolderTotals::close() {
  m_closed.store(true);
  if (m_cache != nullptr) {
    m_cache->removeListener(m_listener);
    m_cache = nullptr;
  }
  auto waiters = std::move(m_waiters);
  m_waiters.clear();
  for (auto& waiter : waiters) {
    waiter.call->finish(std::nullopt);
  }
}

std::optional<luciole::FolderTotalsSnapshot>
luciole::SharedFolderTotals::totals(const DirectoryEntry& root, std::size_t itemLimit, const CancelToken& token) {
  if (m_closed.load()) {
    return std::nullopt;
  }
  const auto call = std::make_shared<Call>();
  postToMain([weak = weak_from_this(), call, root, itemLimit] {
    if (const auto self = weak.lock()) {
      self->enlist(call, root, itemLimit);
    } else {
      call->finish(std::nullopt);
    }
  });
  std::unique_lock lock(call->mutex);
  while (!call->done) {
    if (token.cancelled() || m_closed.load()) {
      lock.unlock();
      call->finish(std::nullopt);
      postToMain([weak = weak_from_this(), call] {
        if (const auto self = weak.lock()) {
          self->abandon(call);
        }
      });
      if (!token.cancelled()) {
        return std::nullopt;
      }
      FolderTotalsSnapshot cancelled;
      cancelled.phase = FolderTotalsPhase::Cancelled;
      return cancelled;
    }
    call->changed.wait_for(lock, kStep);
  }
  return call->answer;
}

void luciole::SharedFolderTotals::enlist(
    const std::shared_ptr<Call>& call, const DirectoryEntry& root, std::size_t itemLimit
) {
  if (call->finished()) {
    return; // cancelled before the main context got to it: no lease, no walk
  }
  if (m_closed.load()) {
    call->finish(std::nullopt);
    return;
  }
  m_waiters.push_back({.call = call, .root = root, .itemLimit = itemLimit, .lease = {}, .parentLease = {}});
  retry();
}

void luciole::SharedFolderTotals::abandon(const std::shared_ptr<Call>& call) {
  std::erase_if(m_waiters, [&call](const Waiter& waiter) { return waiter.call == call; });
}

// Tries every waiting call. A try can mark a table, which tells the listeners and so comes back here: the nested
// request only asks for one more pass, and the passes are few because a marked table is not marked again.
void luciole::SharedFolderTotals::retry() {
  if (m_cache == nullptr) {
    return;
  }
  if (m_retrying) {
    m_again = true;
    return;
  }
  m_retrying = true;
  constexpr int kMostPasses = 4;
  for (int pass = 0; pass < kMostPasses; ++pass) {
    m_again = false;
    for (auto at = m_waiters.begin(); at != m_waiters.end();) {
      const auto verdict = resolve(*at);
      if (verdict) {
        at->call->finish(verdict->answer);
        at = m_waiters.erase(at);
      } else {
        ++at;
      }
    }
    if (!m_again) {
      break;
    }
  }
  m_retrying = false;
}

std::optional<luciole::SharedFolderTotals::Verdict> luciole::SharedFolderTotals::resolve(Waiter& waiter) {
  if (!waiter.lease.valid()) {
    if (auto verdict = fromRecord(waiter)) {
      return verdict;
    }
    if (auto verdict = fromOwnTable(waiter)) {
      return verdict;
    }
    const auto parent = waiter.root.location().parent();
    if (parent && m_cache->own(*parent).measuring) {
      // The parent's table may record the folder when its walk ends. The lease keeps that walk wanted while the call
      // waits, so the page that asked for it leaving cannot cancel the walk and strand the call.
      if (!waiter.parentLease.valid()) {
        waiter.parentLease = m_cache->lease(*parent);
      }
      return std::nullopt;
    }
  }
  waiter.parentLease.reset();
  return fromOwnWalk(waiter);
}

std::optional<luciole::SharedFolderTotals::Verdict>
luciole::SharedFolderTotals::fromRecord(const Waiter& waiter) const {
  const auto folder = waiter.root.location();
  const auto found = m_cache->inAncestor(folder);
  // A walk of the folder alone that ended after the walk that recorded it knows more: it answers instead.
  const auto newer = [&](const MeasureFind& recorded) {
    const auto own = m_cache->own(folder);
    return own.table != nullptr
        && !own.measuring
        && !own.stale
        && !own.table->partial
        && !own.ancestorBudget
        && own.measured > recorded.measured;
  };
  if (const auto* record = found.entry()) {
    if (newer(found)) {
      return std::nullopt;
    }
    const auto& flags = record->flags;
    const bool usable = !flags.partial
        && !flags.notEntered
        && !flags.otherFilesystem
        && found.table->changed == 0
        && !(flags.truncated && found.table->truncated)
        && sameStamp(waiter.root, record->stamp);
    if (usable) {
      const Counted counted{
          .bytes = record->totals.apparentBytes,
          .files = record->totals.files,
          .kinds = record->kinds,
          .cut = flags.truncated,
          .unreadable = flags.unreadable
      };
      return Verdict{answerOf(counted, *found.table, waiter.itemLimit, m_limit)};
    }
    return std::nullopt;
  }
  // A folder folded into the remainder of its parent's record is named in the parent's list.
  const auto parent = folder.parent();
  const auto name = folder.basename();
  if (!parent || !name) {
    return std::nullopt;
  }
  const auto above = m_cache->find(*parent);
  const auto* record = above.entry();
  const auto* entry = record != nullptr && record->folded ? record->folded->find(*name) : nullptr;
  if (entry != nullptr && newer(above)) {
    return std::nullopt;
  }
  // The entry of a table handed out while the walk runs is usable once the walk finished the folder (kPartial clear),
  // as a record is; a table that saw a folder change is not.
  if (entry == nullptr
      || above.table->changed != 0
      || !sameModified(waiter.root, entry->modifiedSeconds, entry->modifiedNanoseconds)) {
    return std::nullopt;
  }
  using F = FoldedChildren;
  const bool cut = (entry->flags & F::kTruncated) != 0;
  if ((entry->flags & (F::kNotEntered | F::kOtherFilesystem | F::kPartial)) != 0 || (cut && above.table->truncated)) {
    return std::nullopt;
  }
  const Counted counted{
      .bytes = entry->apparentBytes,
      .files = entry->files,
      .kinds = entry->kinds,
      .cut = cut,
      .unreadable = (entry->flags & F::kUnreadable) != 0
  };
  return Verdict{answerOf(counted, *above.table, waiter.itemLimit, m_limit)};
}

std::optional<luciole::SharedFolderTotals::Verdict> luciole::SharedFolderTotals::fromOwnTable(Waiter& waiter) {
  const auto folder = waiter.root.location();
  const auto found = m_cache->own(folder);
  const auto* record = found.entry();
  if (record == nullptr || found.measuring || found.stale || found.table->partial) {
    return std::nullopt;
  }
  if (found.ancestorBudget && found.table->truncated) {
    return std::nullopt; // cut by the ancestor budget, not by the limit the caller agreed to: its own walk counts it
  }
  if (!sameStamp(waiter.root, record->stamp)) {
    m_cache->refresh(folder); // the next try walks it
    return std::nullopt;
  }
  const Counted counted{
      .bytes = record->totals.apparentBytes,
      .files = record->totals.files,
      .kinds = record->kinds,
      .cut = record->flags.truncated,
      .unreadable = record->flags.unreadable
  };
  return Verdict{answerOf(counted, *found.table, waiter.itemLimit, m_limit)};
}

std::optional<luciole::SharedFolderTotals::Verdict> luciole::SharedFolderTotals::fromOwnWalk(Waiter& waiter) {
  const auto folder = waiter.root.location();
  if (!waiter.lease.valid()) {
    waiter.lease = m_cache->lease(folder);
  }
  const auto found = m_cache->measure(folder, MeasurePriority::Ahead);
  if (found.measuring || found.stale || found.table == nullptr) {
    return std::nullopt;
  }
  if (found.table->error || found.table->records.empty()) {
    return Verdict{std::nullopt}; // not measurable here: the walk reports why
  }
  const auto& record = found.table->records[0];
  const Counted counted{
      .bytes = record.totals.apparentBytes,
      .files = record.totals.files,
      .kinds = record.kinds,
      .cut = record.flags.truncated,
      .unreadable = record.flags.unreadable
  };
  return Verdict{answerOf(counted, *found.table, waiter.itemLimit, m_limit)};
}

std::optional<luciole::FolderItemCount>
luciole::SharedFolderTotals::itemsOf(const MeasureFind& found, const DirectoryEntry& row, FolderItemRules rules) {
  const auto* record = found.entry();
  // A table still being built does not mark its records for a name whose fstatat failed in a folder the walk could not
  // name, so it answers nothing once it counts such a failure; a closed record's failures are already counted.
  if (record == nullptr
      || found.stale
      || found.table->changed != 0
      || (found.table->partial && found.table->entryFailures != 0)) {
    return std::nullopt;
  }
  const auto& flags = record->flags;
  const auto& tags = row.tags;
  // The walk sets `truncated` on every record that is not exact, so most of these flags follow from it; they stay as a
  // second guard. A row without both tags cannot be told from the folder as it was when the walk read it.
  const bool exact = !flags.partial
      && !flags.notEntered
      && !flags.otherFilesystem
      && !flags.unreadable
      && !flags.entriesCut
      && !flags.truncated
      && tags.etag
      && tags.identity
      && sameStamp(row, record->stamp);
  const auto items = exact ? directItems(record->totals.items, record->names, rules) : std::nullopt;
  return items ? std::optional(FolderItemCount{.items = *items, .changed = false}) : std::nullopt;
}

std::optional<luciole::FolderItemCount>
luciole::SharedFolderTotals::items(const DirectoryEntry& folder, FolderItemRules rules) {
  if (std::this_thread::get_id() != m_owner) {
    throw std::logic_error("the folder items are asked on the main context only");
  }
  if (m_cache == nullptr) {
    return std::nullopt; // closed
  }
  const auto place = folder.location();
  if (auto found = itemsOf(m_cache->inAncestor(place), folder, rules)) {
    return found;
  }
  return itemsOf(m_cache->own(place), folder, rules);
}
