#include "browser/carried_sizes.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>

namespace {
  using luciole::FoldedChildren;
  using luciole::workbench::kNoNode;
  using luciole::workbench::Node;
  using luciole::workbench::NodeId;

  // What `previous` showed for the folder `name`.
  struct Shown {
    double bytes = 0;
    double files = 0;
    double sharedBytes = 0;
    double sharedFiles = 0;
    double ownedBytes = 0; // the part of bytes this folder owns: what it adds to the folder above
    double ownedFiles = 0;
    double items = 0;
    double modified = 0;
    bool lowerBound = false;
    bool otherFilesystemBelow = false;
    bool fromNode = false;
  };

  std::optional<Shown> shownBy(const luciole::WorkbenchSnapshot& previous, const std::string& name) {
    if (previous.folderSizeText(name).empty()) {
      return std::nullopt;
    }
    if (const auto id = previous.node(name); id != kNoNode) {
      const auto& node = previous.tree.nodes[id];
      return Shown{
          .bytes = node.bytes,
          .files = node.files,
          .sharedBytes = node.sharedBytes,
          .sharedFiles = node.sharedFiles,
          .ownedBytes = node.bytes - node.sharedBytes,
          .ownedFiles = node.files - node.sharedFiles,
          .items = node.items,
          .modified = node.modified,
          .lowerBound = node.lowerBound || node.partial,
          .otherFilesystemBelow = node.otherFilesystemBelow,
          .fromNode = true
      };
    }
    const auto* entry = previous.folded ? previous.folded->find(name) : nullptr;
    if (entry == nullptr) {
      return std::nullopt;
    }
    return Shown{
        .bytes = static_cast<double>(entry->apparentBytes),
        .files = static_cast<double>(entry->ownedFiles), // all the entry keeps of its files
        .sharedBytes =
            std::max(0.0, static_cast<double>(entry->apparentBytes) - static_cast<double>(entry->ownedBytes)),
        .ownedBytes = static_cast<double>(entry->ownedBytes),
        .ownedFiles = static_cast<double>(entry->ownedFiles),
        .lowerBound = (entry->flags & FoldedChildren::kTruncated) != 0,
        .otherFilesystemBelow = (entry->flags & FoldedChildren::kOtherFilesystemBelow) != 0,
        .fromNode = false
    };
  }

  double gain(double now, double was) { return now - was; }

  // The earlier size, unless the new walk already counted more than it in a folder it held.
  std::optional<Shown> notBelowCounted(std::optional<Shown> shown, double counted) {
    return shown && shown->ownedBytes < counted ? std::nullopt : shown;
  }

  // Whether `previous` showed a folder with a part another folder owns.
  bool hadSharedPart(const luciole::WorkbenchSnapshot& previous) {
    for (const auto child : luciole::workbench::children(previous.tree, previous.tree.root)) {
      const auto& node = previous.tree.nodes[child];
      if (node.sharedBytes > 0 || node.sharedFiles > 0) {
        return true;
      }
    }
    if (previous.folded) {
      for (const auto& entry : previous.folded->entries) {
        if (entry.apparentBytes > entry.ownedBytes) {
          return true;
        }
      }
    }
    return false;
  }
} // namespace

