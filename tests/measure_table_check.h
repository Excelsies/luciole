#pragma once

#include "fs/subtree_measure_walk.h"
#include "test_check.h"

// The rules every MeasureTable keeps, whether a walk made it or an amendment did.
namespace luciole::test {
  // The rules of a table: parents first, a folder's children together and sorted by name, breadth-first numbers, no
  // group over the cap, and nothing below the detail depth.
  inline void checkInvariants(const MeasureTable& table, const MeasureOptions& options) {
    TEST_CHECK(!table.records.empty() && table.records[0].parent == luciole::kNoMeasureRecord);
    std::uint32_t next = 1; // the children of the records, in record order, tile the numbers after the root
    for (std::uint32_t i = 0; i < table.records.size(); ++i) {
      const auto& record = table.records[i];
      TEST_CHECK(i == 0 || (record.parent < i && record.depth == table.records[record.parent].depth + 1));
      TEST_CHECK(record.childCount <= options.childCap && record.depth <= options.detailDepth);
      if (record.childCount > 0) {
        TEST_CHECK(record.firstChild == next);
        next += record.childCount;
      }
      for (auto c = record.firstChild; c < record.firstChild + record.childCount; ++c) {
        TEST_CHECK(c < table.records.size() && table.records[c].parent == i);
        TEST_CHECK(c == record.firstChild || table.records[c - 1].name < table.records[c].name);
      }
      if (record.depth == options.detailDepth) {
        TEST_CHECK(record.childCount == 0 && record.otherDirectories.count == 0 && record.folded == nullptr);
      }
    }
    TEST_CHECK(next == table.records.size());
  }
} // namespace luciole::test
