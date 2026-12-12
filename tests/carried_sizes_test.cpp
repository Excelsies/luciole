#include "browser/carried_sizes.h"
#include "test_check.h"
#include "workbench/measure.h"

#include <algorithm>
#include <memory>
#include <string>
#include <tuple>
#include <vector>

namespace {
  using luciole::FoldedChildren;
  using luciole::Location;
  using luciole::WorkbenchSnapshot;
  using luciole::workbench::kNoNode;
  using luciole::workbench::Node;
  using luciole::workbench::NodeId;
  using luciole::workbench::Tree;

  struct Child {
    std::string name;
    Node node;
  };

  // A snapshot of the folder /r: the children as nodes, a nameless remainder node when `rest` is given, and the
  // folded list.
  WorkbenchSnapshot snapshotOf(
      const std::vector<Child>& children, std::shared_ptr<const FoldedChildren> folded = nullptr, double rest = -1,
      const std::string& place = "/r"
  ) {
    Tree tree;
    tree.root = 0;
    tree.nodes.push_back({.name = "r", .folder = true});
    std::vector<luciole::WorkbenchShare> shares;
    std::vector<NodeId> ids;
    for (const auto& child : children) {
      auto node = child.node;
      node.name = child.name;
      node.folder = true;
      node.parent = 0;
      tree.nodes[0].bytes += node.bytes;
      ids.push_back(static_cast<NodeId>(tree.nodes.size()));
      shares.push_back({.name = child.name, .id = ids.back(), .share = 0});
      tree.nodes.push_back(node);
    }
    if (rest >= 0) {
      ids.push_back(static_cast<NodeId>(tree.nodes.size()));
      tree.nodes.push_back({.name = "", .parent = 0, .bytes = rest, .folder = true});
      tree.nodes[0].bytes += rest;
    }
    tree.nodes[0].firstChild = 0;
    tree.nodes[0].childCount = static_cast<std::uint32_t>(ids.size());
    tree.children = std::move(ids);
    std::ranges::sort(shares, {}, &luciole::WorkbenchShare::name);
    return {
        .serial = 1,
        .location = Location::fromPath(place),
        .settings = {},
        .tree = std::move(tree),
        .jump = {},
        .jumpLocations = {},
        .shares = std::move(shares),
        .total = 0,
        .error = std::nullopt,
        .notMeasured = false,
        .folded = std::move(folded),
    };
  }

  std::shared_ptr<const FoldedChildren>
  listOf(const std::vector<std::tuple<std::string, double, std::uint8_t, double, double, double, double>>& items) {
    auto list = std::make_shared<FoldedChildren>();
    for (const auto& [name, bytes, flags, owned, ownedFiles, single, singleFiles] : items) {
      list->names += name;
      list->entries.push_back(
          {.apparentBytes = static_cast<std::uint64_t>(bytes),
           .allocatedBytes = 0,
           .ownedBytes = static_cast<std::uint64_t>(owned),
           .ownedFiles = static_cast<std::uint64_t>(ownedFiles),
           .singleBytes = static_cast<std::uint64_t>(single),
           .singleFiles = static_cast<std::uint64_t>(singleFiles),
           .nameEnd = static_cast<std::uint32_t>(list->names.size()),
           .flags = flags}
      );
    }
    return list;
  }

  // Folded folders with no file of several names, owning what they hold: {name, bytes, flags, owned, ownedFiles}.
  std::shared_ptr<const FoldedChildren>
  listOf(const std::vector<std::tuple<std::string, double, std::uint8_t, double, double>>& items) {
    std::vector<std::tuple<std::string, double, std::uint8_t, double, double, double, double>> all;
    all.reserve(items.size());
    for (const auto& [name, bytes, flags, owned, ownedFiles] : items) {
      all.emplace_back(name, bytes, flags, owned, ownedFiles, owned, ownedFiles);
    }
    return listOf(all);
  }

