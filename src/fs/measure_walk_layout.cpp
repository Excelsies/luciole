#include "fs/measure_walk_layout.h"

#include "fs/measure_totals.h"

#include <algorithm>
#include <numeric>
#include <utility>

namespace luciole::measure_walk {
  namespace {
    using measure_totals::add;
  } // namespace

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

  namespace {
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
  } // namespace

  std::vector<MeasureRecord>
  place(std::vector<MeasureRecord>& raw, const Children& children, const std::vector<bool>& dropped) {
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
    return place(raw, children, dropped);
  }
} // namespace luciole::measure_walk
