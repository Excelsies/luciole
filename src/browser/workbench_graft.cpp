#include "browser/workbench_graft.h"

#include <algorithm>
#include <utility>
#include <vector>

namespace {
  using luciole::workbench::kNoNode;
  using luciole::workbench::Node;
  using luciole::workbench::NodeId;
  using luciole::workbench::Tree;

  NodeId childNamed(const Tree& tree, NodeId parent, const std::string& name) {
    for (const auto id : luciole::workbench::children(tree, parent)) {
      if (tree.nodes[id].name == name) {
        return id;
      }
    }
    return kNoNode;
  }

  // Marks every node at or below the given ones; bounded by the node count, since each node is marked once.
  std::vector<bool> subtrees(const Tree& tree, std::vector<NodeId> stack) {
    std::vector<bool> inside(tree.nodes.size(), false);
    while (!stack.empty()) {
      const auto id = stack.back();
      stack.pop_back();
      if (!luciole::workbench::hasNode(tree, id) || inside[id]) {
        continue;
      }
      inside[id] = true;
      for (const auto child : luciole::workbench::children(tree, id)) {
        stack.push_back(child);
      }
    }
    return inside;
  }

  // Files below a node: its count for a folder, one for a file.
  double filesOf(const Node& node) { return node.folder ? node.files : 1; }

  // Moves the folder's totals from `was` (an entry it lost) to `now` (an entry it gained); either may be null. The
  // folder reads as measuring if `now` is, else as a lower bound if it was or `now` is. A lower bound is never
  // cleared here: the folder's own record may be cut short for a reason other than the entry it lost.
  void retotal(Node& folder, const Node* was, const Node* now, bool showHidden) {
    const auto shift = [](double value, double less, double more) { return std::max(0.0, value - less + more); };
    const auto listed = [showHidden](const Node* node) { return node != nullptr && (showHidden || !node->hidden); };
    folder.bytes = shift(folder.bytes, was ? was->bytes : 0, now ? now->bytes : 0);
    folder.files = shift(folder.files, was ? filesOf(*was) : 0, now ? filesOf(*now) : 0);
    folder.sharedBytes = shift(folder.sharedBytes, was ? was->sharedBytes : 0, now ? now->sharedBytes : 0);
    folder.sharedFiles = shift(folder.sharedFiles, was ? was->sharedFiles : 0, now ? now->sharedFiles : 0);
    folder.items = shift(folder.items, listed(was) ? 1 : 0, listed(now) ? 1 : 0);
    if (now) {
      folder.modified = std::max(folder.modified, now->modified);
      folder.partial = folder.partial || now->partial;
      folder.lowerBound = folder.lowerBound || now->lowerBound;
      folder.otherFilesystemBelow = folder.otherFilesystemBelow || now->otherFilesystemBelow;
    }
  }

  // A child of the root replaced by `sub`, added when `old` is kNoNode, or removed when `sub` is null.
  struct Graft {
    std::string name;
    NodeId old = kNoNode;
    const Tree* sub = nullptr;
    NodeId subRoot = kNoNode; // in the grafted tree
  };

  // What each refreshed child does to the root; a child whose walk failed for another reason than being gone only
  // flags the folder it replaces unreadable. Bounded by the refresh count squared, for repeated names.
  std::vector<Graft> graftsOf(Tree& tree, std::span<const luciole::WorkbenchRefresh> refreshed) {
    std::vector<Graft> grafts;
    for (const auto& child : refreshed) {
      if (std::ranges::contains(grafts, child.name, &Graft::name)) {
        continue;
      }
      const auto old = childNamed(tree, tree.root, child.name);
      if (child.measured) {
        const auto& sub = child.measured->tree;
        if (luciole::workbench::hasNode(sub, sub.root)) {
          grafts.push_back({.name = child.name, .old = old, .sub = &sub});
        }
      } else if (child.error && child.error->kind == luciole::FileErrorKind::Missing) {
        if (old != kNoNode) {
          grafts.push_back({.name = child.name, .old = old});
        }
      } else if (old != kNoNode && tree.nodes[old].folder) {
        tree.nodes[old].unreadable = true;
      }
    }
    return grafts;
  }