  // Folded folders that own all the bytes they hold and no file counted: {name, bytes, flags}.
  std::shared_ptr<const FoldedChildren>
  listOf(const std::vector<std::tuple<std::string, double, std::uint8_t>>& items) {
    std::vector<std::tuple<std::string, double, std::uint8_t, double, double>> all;
    all.reserve(items.size());
    for (const auto& [name, bytes, flags] : items) {
      all.emplace_back(name, bytes, flags, bytes, 0);
    }
    return listOf(all);
  }

  constexpr std::uint8_t kNever = FoldedChildren::kNotEntered | FoldedChildren::kTruncated;

  // A tree node for a folder the walk never entered.
  Child never(const std::string& name) {
    Node node;
    node.lowerBound = true;
    node.notEntered = true;
    return {name, node};
  }
  Child sized(const std::string& name, double bytes, bool cut = false) {
    Node node;
    node.bytes = bytes;
    node.files = 3;
    node.items = 3;
    node.lowerBound = cut;
    return {name, node};
  }

  // Carries with the settings `previous` was made under, unless others are given.
  void carry(
      luciole::workbench::Tree& tree, std::shared_ptr<const FoldedChildren>& folded, const WorkbenchSnapshot& previous,
      const luciole::workbench::LayoutSettings& now
  ) {
    luciole::carryPreviousSizes(tree, folded, previous, now);
  }
  void carry(
      luciole::workbench::Tree& tree, std::shared_ptr<const FoldedChildren>& folded, const WorkbenchSnapshot& previous
  ) {
    luciole::carryPreviousSizes(tree, folded, previous, previous.settings);
  }

  // The cell of a folder, and the root's size, in the snapshot that `tree` and `folded` make.
  std::string cellOf(const Tree& tree, const std::shared_ptr<const FoldedChildren>& folded, const std::string& name) {
    auto snapshot = snapshotOf({});
    snapshot.tree = tree;
    snapshot.folded = folded;
    for (NodeId id = 1; id < tree.nodes.size(); ++id) {
      if (!tree.nodes[id].name.empty()) {
        snapshot.shares.push_back({.name = tree.nodes[id].name, .id = id, .share = 0});
      }
    }
    std::ranges::sort(snapshot.shares, {}, &luciole::WorkbenchShare::name);
    return snapshot.folderSizeText(name);
  }

  // Folders shown with a size before keep it, whether the new tree names them or folds them, and whether the old one
  // named or folded them.
  void sizesCarried() {
    const auto previous = snapshotOf(
        {sized("a", 1000), sized("b", 2048, true), sized("c", 4096)},
        listOf({{"d", 3072, 0}, {"e", 1024, FoldedChildren::kTruncated}, {"f", 0, kNever}}), 5000
    );
    auto tree = snapshotOf(
                    {never("a"), never("b"), never("c"), sized("x", 10)},
                    listOf({{"d", 0, kNever}, {"e", 0, kNever}, {"f", 0, kNever}, {"g", 0, kNever}}), 0
    )
                    .tree;
    auto folded = listOf({{"d", 0, kNever}, {"e", 0, kNever}, {"f", 0, kNever}, {"g", 0, kNever}});
    const double before = tree.nodes[tree.root].bytes;
    carry(tree, folded, previous);
    TEST_CHECK(cellOf(tree, folded, "a") == "1000 bytes");
    TEST_CHECK(cellOf(tree, folded, "b") == "≥ 2.0 KiB");
    TEST_CHECK(cellOf(tree, folded, "c") == "4.0 KiB");
    TEST_CHECK(cellOf(tree, folded, "x") == "10 bytes");
    TEST_CHECK(cellOf(tree, folded, "d") == "3.0 KiB");
    TEST_CHECK(cellOf(tree, folded, "e") == "≥ 1.0 KiB");
    TEST_CHECK(cellOf(tree, folded, "f").empty() && cellOf(tree, folded, "g").empty()); // nothing was shown
    const auto& a = tree.nodes[tree.children[tree.nodes[tree.root].firstChild]];
    TEST_CHECK(a.name == "a" && a.bytes == 1000 && !a.notEntered && !a.lowerBound);
    // The root and the folded remainder moved by what the folders gained: 1000 + 2048 + 4096 and 3072 + 1024.
    TEST_CHECK(tree.nodes[tree.root].bytes == before + 1000 + 2048 + 4096 + 3072 + 1024);
    const auto remainder = tree.children.back();
    TEST_CHECK(tree.nodes[remainder].name.empty() && tree.nodes[remainder].bytes == 3072 + 1024);
  }

