#pragma once

#include "fs/subtree_measure_walk.h"

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace luciole {
  // A folder's own table, given to the record of that folder in the table of the folder above.
  struct MeasureSplice {
    std::uint32_t target = 0; // a record with no children, above the table's detail depth
    std::shared_ptr<const MeasureTable> source;
  };

  // Where the records went: the records of the table before the splice keep their number as the index of `number`, and
  // a spliced record follows them in the order of its source.
  class SpliceMap {
  public:
    // The record standing for `record` of the source spliced at `target`, and whether it is that record itself and not
    // the nearest one above it that the splice kept. `target` is a number before the splice; a target that was not
    // spliced stands for its whole source.
    struct Place {
      std::uint32_t record = kNoMeasureRecord;
      bool exact = false;
    };
    Place placeOf(std::uint32_t target, const MeasureTable& source, std::uint32_t record) const;
    // The number after the splice of a record before it.
    std::uint32_t numberOf(std::uint32_t record) const { return number.empty() ? record : number[record]; }

    struct Part {
      std::uint32_t target = 0;
      std::uint32_t base = 0;  // the number of the first spliced record, before renumbering
      std::uint32_t count = 0; // records of the source taken, its root included
    };
    std::vector<std::uint32_t> number; // empty when no record was renumbered
    std::vector<Part> parts;           // by target
  };

  // Puts into `table`, below each target, the records of its source down to the table's detail depth, and numbers
  // every record anew as a walk does: parents first, each folder's children together and sorted by name, breadth
  // first. The records of a source at the detail depth have no children; one that held folders says so in
  // `foldersOmitted`. Only the records and their numbers change: the totals are the caller's. Throws std::logic_error
  // for a target that is not a childless record above the detail depth or a source without records.
  SpliceMap spliceRecords(MeasureTable& table, std::span<const MeasureSplice> splices);
} // namespace luciole
