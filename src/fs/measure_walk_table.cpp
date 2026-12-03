#include "fs/hard_links.h"
#include "fs/measure_totals.h"
#include "fs/measure_walk_state.h"

#include <algorithm>
#include <limits>
#include <memory>
#include <numeric>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace luciole::measure_walk {
  namespace {
    using measure_totals::add;
    using measure_totals::addBelow;
    using measure_totals::larger;
    using measure_totals::totalsOf;
  } // namespace

  void offer(Acc& acc, MeasureFile&& file, std::uint32_t cap) {
    auto& heap = acc.largest;
    if (heap.size() < cap) {
      heap.push_back(std::move(file));
      std::ranges::push_heap(heap, larger);
      return;
    }
    if (!heap.empty() && larger(file, heap.front())) {
      std::ranges::pop_heap(heap, larger);
      std::swap(heap.back(), file);
      std::ranges::push_heap(heap, larger);
    }
    ++acc.rest.count;
    addBelow(acc.rest.totals, totalsOf(file));
  }

  void merge(Acc& into, const Acc& from, std::uint32_t cap, bool withFiles) {
    addBelow(into.below, from.below);
    into.items = add(into.items, from.items);
    into.unreadable = add(into.unreadable, from.unreadable);
    into.otherFilesystems = add(into.otherFilesystems, from.otherFilesystems);
    into.goneAllocated = add(into.goneAllocated, from.goneAllocated);
    into.goneItems = add(into.goneItems, from.goneItems);
    into.rest.count = add(into.rest.count, from.rest.count);
    addBelow(into.rest.totals, from.rest.totals);
    into.cut = into.cut || from.cut;
    into.entriesCut = into.entriesCut || from.entriesCut;
    into.otherFilesystemBelow = into.otherFilesystemBelow || from.otherFilesystemBelow;
    into.foldersOmitted = into.foldersOmitted || from.foldersOmitted;
    into.unreadableSelf = into.unreadableSelf || from.unreadableSelf;
    into.linked = into.linked || from.linked;
    if (withFiles) {
      for (const auto& file : from.largest) {
        offer(into, MeasureFile(file), cap);
      }
    }
  }

  namespace {
    std::uint64_t minus(std::uint64_t a, std::uint64_t b) { return b > a ? 0 : a - b; }

    // The entries of one worker a partial table reads under one hold of its mutex.
    constexpr std::size_t kChunk = 256;

    // Every record's data, by record number.
    std::vector<Acc> gather(
        std::span<RecordState* const> records, std::span<Worker* const> workers, const std::vector<Closed>& closed,
        const FileLists& lists, const MeasureOptions& options, bool final
    ) {
      std::vector<Acc> gathered(closed.size());
      for (std::size_t i = 0; i < closed.size(); ++i) {
        gathered[i].below.allocatedBytes = records[i]->ownAllocated;
        gathered[i].below.newest = records[i]->ownNewest;
      }
      for (auto* worker : workers) {
        // A partial table reads a chunk at a time, so a thread is never held up for longer than one chunk. Each pass
        // reads at least one entry and the entries are at most one per record, so the passes are bounded.
        std::size_t at = 0;
        bool more = true;
        while (more) {
          std::unique_lock lock(worker->mutex, std::defer_lock);
          if (!final) {
            lock.lock();
          }
          const auto end = final ? worker->accs.size() : std::min(worker->accs.size(), at + kChunk);
          for (; at < end; ++at) {
            const auto& [index, acc] = worker->accs[at];
            if (index >= closed.size()) {
              continue; // a record made after the list of records was taken
            }
            const bool cached = !final && closed[index] == Closed::Exact && lists[index] != nullptr;
            merge(gathered[index], acc, options.fileCap, !cached);
          }
          more = at < worker->accs.size();
        }
        if (final) {
          worker->accs = {};
          worker->slots = {};
        }
      }
      return gathered;
    }

    // Adds each record's totals to its parent's, from the highest record number down: a parent always has a lower
    // number than its children, so each record is whole before it is added. `owned` is empty or has one entry per
    // record.
    void rollUp(std::span<RecordState* const> records, std::vector<Acc>& accs, std::vector<MeasureOwned>& owned) {
      for (std::size_t i = records.size(); i-- > 1;) {
        if (records[i]->gone.load(std::memory_order_relaxed)) {
          continue;
        }
        const auto up = records[i]->parent;
        addBelow(accs[up].below, accs[i].below);
        accs[up].cut = accs[up].cut || accs[i].cut;
        accs[up].otherFilesystemBelow = accs[up].otherFilesystemBelow || accs[i].otherFilesystemBelow;
        accs[up].linked = accs[up].linked || accs[i].linked;
        if (!owned.empty()) {
          owned[up].apparentBytes = add(owned[up].apparentBytes, owned[i].apparentBytes);
          owned[up].files = add(owned[up].files, owned[i].files);
        }
      }
    }

    std::shared_ptr<const std::vector<MeasureFile>> sortedList(const Acc& acc) {
      if (acc.largest.empty()) {
        static const auto none = std::make_shared<const std::vector<MeasureFile>>();
        return none; // one list for every folder without files
      }
      auto files = acc.largest;
      std::ranges::sort(files, larger);
      return std::make_shared<const std::vector<MeasureFile>>(std::move(files));
    }

    // The record as the walk found it, before folding and numbering.
    MeasureRecord recordOf(
        const RecordState& state, const Acc& acc, const MeasureOwned& owned, Closed closed, const WalkFacts& facts,
        std::shared_ptr<const std::vector<MeasureFile>> files
    ) {
      MeasureRecord record;
      record.name = state.name;
      record.parent = state.parent;
      record.depth = state.depth;
      record.totals = acc.below;
      record.totals.items = acc.items;
      record.owned = owned;
      record.otherFiles = acc.rest;
      record.flags.hidden = state.parent != kNoMeasureRecord && state.name.starts_with('.');
      record.flags.otherFilesystem = state.otherFilesystem;
      record.flags.otherFilesystemBelow = acc.otherFilesystemBelow;
      record.flags.unreadable = acc.unreadableSelf;
      record.flags.foldersOmitted = acc.foldersOmitted;
      record.flags.entriesCut = acc.entriesCut;
      const bool exact = closed == Closed::Exact;
      bool lowerBound = acc.cut || state.otherFilesystem || state.tooDeep;
      if (facts.final) {
        lowerBound = lowerBound || facts.changed > 0 || facts.entryFailures > 0;
        record.flags.entriesCut = record.flags.entriesCut
            || (state.parent == kNoMeasureRecord && (facts.changed > 0 || facts.entryFailures > 0));
      }
      if (!exact) {
        if (facts.final && !facts.cancelled) {
          lowerBound = true;
          // Listed by its parent and not one entry of it read: the walk ended before it was entered.
          record.flags.notEntered = state.parent != kNoMeasureRecord && acc.items == 0 && !acc.unreadableSelf;
        } else {
          record.flags.partial = true;
        }
      }
      // A table that is not final leaves the names of linked files out, so no record with one below it is exact.
      record.flags.partial = record.flags.partial || (!facts.final && acc.linked);
      record.flags.truncated = lowerBound;
      if (!record.flags.notEntered && !state.otherFilesystem && !state.tooDeep) {
        record.stamp = state.stamp;
      }
      record.files = std::move(files);
      return record;
    }

    // `Child` is a direct child of the root that a walk the budget or the deadline ended did not finish; `Below` is a
    // record under one.
    enum class Held : std::uint8_t { No, Child, Below };

    // Child record numbers of each record, sorted by name, leaving out the records below a held child; `begin` has one
    // more entry than there are records.
    struct Children {
      std::vector<std::uint32_t> order;
      std::vector<std::size_t> begin;
    };

    Children childrenOf(std::span<RecordState* const> records, const std::vector<Held>& held) {
      Children children;
      children.order.reserve(records.size());
      for (std::uint32_t i = 1; i < records.size(); ++i) {
        if (!records[i]->gone.load(std::memory_order_relaxed) && held[i] != Held::Below) {
          children.order.push_back(i);
        }
      }
      std::ranges::sort(children.order, [&](std::uint32_t a, std::uint32_t b) {
        return records[a]->parent != records[b]->parent ? records[a]->parent < records[b]->parent
                                                        : records[a]->name < records[b]->name;
      });
      children.begin.assign(records.size() + 1, 0);
      for (const auto child : children.order) {
        ++children.begin[records[child]->parent + 1];
      }
      std::partial_sum(children.begin.begin(), children.begin.end(), children.begin.begin());
      return children;
    }

    std::vector<Held> heldOf(
        std::span<RecordState* const> records, const std::vector<Closed>& closed, const std::vector<Acc>& accs,
        const WalkFacts& facts
    ) {
      std::vector<Held> held(records.size(), Held::No);
      if (!facts.final || !facts.limited || facts.cancelled) {
        return held;
      }
      // Parents precede children, so a record's parent is decided before it is.
      for (std::size_t i = 1; i < records.size(); ++i) {
        const auto parent = records[i]->parent;
        if (parent == 0) {
          const bool finished = closed[i] == Closed::Exact || accs[i].unreadableSelf;
          held[i] = finished || records[i]->gone.load(std::memory_order_relaxed) ? Held::No : Held::Child;
        } else if (held[parent] != Held::No) {
          held[i] = Held::Below;
        }
      }
      return held;
    }

    // Takes out of the held records everything but their sums and the counts of unreadable folders and folders on
    // other filesystems below them, which roll up as the walk counted them.
    void withhold(std::span<RecordState* const> records, const std::vector<Held>& held, std::vector<Acc>& accs) {
      for (std::size_t i = 1; i < records.size(); ++i) {
        if (held[i] == Held::No) {
          continue;
        }
        Acc kept;
        kept.below = accs[i].below;
        kept.goneAllocated = accs[i].goneAllocated;
        kept.unreadable = accs[i].unreadable;
        kept.otherFilesystems = accs[i].otherFilesystems;
        kept.otherFilesystemBelow = accs[i].otherFilesystemBelow;
        accs[i] = std::move(kept);
      }
    }

    // Each record's place in the numbering of the table before any record is folded away, which orders the survivors
    // as the final table does; kNoMeasureRecord for a record that vanished. Each pass numbers the children of one
    // numbered record, so the passes are bounded by the records.
    std::vector<std::uint32_t> ranksOf(const Children& children, std::size_t count) {
      std::vector<std::uint32_t> rank(count, kNoMeasureRecord);
      if (count == 0) {
        return rank;
      }
      std::vector<std::uint32_t> order{0};
      order.reserve(count);
      rank[0] = 0;
      for (std::size_t at = 0; at < order.size(); ++at) {
        for (auto k = children.begin[order[at]]; k < children.begin[order[at] + 1]; ++k) {
          rank[children.order[k]] = static_cast<std::uint32_t>(order.size());
          order.push_back(children.order[k]);
        }
      }
      return rank;
    }

    // Adds a folded folder to the remainder, which is a piece of a picture: its bytes and files are what the folder
    // owns, its blocks and time what it holds. Its items are the folder's direct entries.
    void addPiece(MeasureTotals& piece, const MeasureRecord& folded) {
      piece.apparentBytes = add(piece.apparentBytes, folded.owned.apparentBytes);
      piece.allocatedBytes = add(piece.allocatedBytes, folded.totals.allocatedBytes);
      piece.files = add(piece.files, folded.owned.files);
      piece.items = add(piece.items, folded.totals.items);
      piece.newest = std::max(piece.newest, folded.totals.newest);
    }

    // Keeps the largest `childCap` child records of `parent` and folds the rest into its remainder.
    void foldChildren(
        std::vector<MeasureRecord>& raw, std::span<const std::uint32_t> kids, std::uint32_t parent,
        const MeasureOptions& options, std::vector<bool>& dropped
    ) {
      std::vector<std::uint32_t> bySize(kids.begin(), kids.end());
      std::ranges::sort(bySize, [&](std::uint32_t a, std::uint32_t b) {
        return raw[a].totals.apparentBytes != raw[b].totals.apparentBytes
            ? raw[a].totals.apparentBytes > raw[b].totals.apparentBytes
            : raw[a].name < raw[b].name;
      });
      auto& rest = raw[parent].otherDirectories;
      std::vector<std::uint32_t> named;
      for (std::size_t i = options.childCap; i < bySize.size(); ++i) {
        const auto& folded = raw[bySize[i]];
        dropped[bySize[i]] = true;
        ++rest.count;
        addPiece(rest.totals, folded);
        if (named.size() < options.foldedCap) {
          named.push_back(bySize[i]);
        }
      }
      raw[parent].folded = foldedChildren(raw, named, rest.count > named.size());
    }

    // The kept records in breadth-first order, each record's children together and sorted by name.
    std::vector<MeasureRecord>
    layout(std::vector<MeasureRecord>& raw, const Children& children, const MeasureOptions& options) {
      std::vector<bool> dropped(raw.size(), false);
      // Folding a record drops its children, and a child's own children are dropped when it is reached below.
      for (std::uint32_t parent = 0; parent < raw.size(); ++parent) {
        const std::span kids(
            children.order.data() + children.begin[parent], children.begin[parent + 1] - children.begin[parent]
        );
        if (kids.size() > options.childCap) {
          foldChildren(raw, kids, parent, options, dropped);
        }
      }
      std::vector<std::uint32_t> order{0};
      std::vector<std::uint32_t> placed(raw.size(), kNoMeasureRecord);
      placed[0] = 0;
      // Each pass places the children of one placed record; a record is placed at most once.
      for (std::size_t at = 0; at < order.size(); ++at) {
        const auto record = order[at];
        auto& moved = raw[record];
        moved.firstChild = static_cast<std::uint32_t>(order.size());
        for (auto k = children.begin[record]; k < children.begin[record + 1]; ++k) {
          const auto child = children.order[k];
          if (!dropped[child]) {
            placed[child] = static_cast<std::uint32_t>(order.size());
            order.push_back(child);
          }
        }
        moved.childCount = static_cast<std::uint32_t>(order.size()) - moved.firstChild;
      }
      std::vector<MeasureRecord> table;
      table.reserve(order.size());
      for (const auto record : order) {
        auto& moved = raw[record];
        moved.parent = moved.parent == kNoMeasureRecord ? kNoMeasureRecord : placed[moved.parent];
        table.push_back(std::move(moved));
      }
      return table;
    }
  } // namespace

  MeasureTable buildTable(
      std::span<RecordState* const> records, std::span<Worker* const> workers, const MeasureOptions& options,
      const WalkFacts& facts, FileLists& lists
  ) {
    std::vector<Closed> closed(records.size());
    for (std::size_t i = 0; i < records.size(); ++i) {
      closed[i] = records[i]->closed(); // before the workers' data, so a finished record is whole
    }
    if (!facts.final && !closed.empty()) {
      closed[0] = Closed::Open; // a table handed out while the walk runs is never complete
    }
    lists.resize(records.size());
    auto accs = gather(records, workers, closed, lists, options, facts.final);
    const auto held = heldOf(records, closed, accs, facts);
    withhold(records, held, accs);
    const auto children = childrenOf(records, held);
    Settled settled;
    if (facts.final) {
      auto rank = ranksOf(children, records.size());
      for (std::size_t i = 1; i < rank.size(); ++i) {
        rank[i] = held[i] == Held::Child ? kNoMeasureRecord : rank[i]; // the names in a held folder are not settled
      }
      settled = settleLinks(records, rank, workers, accs, options.fileCap);
    }
    MeasureTable table;
    for (auto& acc : accs) {
      table.unreadable = add(table.unreadable, acc.unreadable);
      table.otherFilesystems = add(table.otherFilesystems, acc.otherFilesystems);
      acc.below.allocatedBytes = minus(acc.below.allocatedBytes, acc.goneAllocated);
      acc.items = minus(acc.items, acc.goneItems);
    }
    rollUp(records, accs, settled.owned);
    // The files of a record's folders owned by one name count as they were found; the linked ones count at every
    // record with a name below, and at the owner's records only in the owned sums.
    std::vector<MeasureOwned> owned(accs.size());
    for (std::size_t i = 0; i < accs.size(); ++i) {
      owned[i] = {.apparentBytes = accs[i].below.apparentBytes, .files = accs[i].below.files};
      if (!settled.owned.empty()) {
        owned[i].apparentBytes = add(owned[i].apparentBytes, settled.owned[i].apparentBytes);
        owned[i].files = add(owned[i].files, settled.owned[i].files);
        addBelow(accs[i].below, settled.counted[i]);
      }
    }
    std::vector<MeasureRecord> raw(records.size());
    for (std::size_t i = 0; i < records.size(); ++i) {
      if (records[i]->gone.load(std::memory_order_relaxed) || held[i] == Held::Below) {
        continue;
      }
      std::shared_ptr<const std::vector<MeasureFile>> files;
      const bool linked = !settled.touched.empty() && settled.touched[i];
      if (closed[i] == Closed::Exact && lists[i] != nullptr && !linked) {
        files = lists[i];
      } else if (closed[i] == Closed::Exact || accs[i].items > 0) {
        files = sortedList(accs[i]);
        if (closed[i] == Closed::Exact && !facts.final) {
          lists[i] = files;
        }
      }
      raw[i] = recordOf(*records[i], accs[i], owned[i], closed[i], facts, std::move(files));
      if (!settled.counted.empty() && held[i] == Held::No) { // a held record counted only files with one name
        const auto& counted = settled.counted[i];
        raw[i].linked = {
            .apparentBytes = counted.apparentBytes, .allocatedBytes = counted.allocatedBytes, .files = counted.files
        };
      }
    }
    if (facts.entryFailures > 0) {
      table.unreadable = add(table.unreadable, 1);
    }
    table.records = layout(raw, children, options);
    table.entries = facts.entries;
    table.partial = !facts.final;
    table.truncated = facts.limited || facts.tooDeep;
    table.cancelled = facts.cancelled;
    table.changed = facts.changed;
    if (facts.final) {
      table.hardLinks = std::make_shared<const HardLinks>(HardLinks{.entries = std::move(settled.owners)});
    }
    return table;
  }
} // namespace luciole::measure_walk