  // The root follows its rows: its file count moves with theirs, and it is a lower bound only while a folder is not
  // known or a row is one.
  void rootFollowsTheRows() {
    const auto previous = snapshotOf({sized("a", 1000), sized("b", 2000)});
    const auto carried = [&](const std::vector<Child>& rows, const WorkbenchSnapshot& before) {
      auto tree = snapshotOf(rows).tree;
      tree.nodes[tree.root].lowerBound = true; // the new first walk was cut
      std::shared_ptr<const FoldedChildren> none;
      carry(tree, none, before);
      return tree;
    };
    const auto exact = carried({never("a"), never("b")}, previous);
    const auto& root = exact.nodes[exact.root];
    TEST_CHECK(!root.lowerBound && root.bytes == 3000 && root.files == 6); // two rows of three files
    const auto unknown = carried({never("a"), never("z")}, previous);
    TEST_CHECK(unknown.nodes[unknown.root].lowerBound && unknown.nodes[unknown.root].files == 3);
    const auto cut = snapshotOf({sized("a", 1000), sized("b", 2000, true)});
    TEST_CHECK(carried({never("a"), never("b")}, cut).nodes[0].lowerBound);
    // A row the new walk entered and cut keeps the root a lower bound too.
    TEST_CHECK(carried({never("a"), sized("c", 5, true)}, previous).nodes[0].lowerBound);
  }

  // A folded folder the new walk entered and cut keeps the root a lower bound, though every never-entered folder is
  // carried and the old root was exact.
  void foldedCutKeepsTheRootLower() {
    const auto previous = snapshotOf({sized("a", 1000)});
    for (const auto flag : {FoldedChildren::kTruncated, FoldedChildren::kUnreadable}) {
      auto tree = snapshotOf({never("a")}).tree;
      tree.nodes[tree.root].lowerBound = true;
      auto folded = listOf({{"d", 100, flag}});
      carry(tree, folded, previous);
      TEST_CHECK(tree.nodes[tree.root].lowerBound);
    }
    auto tree = snapshotOf({never("a")}).tree;
    tree.nodes[tree.root].lowerBound = true;
    auto whole = listOf({{"d", 100, 0}});
    carry(tree, whole, previous);
    TEST_CHECK(!tree.nodes[tree.root].lowerBound); // a whole folded folder does not
  }

  // A tree node for a mount point: listed, never entered, a lower bound by construction.
  Child mount(const std::string& name) {
    Node node;
    node.lowerBound = true;
    node.otherFilesystem = true;
    return {name, node};
  }

  // A mount point among the root's rows, kept or folded, does not keep the root a lower bound once every folder never
  // entered is carried; a folder cut for another reason still does.
  void mountChildDoesNotCutTheRoot() {
    const auto previous = snapshotOf({sized("a", 1000)});
    {
      auto tree = snapshotOf({never("a"), mount("m")}).tree;
      tree.nodes[tree.root].lowerBound = true;
      std::shared_ptr<const FoldedChildren> none;
      carry(tree, none, previous);
      TEST_CHECK(!tree.nodes[tree.root].lowerBound);
    }
    {
      auto tree = snapshotOf({never("a"), mount("m"), sized("c", 5, true)}).tree;
      tree.nodes[tree.root].lowerBound = true;
      std::shared_ptr<const FoldedChildren> none;
      carry(tree, none, previous);
      TEST_CHECK(tree.nodes[tree.root].lowerBound); // the row that was cut still counts
    }
    const std::uint8_t mounted = FoldedChildren::kTruncated | FoldedChildren::kOtherFilesystem;
    {
      auto tree = snapshotOf({never("a")}).tree;
      tree.nodes[tree.root].lowerBound = true;
      auto folded = listOf({{"m", 0, mounted}});
      carry(tree, folded, previous);
      TEST_CHECK(!tree.nodes[tree.root].lowerBound);
    }
    {
      auto tree = snapshotOf({never("a")}).tree;
      tree.nodes[tree.root].lowerBound = true;
      auto folded = listOf({{"m", 0, mounted}, {"d", 100, FoldedChildren::kTruncated}});
      carry(tree, folded, previous);
      TEST_CHECK(tree.nodes[tree.root].lowerBound);
    }
  }

