#pragma once

#include "fs/subtree_measure_walk.h"

#include <memory>
#include <span>
#include <string>

namespace luciole {
  // What the walk of one folder alone says of it, as a replacement for the record the walk of its parent left for it
  // when the budget ended that walk before the folder was entered. The table of a folder that could not be measured,
  // or none, makes the folder unreadable with nothing counted.
  struct MeasureAmendment {
    std::string name;
    std::shared_ptr<const MeasureTable> table;
  };

  // A copy of `table` where each amendment replaces the never-entered child of the root it names, kept as a record or
  // only in the folded list, and the root's totals follow. A kept record takes the stamp and the records of the
  // folder's own table down to the detail depth of `table`, as if the walk of the root had entered it, unless the
  // folder counted a file with several names that the table had counted already: it then stays one record without
  // folders below it. Amendments that name no never-entered child are ignored. The amended folder shows every file it
  // counts. A file with several names counts once at the root across
  // the walk of the root and the amendments, as in one walk, and the owned sums give it to the owner already in the
  // table, else to the first folder amended; the table always keeps the files counted, so it can in turn be amended
  // into a table that counted some of them. The amendments apply in ascending record order of their folders, folded
  // folders by name, whatever order they arrive in; an owner chosen by an earlier call stays. Null when none applied,
  // so the caller keeps `table`.
  std::shared_ptr<const MeasureTable>
  amendedTable(const MeasureTable& table, std::span<const MeasureAmendment> amendments);
} // namespace luciole
