// A refresh carries the earlier sizes of folders the new walk held. The root reads as exact when the earlier root was
// exact and the new root already counts every file with several names the earlier root counted: no such file then
// lives only in the carried folders. Otherwise it stays a lower bound.
#include "browser/carried_sizes.h"
#include "fs/folded_children.h"
#include "test_check.h"

#include <memory>
#include <string>
#include <vector>

namespace {
  using luciole::FoldedChildren;
  using luciole::Location;
  using luciole::WorkbenchSnapshot;
  using luciole::workbench::Node;
  using luciole::workbench::NodeId;
  using luciole::workbench::Tree;

  struct Child {
    std::string name;
    Node node;
  };

  // The folder /r with the children as nodes; the root has the given totals of files with several names.
  Tree treeOf(const std::vector<Child>& children, double rootLinkedBytes, double rootLinkedFiles) {
    Tree tree;
    tree.root = 0;
    tree.nodes.push_back({.name = "r", .folder = true});
    for (const auto& child : children) {
      auto node = child.node;
      node.name = child.name;
      node.folder = true;
      node.parent = 0;
      tree.nodes[0].bytes += node.bytes;
      tree.nodes[0].files += node.files;
      tree.children.push_back(static_cast<NodeId>(tree.nodes.size()));
      tree.nodes.push_back(node);
    }
    tree.nodes[0].childCount = static_cast<std::uint32_t>(tree.children.size());
    tree.nodes[0].linkedBytes = rootLinkedBytes;
    tree.nodes[0].linkedFiles = rootLinkedFiles;
    return tree;
  }

  WorkbenchSnapshot snapshotOf(Tree tree) {
    std::vector<luciole::WorkbenchShare> shares;
    shares.reserve(tree.children.size());
    for (const auto id : tree.children) {
      shares.push_back({.name = tree.nodes[id].name, .id = id, .share = 0});
    }
    std::ranges::sort(shares, {}, &luciole::WorkbenchShare::name);
    return {
        .serial = 1,
        .location = Location::fromPath("/r"),
        .settings = {},
        .tree = std::move(tree),
        .jump = {},
        .jumpLocations = {},
        .shares = std::move(shares),
        .total = 0,
        .error = std::nullopt,
        .notMeasured = false,
        .folded = nullptr,
    };
  }

  // A folder of `bytes` and `files`, of which `linked` bytes in `linkedFiles` files have names in other folders too.
  Child folder(const std::string& name, double bytes, double files, double linked, double linkedFiles) {
    Node node;
    node.bytes = bytes;
    node.files = files;
    node.linkedBytes = linked;
    node.linkedFiles = linkedFiles;
    return {name, node};
  }

  Child held(const std::string& name) {
    Node node;
    node.notEntered = true;
    node.lowerBound = true;
    return {name, node};
  }

  // The earlier measure of a (1000 bytes, 400 of them file F) and b (900 bytes, F too): F counts once at the root.
  WorkbenchSnapshot earlier(bool exact) {
    auto tree = treeOf({folder("a", 1000, 4, 400, 1), folder("b", 900, 3, 400, 1)}, 400, 1);
    tree.nodes[0].lowerBound = !exact;
    return snapshotOf(std::move(tree));
  }

  Tree carried(Tree now, const WorkbenchSnapshot& before) {
    now.nodes[now.root].lowerBound = true; // the new walk was cut
    std::shared_ptr<const FoldedChildren> none;
    luciole::carryPreviousSizes(now, none, before, before.settings);
    return now;
  }

  // The new walk entered b, which holds F, and held a: every file with several names is counted in the root already.
  void sharedWithAnEnteredFolderKeepsTheRootExact() {
    const auto tree = carried(treeOf({held("a"), folder("b", 900, 3, 400, 1)}, 400, 1), earlier(true));
    const auto& root = tree.nodes[tree.root];
    TEST_CHECK(root.bytes == 1500 && root.files == 6 && !root.lowerBound); // the true total is 1500
    TEST_CHECK(tree.nodes[1].bytes == 1000 && !tree.nodes[1].notEntered);
  }

  // The same, with the entered folder b folded into the remainder: its list entry keeps the files with one name, and
  // the root counts F through it.
  void sharedWithAFoldedFolderKeepsTheRootExact() {
    auto tree = treeOf({held("a")}, 400, 1);
    tree.nodes.push_back({.name = "", .parent = 0, .bytes = 900, .files = 3, .folder = true});
    tree.children.push_back(static_cast<NodeId>(tree.nodes.size() - 1));
    tree.nodes[0].childCount = 2;
    tree.nodes[0].bytes = 900;
    tree.nodes[0].files = 3;
    tree.nodes[0].lowerBound = true;
    auto folded = std::make_shared<FoldedChildren>();
    folded->names = "b";
    folded->entries.push_back(
        {.apparentBytes = 900,
         .ownedBytes = 500,
         .ownedFiles = 2,
         .singleBytes = 500,
         .singleFiles = 2,
         .nameEnd = 1,
         .flags = 0}
    );
    std::shared_ptr<const FoldedChildren> list = folded;
    const auto previous = earlier(true);
    luciole::carryPreviousSizes(tree, list, previous, previous.settings);
    const auto& root = tree.nodes[tree.root];
    TEST_CHECK(root.bytes == 1500 && !root.lowerBound);
  }

  // F lives only in the folders the walk held: the root does not count it, so it stays a lower bound.
  void sharedFileOnlyInCarriedFoldersKeepsTheRootLower() {
    const auto tree = carried(treeOf({held("a"), held("b")}, 0, 0), earlier(true));
    const auto& root = tree.nodes[tree.root];
    TEST_CHECK(root.bytes == 1100 && root.lowerBound); // 600 and 500 bytes with one name
  }

  // The entered folder holds other files with several names than the carried one's: still a lower bound.
  void anotherLinkedFileDoesNotStandInForTheCarriedOne() {
    const auto tree = carried(treeOf({held("a"), folder("c", 700, 2, 300, 1)}, 300, 1), earlier(true));
    TEST_CHECK(tree.nodes[tree.root].lowerBound);
  }

  // An earlier root that was a lower bound stays one, whatever the new root counts.
  void anEarlierLowerBoundStays() {
    const auto tree = carried(treeOf({held("a"), folder("b", 900, 3, 400, 1)}, 400, 1), earlier(false));
    TEST_CHECK(tree.nodes[tree.root].lowerBound);
  }

  // A new walk whose listing of the root was cut stays a lower bound whatever else is counted.
  void aCutListingStays() {
    auto now = treeOf({held("a"), folder("b", 900, 3, 400, 1)}, 400, 1);
    now.nodes[now.root].entriesCut = true;
    TEST_CHECK(carried(std::move(now), earlier(true)).nodes[0].lowerBound);
  }
} // namespace

int main() {
  sharedWithAnEnteredFolderKeepsTheRootExact();
  sharedWithAFoldedFolderKeepsTheRootExact();
  sharedFileOnlyInCarriedFoldersKeepsTheRootLower();
  anotherLinkedFileDoesNotStandInForTheCarriedOne();
  anEarlierLowerBoundStays();
  aCutListingStays();
  return 0;
}
