#pragma once

#include "browser/workbench_snapshot.h"
#include "workbench/measure.h"

#include <cmath>

namespace luciole::test {
  // Whether the pieces of every expanded folder add up to the folder: its entries' areas to its own.
  inline bool piecesAddUp(const luciole::WorkbenchSnapshot& snapshot) {
    const auto& tree = snapshot.tree;
    for (luciole::workbench::NodeId id = 0; id < tree.nodes.size(); ++id) {
      const auto kids = luciole::workbench::children(tree, id);
      if (kids.empty() || tree.nodes[id].truncated || tree.nodes[id].partial) {
        continue;
      }
      double sum = 0;
      for (const auto kid : kids) {
        sum += luciole::workbench::areaValue(tree, kid, luciole::WorkbenchMeasure::Bytes);
      }
      if (std::abs(sum - luciole::workbench::areaValue(tree, id, luciole::WorkbenchMeasure::Bytes)) > 0.5) {
        return false;
      }
    }
    return true;
  }
} // namespace luciole::test
