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

  // What `previous` showed for the folder `name`: its size, and how much of it is files with one name, which are the
  // only ones a new walk adds to the root.
  struct Shown {
    double bytes = 0;
    double files = 0;
    double singleBytes = 0;
    double singleFiles = 0;
    double linkedBytes = 0; // the part of bytes that is files with several names
    double linkedFiles = 0;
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
          .singleBytes = node.bytes - node.linkedBytes,
          .singleFiles = node.files - node.linkedFiles,
          .linkedBytes = node.linkedBytes,
          .linkedFiles = node.linkedFiles,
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
    const auto bytes = static_cast<double>(entry->apparentBytes);
    const auto single = static_cast<double>(entry->singleBytes);
    const auto files = static_cast<double>(entry->ownedFiles); // all the entry keeps of its files
    const auto singleFiles = static_cast<double>(entry->singleFiles);
    return Shown{
        .bytes = bytes,
        .files = files,
        .singleBytes = single,
        .singleFiles = singleFiles,
        .linkedBytes = std::max(0.0, bytes - single),
        .linkedFiles = std::max(0.0, files - singleFiles),
        .lowerBound = (entry->flags & FoldedChildren::kTruncated) != 0,
        .otherFilesystemBelow = (entry->flags & FoldedChildren::kOtherFilesystemBelow) != 0,
        .fromNode = false
    };
  }

  // The earlier size, unless the new walk already counted more than its files with one name in a folder it held.
  std::optional<Shown> notBelowCounted(std::optional<Shown> shown, double counted) {
    return shown && shown->singleBytes < counted ? std::nullopt : shown;
  }

  // What a carried folder adds to the root: its earlier files with one name less what the new walk counted in it.
  double gain(double now, double was) { return std::max(0.0, now - was); }
} // namespace

void luciole::carryPreviousSizes(
    workbench::Tree& tree, std::shared_ptr<const FoldedChildren>& folded, const WorkbenchSnapshot& previous,
    const workbench::LayoutSettings& now
) {
  if (!workbench::hasNode(tree, tree.root)) {
    return;
  }
  // A file with several names counts once at the root, and a folder the new walk held counted only its files with one
  // name, so a carried folder adds its earlier files with one name less those, though its own cell shows all it held.
  // Its files with several names stay out of the root: the root counts each of them where the new walk found it, so
  // it never reads above the true total. The root is a lower bound when a carried folder held such a file the root
  // does not count, which the sums of those files at the earlier root and the new one tell, or when the new walk did
  // not list the root whole.
  bool carriedLinked = false;
  double added = 0;
  double addedFiles = 0;
  bool carriedAny = false;
  bool notCarried = false;
  bool lower = false; // a row that is a lower bound
  bool below = false; // a carried folder has another filesystem below it
  bool belowInRest = false;
  double addedToRemainder = 0;
  double addedToRemainderFiles = 0;
  // An Items count made under other rules than the new tree's is not the count of the new rules.
  const bool sameItemRules =
      previous.settings.showHidden == now.showHidden && previous.settings.showBackups == now.showBackups;
  const auto root = tree.root;
  NodeId remainder = kNoNode;
  for (const auto child : workbench::children(tree, root)) {
    auto& node = tree.nodes[child];
    if (node.name.empty() && node.folder) {
      remainder = child;
    } else if (node.notEntered) {
      const auto counted = node.bytes - node.linkedBytes;
      const auto countedFiles = node.files - node.linkedFiles;
      const auto shown = notBelowCounted(shownBy(previous, node.name), counted);
      notCarried = notCarried || !shown;
      if (shown) {
        carriedAny = true;
        lower = lower || shown->lowerBound;
        carriedLinked = carriedLinked || shown->linkedBytes > 0 || shown->linkedFiles > 0;
        added += gain(shown->singleBytes, counted);
        addedFiles += gain(shown->singleFiles, countedFiles);
        node.bytes = shown->bytes;
        node.files = shown->files;
        node.linkedBytes = shown->linkedBytes;
        node.linkedFiles = shown->linkedFiles;
        node.sharedBytes = shown->linkedBytes; // its area is its files with one name
        node.sharedFiles = shown->linkedFiles;
        node.items = shown->fromNode && sameItemRules ? shown->items : node.items;
        node.modified = shown->fromNode ? std::max(node.modified, shown->modified) : node.modified;
        node.lowerBound = shown->lowerBound;
        node.otherFilesystemBelow = shown->otherFilesystemBelow;
        below = below || shown->otherFilesystemBelow;
        node.notEntered = false;
        node.partial = !sameItemRules; // a count under other rules is unknown until the folder's record arrives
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
          shownBy(previous, std::string(folded->nameOf(i))), static_cast<double>(folded->entries[i].singleBytes)
      );
      notCarried = notCarried || !shown;
      if (!shown) {
        continue;
      }
      carriedAny = true;
      lower = lower || shown->lowerBound;
      copy = copy ? copy : std::make_shared<FoldedChildren>(*folded);
      auto& entry = copy->entries[i];
      carriedLinked = carriedLinked || shown->linkedBytes > 0 || shown->linkedFiles > 0;
      addedToRemainder += gain(shown->singleBytes, static_cast<double>(entry.singleBytes));
      addedToRemainderFiles += gain(shown->singleFiles, static_cast<double>(entry.singleFiles));
      entry.apparentBytes = static_cast<std::uint64_t>(shown->bytes);
      entry.ownedBytes = static_cast<std::uint64_t>(shown->singleBytes);
      entry.ownedFiles = static_cast<std::uint64_t>(shown->singleFiles);
      entry.singleBytes = entry.ownedBytes;
      entry.singleFiles = entry.ownedFiles;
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
    const auto& before = previous.tree.nodes[previous.tree.root];
    // The new root counts each file with several names below an entered folder, so an equal sum means none lives only
    // in the carried folders.
    const bool linkedOnlyCarried =
        carriedLinked && (top.linkedBytes != before.linkedBytes || top.linkedFiles != before.linkedFiles);
    top.lowerBound = lower || before.lowerBound || linkedOnlyCarried || top.entriesCut;
  }
}