  // A tree node for a folder that shows its size and has another filesystem below it.
  Child marked(const std::string& name, double bytes) {
    auto child = sized(name, bytes);
    child.node.otherFilesystemBelow = true;
    return child;
  }

  // The mark travels with the number a folder shows: into the carried row, the folded entry, the remainder and the
  // root; a folder without it adds none.
  void markCarriesWithTheSizes() {
    constexpr std::uint8_t kBelow = FoldedChildren::kOtherFilesystemBelow;
    const auto previous =
        snapshotOf({marked("a", 1000), sized("b", 500)}, listOf({{"d", 3072, kBelow}, {"e", 1024, 0}}), 4096);
    { // kept rows
      auto tree = snapshotOf({never("a"), never("b")}).tree;
      std::shared_ptr<const FoldedChildren> none;
      carry(tree, none, previous);
      TEST_CHECK(tree.nodes[1].otherFilesystemBelow && !tree.nodes[2].otherFilesystemBelow);
      TEST_CHECK(tree.nodes[tree.root].otherFilesystemBelow && !tree.nodes[tree.root].lowerBound);
    }
    { // only the folder without the mark
      auto tree = snapshotOf({never("b")}).tree;
      std::shared_ptr<const FoldedChildren> none;
      carry(tree, none, previous);
      TEST_CHECK(!tree.nodes[tree.root].otherFilesystemBelow);
    }
    { // folded entries and their remainder
      auto tree = snapshotOf({}, nullptr, 0).tree;
      auto folded = listOf({{"d", 0, kNever}, {"e", 0, kNever}});
      carry(tree, folded, previous);
      TEST_CHECK((folded->find("d")->flags & kBelow) != 0 && (folded->find("e")->flags & kBelow) == 0);
      TEST_CHECK(tree.nodes[tree.root].otherFilesystemBelow && tree.nodes[tree.children.back()].otherFilesystemBelow);
    }
    { // a folded entry carried from a kept row
      auto tree = snapshotOf({}, nullptr, 0).tree;
      auto folded = listOf({{"a", 0, kNever}});
      carry(tree, folded, previous);
      TEST_CHECK((folded->find("a")->flags & kBelow) != 0 && tree.nodes[tree.root].otherFilesystemBelow);
    }
  }

  // A tree node for a folder that shows its `du` bytes and files, `linked` and `linkedFiles` of them files that
  // have names in other folders too.
  Child sharing(const std::string& name, double bytes, double linked, double files, double linkedFiles) {
    auto child = sized(name, bytes, false);
    child.node.linkedBytes = linked;
    child.node.files = files;
    child.node.linkedFiles = linkedFiles;
    return child;
  }

  double rootArea(const Tree& tree) {
    return luciole::workbench::areaValue(tree, tree.root, luciole::WorkbenchMeasure::Bytes);
  }

