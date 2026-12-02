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

    // Full path of a record from the root, components joined by '\0'; the root's is empty.
    std::vector<std::string> recordPaths(std::span<RecordState* const> records) {
      std::vector<std::string> paths(records.size());
      for (std::size_t i = 1; i < records.size(); ++i) {
        const auto& up = paths[records[i]->parent];
        paths[i] = up.empty() ? records[i]->name : up + '\0' + records[i]->name;
      }
      return paths;
    }

    // The full path of one name of a linked file: its record's path, then the path below the record.
    void
    fullPath(const std::vector<std::string>& paths, const std::string& text, const LinkName& name, std::string& out) {
      out = paths[name.record];
      if (!out.empty()) {
        out += '\0';
      }
      out.append(text, name.textAt, name.textLength);
    }

    struct Settled {
      std::vector<HardLinkEntry> owners;
      std::vector<bool> touched; // records whose file list got a linked name
    };

    // Gives each linked file's bytes to one of its names: the one whose full path sorts first, compared component
    // by component in byte order. The same tree gives the same owner whichever thread reached a name first.
    Settled settleLinks(
        std::span<RecordState* const> records, std::span<Worker* const> workers, std::vector<Acc>& accs,
        std::uint32_t fileCap
    ) {
      std::size_t count = 0;
      std::size_t length = 0;
      for (const auto* worker : workers) {
        count += worker->links.size();
        length += worker->linkText.size();
      }
      if (length >= std::numeric_limits<std::uint32_t>::max()) {
        throw std::length_error("the names of linked files are too long to keep");
      }
      // Each thread's names move into one list and are freed at once, so only one copy is held at the end.
      std::vector<LinkName> names;
      names.reserve(count);
      std::string text;
      text.reserve(length);
      for (auto* worker : workers) {
        const auto base = static_cast<std::uint32_t>(text.size());
        text += worker->linkText;
        worker->linkText = {};
        for (auto name : worker->links) {
          name.textAt += base;
          names.push_back(name);
        }
        worker->links = {};
      }
      // Sorted through compact (inode, number) pairs, so the names themselves never move.
      std::vector<std::pair<std::uint64_t, std::uint32_t>> order;
      order.reserve(names.size());
      for (std::uint32_t i = 0; i < names.size(); ++i) {
        order.emplace_back(names[i].inode, i);
      }
      std::ranges::sort(order);
      Settled settled{.owners = {}, .touched = std::vector<bool>(records.size(), false)};
      std::vector<std::string> paths;
      std::string best;
      std::string candidate;
      // Each pass takes one group of names of one inode, so the passes are bounded by the number of names.
      for (std::size_t first = 0; first < order.size();) {
        std::size_t last = first + 1;
        while (last < order.size() && order[last].first == order[first].first) {
          ++last;
        }
        std::size_t owner = first;
        if (last - first > 1) {
          if (paths.empty()) {
            paths = recordPaths(records);
          }
          fullPath(paths, text, names[order[first].second], best);
          for (std::size_t k = first + 1; k < last; ++k) {
            fullPath(paths, text, names[order[k].second], candidate);
            if (candidate < best) {
              best.swap(candidate);
              owner = k;
            }
          }
        }
        for (std::size_t k = first; k < last; ++k) {
          const auto& name = names[order[k].second];
          const bool owns = k == owner;
          auto& acc = accs[name.record];
          const std::string_view path(text.data() + name.textAt, name.textLength);
          const bool direct = path.find('\0') == std::string_view::npos;
          if (owns) {
            addBelow(
                acc.below, {.apparentBytes = name.apparentBytes, .allocatedBytes = name.allocatedBytes, .files = 1}
            );
            settled.owners.push_back(
                {.inode = name.inode,
                 .apparentBytes = name.apparentBytes,
                 .allocatedBytes = name.allocatedBytes,
                 .direct = name.record == 0 && direct}
            );
          }
          if (direct) {
            offer(
                acc,
                {.name = std::string(path),
                 .apparentBytes = owns ? name.apparentBytes : 0,
                 .allocatedBytes = owns ? name.allocatedBytes : 0,
                 .modified = name.modified,
                 .hidden = path.starts_with('.'),
                 .symlink = name.symlink,
                 .repeatedLink = !owns,
                 .inode = name.inode},
                fileCap
            );
            settled.touched[name.record] = true;
          }
        }
        first = last;
      }
      return settled;
    }

    // Adds each record's totals to its parent's, from the highest record number down: a parent always has a lower
    // number than its children, so each record is whole before it is added.
    void rollUp(std::span<RecordState* const> records, std::vector<Acc>& accs) {
      for (std::size_t i = records.size(); i-- > 1;) {
        if (records[i]->gone.load(std::memory_order_relaxed)) {
          continue;
        }
        auto& parent = accs[records[i]->parent];
        addBelow(parent.below, accs[i].below);
        parent.cut = parent.cut || accs[i].cut;
        parent.linked = parent.linked || accs[i].linked;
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
        const RecordState& state, const Acc& acc, Closed closed, const WalkFacts& facts,
        std::shared_ptr<const std::vector<MeasureFile>> files
    ) {
      MeasureRecord record;
      record.name = state.name;
      record.parent = state.parent;
      record.depth = state.depth;
      record.totals = acc.below;
      record.totals.items = acc.items;
      record.otherFiles = acc.rest;
      record.flags.hidden = state.parent != kNoMeasureRecord && state.name.starts_with('.');
      record.flags.otherFilesystem = state.otherFilesystem;
      record.flags.unreadable = acc.unreadableSelf;
      record.flags.foldersOmitted = acc.foldersOmitted;
      const bool exact = closed == Closed::Exact;
      bool lowerBound = acc.cut || state.otherFilesystem || state.tooDeep;
      if (facts.final) {
        lowerBound = lowerBound || facts.changed > 0 || facts.entryFailures > 0;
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

    // Child record numbers of each record, sorted by name; `begin` has one more entry than there are records.
    struct Children {
      std::vector<std::uint32_t> order;
      std::vector<std::size_t> begin;
    };

    Children childrenOf(std::span<RecordState* const> records) {
      Children children;
      children.order.reserve(records.size());
      for (std::uint32_t i = 1; i < records.size(); ++i) {
        if (!records[i]->gone.load(std::memory_order_relaxed)) {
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
        addBelow(rest.totals, folded.totals);
        rest.totals.items = add(rest.totals.items, folded.totals.items);
        if (named.size() < options.foldedCap) {
          named.push_back(bySize[i]);
        }
      }
      raw[parent].folded = foldedChildren(raw, named, rest.count > named.size());
    }

    // The kept records in breadth-first order, each record's children together and sorted by name.
    std::vector<MeasureRecord>
    layout(std::vector<MeasureRecord>& raw, std::span<RecordState* const> records, const MeasureOptions& options) {
      const auto children = childrenOf(records);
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
    Settled settled;
    if (facts.final) {
      settled = settleLinks(records, workers, accs, options.fileCap);
    }
    MeasureTable table;
    for (auto& acc : accs) {
      table.unreadable = add(table.unreadable, acc.unreadable);
      table.otherFilesystems = add(table.otherFilesystems, acc.otherFilesystems);
      acc.below.allocatedBytes = minus(acc.below.allocatedBytes, acc.goneAllocated);
      acc.items = minus(acc.items, acc.goneItems);
    }
    rollUp(records, accs);
    std::vector<MeasureRecord> raw(records.size());
    for (std::size_t i = 0; i < records.size(); ++i) {
      if (records[i]->gone.load(std::memory_order_relaxed)) {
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
      raw[i] = recordOf(*records[i], accs[i], closed[i], facts, std::move(files));
    }
    if (facts.entryFailures > 0) {
      table.unreadable = add(table.unreadable, 1);
    }
    table.records = layout(raw, records, options);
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
