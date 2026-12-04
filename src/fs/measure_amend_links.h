#pragma once

#include "fs/measure_amend.h"
#include "fs/measure_splice.h"

#include <cstdint>
#include <memory>
#include <unordered_set>
#include <vector>

namespace luciole {
  // The files with several names that the folders of one amendment call counted, against the ones the table counted
  // already. Each file has one owning name in the table made: the one in the record with the lowest number, a name in
  // a record's own folder before one below it. An owner the table had from a walk or an earlier call changes only to a
  // name in a record with a lower number; the owner of a file in a folder folded away is never changed, since its
  // number is not known.
  // The files with several names an amendment has that were counted already: their sums, and how many of them are
  // symlinks or special files.
  struct CountedAgain {
    MeasureTotals totals;
    MeasureKinds kinds;
  };

  class AmendLinks {
  public:
    explicit AmendLinks(const MeasureTable& table) : m_table(table) {}

    // Takes the files of the amended folder's table. `target` is the record of the folder in the table before it is
    // renumbered, or kNoMeasureRecord for a folder only the root's list names. Gives what of its totals is files that
    // were counted already, which the root must not count again.
    CountedAgain claim(std::uint32_t target, const MeasureAmendment& amendment);

    // Decides the owners in the renumbered table `table`, takes each file off the records of the folders that do not
    // own it, and gives the set the table keeps, with record numbers of `table`; null when it has and takes none.
    std::shared_ptr<const HardLinks> settle(MeasureTable& table, const SpliceMap& map);

  private:
    struct Claim {
      std::uint32_t target = kNoMeasureRecord;
      std::uint32_t source = 0; // index in m_sources
      HardLinkEntry entry;
    };

    const MeasureTable& m_table;
    std::vector<std::shared_ptr<const MeasureTable>> m_sources;
    std::unordered_set<std::uint64_t> m_counted; // the files of this call so far
    std::vector<Claim> m_claims;
  };
} // namespace luciole
