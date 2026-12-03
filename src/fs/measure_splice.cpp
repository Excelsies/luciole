#include "fs/measure_splice.h"

#include "fs/measure_walk_layout.h"

#include <stdexcept>
#include <utility>
#include <vector>

namespace {
  using luciole::MeasureRecord;

  // Where the children of each record are, by index in the records being numbered: `first` and `count` of a run.
  struct Runs {
    std::vector<std::uint32_t> first;
    std::vector<std::uint32_t> count;
  };

  // Appends the records of `source` down to `levels` levels below its root to `raw` and adds the runs of their
  // children. The source's root stands for `target`.
  void append(
      std::vector<MeasureRecord>& raw, Runs& runs, std::uint32_t target, const luciole::MeasureTable& source,
      std::uint32_t levels
  ) {
    const auto base = static_cast<std::uint32_t>(raw.size());
    const auto targetDepth = raw[target].depth;
    const auto& from = source.records;
    // Each source record's index in `raw`: the root is the target, the others follow in order.
    const auto at = [&](std::uint32_t index) { return index == 0 ? target : base + index - 1; };
    runs.first[target] = from[0].childCount > 0 ? at(from[0].firstChild) : 0;
    runs.count[target] = from[0].childCount;
    // Breadth first, so the records within the levels are a prefix; each pass takes one record.
    for (std::uint32_t j = 1; j < from.size() && from[j].depth <= levels; ++j) {
      MeasureRecord record = from[j];
      record.depth = targetDepth + from[j].depth;
      record.parent = at(from[j].parent);
      const bool inside = from[j].depth < levels;
      runs.first.push_back(inside && record.childCount > 0 ? at(record.firstChild) : 0);
      runs.count.push_back(inside ? record.childCount : 0);
      if (!inside) {
        record.flags.foldersOmitted =
            record.flags.foldersOmitted || record.childCount > 0 || record.otherDirectories.count > 0;
        record.otherDirectories = {};
        record.folded = nullptr;
      }
      raw.push_back(std::move(record));
    }
  }
} // namespace

void luciole::spliceRecords(MeasureTable& table, std::span<const MeasureSplice> splices) {
  auto raw = std::move(table.records);
  table.records.clear();
  const auto old = static_cast<std::uint32_t>(raw.size());
  Runs runs;
  runs.first.resize(old);
  runs.count.resize(old);
  for (std::uint32_t i = 0; i < old; ++i) {
    if (raw[i].firstChild + raw[i].childCount > old) {
      throw std::logic_error("a record's children lie outside the table");
    }
    runs.first[i] = raw[i].firstChild;
    runs.count[i] = raw[i].childCount;
  }
  for (const auto& splice : splices) {
    if (splice.target == 0
        || splice.target >= old
        || raw[splice.target].childCount != 0
        || raw[splice.target].depth >= table.detailDepth
        || !splice.source
        || splice.source->records.empty()) {
      throw std::logic_error("a splice target is not a childless record above the detail depth");
    }
    append(raw, runs, splice.target, *splice.source, table.detailDepth - raw[splice.target].depth);
  }
  measure_walk::Children children;
  children.begin.reserve(raw.size() + 1);
  children.order.reserve(raw.size());
  for (std::size_t i = 0; i < raw.size(); ++i) {
    children.begin.push_back(children.order.size());
    for (std::uint32_t k = 0; k < runs.count[i]; ++k) {
      children.order.push_back(runs.first[i] + k);
    }
  }
  children.begin.push_back(children.order.size());
  table.records = measure_walk::place(raw, children, std::vector<bool>(raw.size(), false));
}
