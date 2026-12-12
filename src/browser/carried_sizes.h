#pragma once

#include "browser/workbench_snapshot.h"
#include "fs/folded_children.h"
#include "workbench/tree.h"

#include <memory>

namespace luciole {
  // While the second pass of a folder runs, the folders its first walk never entered would read blank again. Gives each
  // of them, in `tree` and in `folded`, the size `previous` showed for the folder of that name, and moves the root's
  // size and the folded remainder by the files with one name the folder gains over what the new walk counted in it. A
  // folder `previous` showed with a smaller part of them than that is not carried. Folders `previous` showed nothing
  // for stay as they are. A folder's Items count is carried only when `now` shows hidden names and backups as
  // `previous` did: a count made under other rules stays unknown, and the folder keeps its partial mark.
  void carryPreviousSizes(
      workbench::Tree& tree, std::shared_ptr<const FoldedChildren>& folded, const WorkbenchSnapshot& previous,
      const workbench::LayoutSettings& now
  );
} // namespace luciole