  // Appends a grafted child's levels below `root` at the end of `out`, with their child lists.
  void append(Tree& out, std::vector<std::vector<NodeId>>& lists, Graft& graft, NodeId root) {
    const auto& sub = *graft.sub;
    const auto offset = static_cast<NodeId>(out.nodes.size());
    graft.subRoot = offset + sub.root;
    lists.resize(out.nodes.size() + sub.nodes.size());
    for (NodeId id = 0; id < sub.nodes.size(); ++id) {
      auto node = sub.nodes[id];
      node.parent = node.parent == kNoNode ? root : offset + node.parent;
      for (const auto child : luciole::workbench::children(sub, id)) {
        lists[offset + id].push_back(offset + child);
      }
      out.nodes.push_back(std::move(node));
    }
    out.nodes[graft.subRoot].name = graft.name;
    out.nodes[graft.subRoot].hidden = graft.name.starts_with('.');
  }
} // namespace

// The tree with every refreshed child applied in one copy, and the root's totals moved accordingly; a tree
// without a root is left as it is.
luciole::workbench::Tree
luciole::graftAll(workbench::Tree tree, std::span<const luciole::WorkbenchRefresh> refreshed, bool showHidden) {
  if (!luciole::workbench::hasNode(tree, tree.root)) {
    return tree;
  }
  auto grafts = graftsOf(tree, refreshed);
  if (grafts.empty()) {
    return tree;
  }
  std::vector<NodeId> olds;
  for (const auto& graft : grafts) {
    if (graft.old != kNoNode) {
      olds.push_back(graft.old);
    }
  }
  const auto removed = subtrees(tree, std::move(olds));
  std::vector<NodeId> remap(tree.nodes.size(), kNoNode);
  Tree out;
  out.now = tree.now;
  for (NodeId id = 0; id < tree.nodes.size(); ++id) {
    if (!removed[id]) {
      remap[id] = static_cast<NodeId>(out.nodes.size());
      out.nodes.push_back(tree.nodes[id]);
    }
  }
  const auto root = remap[tree.root];
  std::vector<std::vector<NodeId>> lists(out.nodes.size());
  for (auto& graft : grafts) {
    if (graft.sub) {
      append(out, lists, graft, root);
    }
  }
  for (NodeId id = 0; id < tree.nodes.size(); ++id) {
    if (removed[id]) {
      continue;
    }
    auto& node = out.nodes[remap[id]];
    node.parent = node.parent == kNoNode ? kNoNode : remap[node.parent];
    for (const auto child : luciole::workbench::children(tree, id)) {
      if (!removed[child]) {
        lists[remap[id]].push_back(remap[child]);
      } else if (
          const auto graft = std::ranges::find(grafts, child, &Graft::old); graft != grafts.end() && graft->sub
      ) {
        lists[remap[id]].push_back(graft->subRoot);
      }
    }
  }
  for (const auto& graft : grafts) {
    if (graft.old == kNoNode) {
      lists[root].push_back(graft.subRoot);
    }
  }
  for (NodeId id = 0; id < out.nodes.size(); ++id) {
    out.nodes[id].firstChild = static_cast<std::uint32_t>(out.children.size());
    out.nodes[id].childCount = static_cast<std::uint32_t>(lists[id].size());
    out.children.insert(out.children.end(), lists[id].begin(), lists[id].end());
  }
  out.root = root;
  for (const auto ancestor : tree.ancestors) {
    out.ancestors.push_back(remap[ancestor]);
  }
  for (const auto& graft : grafts) {
    const auto* was = graft.old == kNoNode ? nullptr : &tree.nodes[graft.old];
    retotal(out.nodes[root], was, graft.sub ? &out.nodes[graft.subRoot] : nullptr, showHidden);
  }
  return out;
}
