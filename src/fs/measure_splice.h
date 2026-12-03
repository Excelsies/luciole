#pragma once

#include "fs/subtree_measure_walk.h"

#include <cstdint>
#include <memory>
#include <span>

namespace luciole {
  // A folder's own table, given to the record of that folder in the table of the folder above.
  struct MeasureSplice {
    std::uint32_t target = 0; // a record with no children, above the table's detail depth
    std::shared_ptr<const MeasureTable> source;
  };

  // Puts into `table`, below each target, the records of its source down to the table's detail depth, and numbers
  // every record anew as a walk does: parents first, each folder's children together and sorted by name, breadth
  // first. The records of a source at the detail depth have no children; one that held folders says so in
  // `foldersOmitted`. Only the records and their numbers change: the totals are the caller's. Throws std::logic_error
  // for a target that is not a childless record above the detail depth or a source without records.
  void spliceRecords(MeasureTable& table, std::span<const MeasureSplice> splices);
} // namespace luciole
