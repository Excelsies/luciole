#pragma once

#include "fs/subtree_measure_walk.h"

#include <limits>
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
  // folder's own table down to the detail depth of `table`, as if the walk of the root had entered it. The amended
  // folder shows every file it counts, and its totals are those of its own walk. Amendments that name no never-entered
  // child are ignored.
  //
  // A file with several names counts once at the root across the walk of the root and the amendments, as in one walk.
  // Each of its owners is the name in the record with the lowest number, a name in a record's own folder before one
  // below it. Where the table has an owner already, from the walk or from an earlier call, a name in a record with a
  // lower number takes it over, and a name in a folder folded away, whose number is unknown, never does. The table
  // keeps the files counted with their records, so it can in turn be amended into a table that counted some of them.
  // The amendments apply in ascending record order of their folders, folded folders by name, whatever order they
  // arrive in. A folder whose records would take the table past `recordLimit` records stays one record, which is
  // still a table of the same totals. Null when none applied, so the caller keeps `table`.
  std::shared_ptr<const MeasureTable> amendedTable(
      const MeasureTable& table, std::span<const MeasureAmendment> amendments,
      std::size_t recordLimit = std::numeric_limits<std::size_t>::max()
  );
} // namespace luciole
