#pragma once

#include "fs/subtree_measure_walk.h"

#include <memory>
#include <span>
#include <string>

namespace luciole {
  // What the walk of one folder alone says of it: the root of its table, as a replacement for the record the walk of
  // its parent left for it when the budget ended that walk before the folder was entered.
  struct MeasureAmendment {
    std::string name;
    MeasureTotals totals;
    MeasureLinked linked; // the part of `totals` that is files with several names
    MeasureFlags flags;   // truncated, unreadable, otherFilesystem and otherFilesystemBelow as that walk ended
    std::shared_ptr<const std::vector<MeasureFile>> files;
    MeasureRemainder otherFiles;
    bool hasFolders = false;                    // folders lie inside: they have no records
    std::shared_ptr<const HardLinks> hardLinks; // the files it counted that have more than one name
  };

  // The amendment a finished table of the folder `name` gives; a table without records, that is, a folder that could
  // not be measured, gives an unreadable one with nothing counted.
  MeasureAmendment amendmentOf(std::string name, const MeasureTable& table);

  // A copy of `table` where each amendment replaces the never-entered child of the root it names, kept as a record or
  // only in the folded list, and the root's totals follow. Amendments that name no never-entered child are
  // ignored. The amended folder shows every file it counts. A file with several names counts once at the root across
  // the walk of the root and the amendments, as in one walk, and the owned sums give it to the owner already in the
  // table, else to the first folder amended; the table always keeps the files counted, so it can in turn be amended
  // into a table that counted some of them. The amendments apply in ascending record order of their folders, folded
  // folders by name, whatever order they arrive in; an owner chosen by an earlier call stays. Null when none applied,
  // so the caller keeps `table`.
  std::shared_ptr<const MeasureTable>
  amendedTable(const MeasureTable& table, std::span<const MeasureAmendment> amendments);
} // namespace luciole
