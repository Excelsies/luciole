#include "fs/hard_links.h"
#include "fs/measure_totals.h"
#include "fs/measure_walk_layout.h"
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
    using measure_totals::addKinds;
    using measure_totals::larger;
    using measure_totals::minus;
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
    addKinds(into.kinds, from.kinds);
    into.goneFolders = add(into.goneFolders, from.goneFolders);
    into.otherFilesystems = add(into.otherFilesystems, from.otherFilesystems);
    into.goneAllocated = add(into.goneAllocated, from.goneAllocated);
    into.goneItems = add(into.goneItems, from.goneItems);
    into.names = sumNames(into.names, from.names);
    into.goneNames = sumNames(into.goneNames, from.goneNames);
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
        addKinds(accs[up].kinds, accs[i].kinds);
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
      record.kinds = acc.kinds;
      record.names = acc.names;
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
        kept.kinds = accs[i].kinds;
        kept.goneFolders = accs[i].goneFolders;
        kept.otherFilesystems = accs[i].otherFilesystems;
        kept.otherFilesystemBelow = accs[i].otherFilesystemBelow;
        accs[i] = std::move(kept);
      }
    }

  } // namespace

  MeasureTable buildTable(
      std::span<RecordState* const> records, std::span<Worker* const> workers, const MeasureOptions& options,
      const WalkFacts& walkFacts, const std::atomic<std::uint64_t>& entryFailures, FileLists& lists
  ) {
    std::vector<Closed> closed(records.size());
    for (std::size_t i = 0; i < records.size(); ++i) {
      closed[i] = records[i]->closed(); // before the workers' data, so a finished record is whole
    }
    // A failure is counted before its folder closes, so one loaded after the closed reads covers every closed record.
    WalkFacts facts = walkFacts;
    facts.entryFailures = entryFailures.load(std::memory_order_acquire);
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
      table.unreadable = add(table.unreadable, acc.kinds.unreadable);
      acc.kinds.folders = minus(acc.kinds.folders, acc.goneFolders);
      table.otherFilesystems = add(table.otherFilesystems, acc.otherFilesystems);
      acc.below.allocatedBytes = minus(acc.below.allocatedBytes, acc.goneAllocated);
      acc.items = minus(acc.items, acc.goneItems);
      acc.names = lessNames(acc.names, acc.goneNames);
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
        addKinds(accs[i].kinds, settled.countedKinds[i]);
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
    auto placed = layout(raw, children, options);
    table.records = std::move(placed.records);
    // An owning name in a folder folded away belongs to the nearest record that was kept above it.
    for (auto& owner : settled.owners) {
      auto at = owner.record;
      while (placed.number[at] == kNoMeasureRecord) {
        at = records[at]->parent;
        owner.folded = true;
        owner.direct = false;
      }
      owner.record = placed.number[at];
    }
    table.detailDepth = options.detailDepth;
    table.entries = facts.entries;
    table.partial = !facts.final;
    table.entryFailures = facts.entryFailures;
    table.truncated = facts.limited || facts.tooDeep;
    table.cancelled = facts.cancelled;
    table.changed = facts.changed;
    if (facts.final) {
      table.hardLinks = std::make_shared<const HardLinks>(HardLinks{.entries = std::move(settled.owners)});
    }
    return table;
  }
} // namespace luciole::measure_walk