void luciole::carryPreviousSizes(
    workbench::Tree& tree, std::shared_ptr<const FoldedChildren>& folded, const WorkbenchSnapshot& previous
) {
  if (!workbench::hasNode(tree, tree.root)) {
    return;
  }
  // A file with several names counts once at the root, so a carried folder adds only what it owns to the root and
  // the remainder, though its own cell shows all it holds. Folders carried without the folder that owns their shared
  // file leave that file out: the root is then a lower bound, as the walk that was cut already made it. A carried
  // owner and a folder the new walk entered may both hold the same file, so when `previous` had a shared part the
  // root may be off either way, and reads as a lower bound until the second pass ends.
  double added = 0;
  double addedFiles = 0;
  bool carriedAny = false;
  bool notCarried = false;
  bool lower = false; // a row that is a lower bound
  bool below = false; // a carried folder has another filesystem below it
  bool belowInRest = false;
  double addedToRemainder = 0;
  double addedToRemainderFiles = 0;
  const auto root = tree.root;
  NodeId remainder = kNoNode;
  for (const auto child : workbench::children(tree, root)) {
    auto& node = tree.nodes[child];
    if (node.name.empty() && node.folder) {
      remainder = child;
    } else if (node.notEntered) {
      const auto shown = notBelowCounted(shownBy(previous, node.name), node.bytes - node.sharedBytes);
      notCarried = notCarried || !shown;
      if (shown) {
        carriedAny = true;
        lower = lower || shown->lowerBound;
        added += gain(shown->ownedBytes, node.bytes - node.sharedBytes);
        addedFiles += gain(shown->ownedFiles, node.files - node.sharedFiles);
        node.bytes = shown->bytes;
        node.sharedBytes = shown->sharedBytes;
        node.sharedFiles = shown->sharedFiles;
        node.files = shown->files;
        node.items = shown->fromNode ? shown->items : node.items;
        node.modified = shown->fromNode ? std::max(node.modified, shown->modified) : node.modified;
        node.lowerBound = shown->lowerBound;
        node.otherFilesystemBelow = shown->otherFilesystemBelow;
        below = below || shown->otherFilesystemBelow;
        node.notEntered = false;
        node.partial = false;
      }
    } else {
      lower = lower || (node.lowerBound && !node.otherFilesystem); // a mount point is not counted by design
    }
  }
  if (folded) {
    std::shared_ptr<FoldedChildren> copy;
    for (std::size_t i = 0; i < folded->entries.size(); ++i) {
      if ((folded->entries[i].flags & FoldedChildren::kNotEntered) == 0) {
        lower = lower || FoldedChildren::cut(folded->entries[i].flags);
        continue;
      }
      const auto shown = notBelowCounted(
          shownBy(previous, std::string(folded->nameOf(i))), static_cast<double>(folded->entries[i].ownedBytes)
      );
      notCarried = notCarried || !shown;
      if (!shown) {
        continue;
      }
      carriedAny = true;
      lower = lower || shown->lowerBound;
      copy = copy ? copy : std::make_shared<FoldedChildren>(*folded);
      auto& entry = copy->entries[i];
      addedToRemainder += gain(shown->ownedBytes, static_cast<double>(entry.ownedBytes));
      addedToRemainderFiles += gain(shown->ownedFiles, static_cast<double>(entry.ownedFiles));
      entry.apparentBytes = static_cast<std::uint64_t>(shown->bytes);
      entry.ownedBytes = static_cast<std::uint64_t>(shown->ownedBytes);
      entry.ownedFiles = static_cast<std::uint64_t>(shown->ownedFiles);
      entry.flags = static_cast<std::uint8_t>(
          (shown->lowerBound ? FoldedChildren::kTruncated : 0)
          | (shown->otherFilesystemBelow ? FoldedChildren::kOtherFilesystemBelow : 0)
      );
      below = below || shown->otherFilesystemBelow;
      belowInRest = belowInRest || shown->otherFilesystemBelow;
    }
    if (copy) {
      folded = std::move(copy);
    }
  }
  if (remainder != kNoNode) {
    tree.nodes[remainder].bytes += addedToRemainder;
    tree.nodes[remainder].files += addedToRemainderFiles;
    tree.nodes[remainder].otherFilesystemBelow = tree.nodes[remainder].otherFilesystemBelow || belowInRest;
  }
  auto& top = tree.nodes[root];
  top.otherFilesystemBelow = top.otherFilesystemBelow || below;
  top.bytes += added + addedToRemainder;
  top.files += addedFiles + addedToRemainderFiles;
  if (carriedAny && !notCarried) { // every unknown folder is known again: the root is as exact as the rows
    top.lowerBound = lower || previous.tree.nodes[previous.tree.root].lowerBound || hadSharedPart(previous);
  }
}
