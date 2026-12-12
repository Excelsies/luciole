// The Items of a folder node from a finished record: the names its listing shows under the rules, exact; and for a
// record whose counters do not fit its count (never read from a finished walk), every name, marked "about".
#include "browser/measured_tree.h"
#include "fs/folder_item_count.h"
#include "fs/subtree_measure_walk.h"
#include "test_check.h"
#include "workbench/measure.h"
#include "workbench/tree.h"

#include <print>
#include <string>

namespace {
  using luciole::FolderItemRules;
  using luciole::MeasureNames;
  using luciole::MeasureRecord;
  namespace wb = luciole::workbench;

  MeasureRecord recordOf(std::uint64_t items, MeasureNames names) {
    MeasureRecord record;
    record.name = "f";
    record.totals.items = items;
    record.names = names;
    return record;
  }

  // The label of a one-folder tree.
  std::string labelOf(const wb::Node& node) {
    wb::Tree tree;
    tree.root = 0;
    tree.nodes.push_back(node);
    return wb::itemsLabel(tree, 0);
  }

  void aRecordThatFitsGivesTheShownNames() {
    // 7 names; 4 hidden, 2 backups, 1 both: the four rules show 7, 3, 5 and 2.
    const auto record = recordOf(7, {.hidden = 4, .backups = 2, .hiddenBackups = 1});
    const struct {
      FolderItemRules rules;
      double shown;
    } cases[] = {
        {{.hidden = true, .backups = true}, 7},
        {{.hidden = false, .backups = true}, 3},
        {{.hidden = true, .backups = false}, 5},
        {{.hidden = false, .backups = false}, 2},
    };
    for (const auto& [rules, shown] : cases) {
      wb::Node node;
      node.folder = true;
      luciole::setFolderItems(node, record, rules);
      TEST_CHECK(node.items == shown && !node.partial);
      TEST_CHECK(labelOf(node) == (std::to_string(static_cast<int>(shown)) + " items"));
    }
  }

  // Counters that do not fit the count: more hidden names than names, both above hidden, or a counter that stopped
  // at its largest value. Every name stays in the count and the folder reads as measuring, with "about".
  void anInconsistentRecordIsMarkedAbout() {
    const MeasureNames bad[] = {
        {.hidden = 9, .backups = 0, .hiddenBackups = 0},
        {.hidden = 1, .backups = 1, .hiddenBackups = 2},
        {.hidden = luciole::kMeasureNamesFull, .backups = 0, .hiddenBackups = 0},
    };
    for (const auto& names : bad) {
      wb::Node node;
      node.folder = true;
      luciole::setFolderItems(node, recordOf(3, names), {.hidden = false, .backups = false});
      TEST_CHECK(node.items == 3 && node.partial);
      TEST_CHECK(wb::measureState(node) == wb::MeasureState::Measuring);
      TEST_CHECK(wb::approximateText(wb::measureState(node), labelOf(node)) == "about 3 items");
    }
  }
} // namespace

int main() {
  aRecordThatFitsGivesTheShownNames();
  anInconsistentRecordIsMarkedAbout();
  std::println("measured_tree_items_test passed");
  return 0;
}
