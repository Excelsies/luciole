#pragma once

#include "fs/measure_walk_state.h"
#include "fs/subtree_measure_walk.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

// How the records of a walk become the numbered table: which records are children of which, the numbering before and
// after folding, and the folding of children past the cap.
namespace luciole::measure_walk {
  // `Child` is a direct child of the root that a walk the budget or the deadline ended did not finish; `Below` is a
  // record under one.
  enum class Held : std::uint8_t { No, Child, Below };

  // Child record numbers of each record, sorted by name, leaving out the records below a held child; `begin` has one
  // more entry than there are records.
  struct Children {
    std::vector<std::uint32_t> order;
    std::vector<std::size_t> begin;
  };

  Children childrenOf(std::span<RecordState* const> records, const std::vector<Held>& held);

  // Each record's place in the numbering of the table before any record is folded away, which orders the survivors
  // as the final table does; kNoMeasureRecord for a record that vanished.
  std::vector<std::uint32_t> ranksOf(const Children& children, std::size_t count);

  // Records numbered anew: `number` gives each record of the input its place, kNoMeasureRecord for a dropped one.
  struct Placed {
    std::vector<MeasureRecord> records;
    std::vector<std::uint32_t> number;
  };

  // The records of `raw` not `dropped` in breadth-first order, each record's children together as `children` lists
  // them, with `parent`, `firstChild` and `childCount` set to the new numbers. `children` lists every record's
  // children, sorted by name, by index in `raw`; a record whose parent is dropped is never reached. The records are
  // moved out of `raw`.
  Placed place(std::vector<MeasureRecord>& raw, const Children& children, const std::vector<bool>& dropped);

  // The kept records in breadth-first order, each record's children together and sorted by name; the children of a
  // record past the child cap are folded into its remainder.
  Placed layout(std::vector<MeasureRecord>& raw, const Children& children, const MeasureOptions& options);
} // namespace luciole::measure_walk