  // Two folders never entered by the new walk both hold file F (400 bytes). Each carried folder adds only its files
  // with one name to the root, whether the folders are kept rows, folded entries, or one of each, so F is left out of
  // the root, which reads as a lower bound, and each folder keeps its own `du`.
  void sharedFileStaysOutOfTheRoot() {
    auto old = snapshotOf(
        {sharing("a", 1000, 400, 4, 1), sharing("b", 900, 400, 3, 1)},
        listOf({{"d", 1000, 0, 1000, 4, 600, 3}, {"e", 900, 0, 500, 2, 500, 2}}), 0
    );
    old.tree.nodes[old.tree.root].lowerBound = true; // the old walk was cut too
    const auto foldedNever = [] { return listOf({{"d", 0, kNever}, {"e", 0, kNever}}); };

    { // two kept rows
      auto tree = snapshotOf({never("a"), never("b")}, nullptr, 0).tree;
      tree.nodes[tree.root].lowerBound = true;
      std::shared_ptr<const FoldedChildren> none;
      carry(tree, none, old);
      TEST_CHECK(cellOf(tree, none, "a") == "1000 bytes" && cellOf(tree, none, "b") == "900 bytes");
      const auto& root = tree.nodes[tree.root];
      TEST_CHECK(root.bytes == 1100 && root.files == 5); // 600 and 500 bytes with one name
      TEST_CHECK(root.sharedBytes == 0 && root.sharedFiles == 0 && rootArea(tree) == 1100);
      TEST_CHECK(tree.nodes[1].sharedBytes == 400 && tree.nodes[1].linkedBytes == 400); // a's area is 600
      TEST_CHECK(root.lowerBound);
    }
    { // two folded entries, and their remainder
      auto tree = snapshotOf({}, nullptr, 0).tree;
      tree.nodes[tree.root].lowerBound = true;
      auto folded = foldedNever();
      carry(tree, folded, old);
      TEST_CHECK(cellOf(tree, folded, "d") == "1000 bytes" && cellOf(tree, folded, "e") == "900 bytes");
      const auto& root = tree.nodes[tree.root];
      const auto& rest = tree.nodes[tree.children.back()];
      TEST_CHECK(root.bytes == 1100 && root.files == 5 && rest.name.empty() && rest.bytes == 1100 && rest.files == 5);
      TEST_CHECK(rootArea(tree) == 1100);
      TEST_CHECK(folded->find("d")->ownedBytes == 600 && folded->find("e")->ownedBytes == 500);
      TEST_CHECK(root.lowerBound);
    }
    { // one kept row, one folded entry
      auto tree = snapshotOf({never("a")}, nullptr, 0).tree;
      tree.nodes[tree.root].lowerBound = true;
      auto folded = listOf({{"e", 0, kNever}});
      carry(tree, folded, old);
      TEST_CHECK(cellOf(tree, folded, "a") == "1000 bytes" && cellOf(tree, folded, "e") == "900 bytes");
      const auto& root = tree.nodes[tree.root];
      TEST_CHECK(root.bytes == 1100 && root.files == 5 && rootArea(tree) == 1100);
      TEST_CHECK(tree.nodes[tree.children.back()].bytes == 500);
      TEST_CHECK(root.lowerBound);
    }
  }

  // The old table gave file F (400 bytes) to `a`, and the folded entry `b` shares it. The new walk enters `c`, which
  // does not hold F, while `a` is carried: F is not in the new root, so the root cannot read as exact.
  void sharedFileHeldOnlyByACarriedFolderKeepsTheRootLower() {
    auto old = snapshotOf({sharing("a", 1000, 400, 4, 1)}, listOf({{"b", 900, 0, 500, 2, 500, 2}}), 500);
    old.tree.nodes[old.tree.root].linkedBytes = 400; // F counts once at the root
    old.tree.nodes[old.tree.root].linkedFiles = 1;
    TEST_CHECK(!old.tree.nodes[old.tree.root].lowerBound);
    auto tree = snapshotOf({never("a"), sized("c", 900)}).tree;
    tree.nodes[tree.root].lowerBound = true;
    std::shared_ptr<const FoldedChildren> none;
    carry(tree, none, old);
    TEST_CHECK(tree.nodes[tree.root].lowerBound);
  }

  // A row kept from an entry the old table folded takes the files the entry owned, as the root does, so the files of
  // the rows still add up to the root's.
  void rowFromFoldedEntryCountsItsFiles() {
    const auto old = snapshotOf({}, listOf({{"d", 1000, 0, 700, 4}, {"e", 900, 0, 500, 2}}), 0);
    auto tree = snapshotOf({never("d"), never("e"), sized("x", 10)}).tree;
    tree.nodes[tree.root].files = 3; // what the walk counted: x
    std::shared_ptr<const FoldedChildren> none;
    carry(tree, none, old);
    double rows = 0;
    for (const auto child : tree.children) {
      rows += tree.nodes[child].files;
    }
    TEST_CHECK(tree.nodes[1].files == 4 && tree.nodes[2].files == 2 && tree.nodes[3].files == 3);
    TEST_CHECK(tree.nodes[tree.root].files == 4 + 2 + 3 && rows == tree.nodes[tree.root].files);
  }

