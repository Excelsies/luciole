#pragma once

#include "fs/subtree_measure_walk.h"

namespace luciole {
  // Blocking; for a worker. Measures like measureSubtree, on ParallelTreeWalk's threads. Records are numbered
  // breadth first with each folder's children sorted by name, so a complete walk of a tree gives the same table
  // whichever thread reached what first.
  MeasureTable
  measureSubtreeParallel(const Location& root, const MeasureOptions& options, const MeasureProgress& progress = {});
} // namespace luciole
