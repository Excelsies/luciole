#pragma once

#include "browser/workbench_snapshot.h"
#include "workbench/tree.h"

#include <span>

namespace luciole {
  // The tree with every refreshed child applied in one copy, and the root's totals moved accordingly; a tree without
  // a root is left as it is. `showHidden` is the rule of the folder's Items count: a hidden child is not an item
  // while it is false.
  workbench::Tree graftAll(workbench::Tree tree, std::span<const WorkbenchRefresh> refreshed, bool showHidden);
} // namespace luciole