  // A folder the new walk held with more counted than the earlier snapshot showed keeps what it counted, as a lower
  // bound, and the root does not fall to the smaller size; a larger earlier size is carried as before.
  void aHeldFolderAboveTheEarlierSizeIsNotCarried() {
    const auto previous =
        snapshotOf({sized("a", 1024), sized("b", 8192)}, listOf({{"d", 1024, 0}, {"e", 8192, 0}}), 9216);
    Node held;
    held.bytes = 2048;
    held.files = 5;
    held.lowerBound = true;
    held.notEntered = true;
    auto tree = snapshotOf({{"a", held}, {"b", held}}, nullptr, 6144).tree;
    auto folded = listOf({{"d", 3072, kNever}, {"e", 3072, kNever}});
    tree.nodes[tree.root].lowerBound = true; // the new walk was cut
    const double before = tree.nodes[tree.root].bytes;
    carry(tree, folded, previous);
    TEST_CHECK(cellOf(tree, folded, "a") == "≥ 2.0\u00a0KiB"); // 1 KiB earlier is below what is counted now
    TEST_CHECK(tree.nodes[1].notEntered && tree.nodes[1].bytes == 2048);
    TEST_CHECK(cellOf(tree, folded, "b") == "8.0\u00a0KiB"); // 8 KiB earlier is above
    TEST_CHECK(cellOf(tree, folded, "d") == "≥ 3.0\u00a0KiB");
    TEST_CHECK(cellOf(tree, folded, "e") == "8.0\u00a0KiB");
    // Only the larger rows moved the root: b gained 6 KiB and the remainder's e gained 5 KiB.
    TEST_CHECK(tree.nodes[tree.root].bytes == before + 6144 + 5120);
    TEST_CHECK(tree.nodes[tree.root].lowerBound);
  }

  // A folder the old snapshot also knew nothing of stays blank.
  void blankStaysBlank() {
    auto tree = snapshotOf({never("a")}).tree;
    std::shared_ptr<const FoldedChildren> none;
    carry(tree, none, snapshotOf({never("a")}));
    TEST_CHECK(tree.nodes[1].notEntered && tree.nodes[1].bytes == 0);
  }

  // A folder's Items count carries with its size while the rules of the count are the ones it was made under; after a
  // change of Show hidden or Hide backups it stays unknown and partial until the folder's record arrives.
  void itemsCarryOnlyUnderTheSameRules() {
    const auto previous = snapshotOf({sized("a", 1000)}); // 3 items, under show hidden off and backups on
    for (const auto& [hidden, backups, carried] :
         {std::tuple{false, true, true}, {true, true, false}, {false, false, false}}) {
      auto tree = snapshotOf({never("a")}).tree;
      TEST_CHECK(!tree.nodes[1].partial); // as a final table leaves a folder it did not enter
      std::shared_ptr<const FoldedChildren> none;
      luciole::workbench::LayoutSettings now;
      now.showHidden = hidden;
      now.showBackups = backups;
      carry(tree, none, previous, now);
      TEST_CHECK(tree.nodes[1].bytes == 1000 && !tree.nodes[1].notEntered); // the size is carried under any rules
      TEST_CHECK(tree.nodes[1].items == (carried ? 3 : 0));
      TEST_CHECK(tree.nodes[1].partial == !carried);
    }
  }
} // namespace

int main() {
  sizesCarried();
  blankStaysBlank();
  rootFollowsTheRows();
  foldedCutKeepsTheRootLower();
  mountChildDoesNotCutTheRoot();
  markCarriesWithTheSizes();
  sharedFileStaysOutOfTheRoot();
  sharedFileHeldOnlyByACarriedFolderKeepsTheRootLower();
  rowFromFoldedEntryCountsItsFiles();
  aHeldFolderAboveTheEarlierSizeIsNotCarried();
  itemsCarryOnlyUnderTheSameRules();
  return 0;
}
