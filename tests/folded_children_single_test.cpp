// The files with one name a folded entry keeps are what its size has beyond its files with several names, and never
// wrap around when the two disagree.
#include "fs/subtree_measure_walk.h"
#include "test_check.h"

#include <vector>

namespace {
  luciole::MeasureRecord record(
      const char* name, std::uint64_t bytes, std::uint64_t files, std::uint64_t linkedBytes, std::uint64_t linkedFiles
  ) {
    luciole::MeasureRecord result;
    result.name = name;
    result.totals.apparentBytes = bytes;
    result.totals.files = files;
    result.linked.apparentBytes = linkedBytes;
    result.linked.files = linkedFiles;
    return result;
  }

  void singleIsWhatLinkedLeaves() {
    const std::vector<luciole::MeasureRecord> records{record("a", 1000, 4, 400, 1)};
    const auto list = luciole::foldedChildren(records, {0}, false);
    TEST_CHECK(list->find("a")->singleBytes == 600 && list->find("a")->singleFiles == 3);
  }

  void singleStopsAtZero() {
    const std::vector<luciole::MeasureRecord> records{record("a", 100, 1, 400, 2)};
    const auto list = luciole::foldedChildren(records, {0}, false);
    TEST_CHECK(list->find("a")->singleBytes == 0 && list->find("a")->singleFiles == 0);
  }
} // namespace

int main() {
  singleIsWhatLinkedLeaves();
  singleStopsAtZero();
  return 0;
}
