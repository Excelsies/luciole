#include "workbench/not_counted.h"

#include "i18n/i18n.h"
#include "workbench/measure.h"

#include <algorithm>
#include <format>
#include <ranges>
#include <string>
#include <string_view>
#include <vector>

namespace luciole::workbench {
  namespace {
    constexpr std::size_t kNamed = 3; // folders named before "and N more"

    struct Found {
      std::vector<std::string_view> mounts; // on another filesystem
      std::vector<std::string_view> locked; // could not be read
      bool cut = false;                     // a folder whose own entries were not all counted
      bool unplaced = false;                // a lower bound the snapshot cannot trace to a flagged folder
      bool capped = false;                  // the cap ended the walk
    };

    // "a", "a, b, c and 2 more"; with `joined`, "a and b" and "a, b and c" for a list of three or fewer.
    std::string namesOf(const std::vector<std::string_view>& names, bool joined) {
      const auto shown = std::min(names.size(), kNamed);
      const bool joinLast = joined && shown > 1 && names.size() == shown;
      std::string out;
      for (std::size_t i = 0; i < shown; ++i) {
        if (joinLast && i + 1 == shown) {
          out =
              i18n::tr("workbench.not-counted.names-and-last", "head", out, "last", names[i].empty() ? "/" : names[i]);
          break;
        }
        out += i == 0 ? "" : ", ";
        out += names[i].empty() ? "/" : names[i];
      }
      if (names.size() > shown) {
        out = i18n::tr("workbench.not-counted.names-and-count-more", "names", out, "count", names.size() - shown);
      }
      return out;
    }

    // Walks from `start` through lower bounds only: a folder that is exact holds nothing that was not counted. At most
    // `cap` nodes are read; each node is pushed once, by its one parent. Only lower-bound children are charged to the
    // cap, and every child of a visited node costs one cheap check, so a call costs at most the cap in nodes plus
    // their children, which the snapshot's node limit bounds.
    void walk(const Tree& tree, NodeId start, std::size_t cap, std::size_t& visited, Found& found) {
      std::vector<NodeId> pending{start};
      while (!pending.empty() && !found.capped) {
        const auto id = pending.back();
        pending.pop_back();
        if (visited == cap) {
          found.capped = true;
          return;
        }
        ++visited;
        const auto& node = tree.nodes[id];
        bool placed = false;
        if (node.otherFilesystem) {
          found.mounts.push_back(node.name);
          placed = true;
        } else if (node.unreadable) {
          found.locked.push_back(node.name);
          placed = true;
        }
        if (node.entriesCut) {
          found.cut = true;
          placed = true;
        }
        // Reverse, so the folders come out in the order the snapshot lists them. Nodes read and nodes waiting never
        // pass `cap`, so one folder with many lower-bound children costs at most `cap` pushes and one check for each
        // of its other children.
        for (const auto child : std::views::reverse(children(tree, id))) {
          if (!hasNode(tree, child) || measureState(tree.nodes[child]) != MeasureState::LowerBound) {
            continue;
          }
          if (visited + pending.size() >= cap) {
            found.capped = true;
            return;
          }
          pending.push_back(child);
          placed = true;
        }
        found.unplaced = found.unplaced || !placed;
      }
    }

    std::string sentence(const Found& found) {
      std::vector<std::string> parts;
      if (!found.capped) {
        if (!found.mounts.empty()) {
          parts.push_back(
              i18n::trp(
                  "workbench.not-counted.mounts", static_cast<long>(found.mounts.size()), "names",
                  namesOf(found.mounts, true)
              )
          );
        }
        if (!found.locked.empty()) {
          parts.push_back(
              i18n::trp(
                  "workbench.not-counted.locked", static_cast<long>(found.locked.size()), "names",
                  namesOf(found.locked, false)
              )
          );
        }
      }
      if (found.cut && !found.capped) {
        parts.emplace_back(i18n::tr("workbench.not-counted.entries-cut"));
      }
      if (found.unplaced || found.capped || parts.empty()) {
        parts.emplace_back(i18n::tr("workbench.not-counted.general"));
      }
      std::string joined;
      for (std::size_t i = 0; i < parts.size(); ++i) {
        joined += i == 0 ? "" : "; ";
        joined += parts[i];
      }
      return i18n::tr("workbench.not-counted.lead", "parts", joined);
    }
  } // namespace

  namespace {
    std::string textOf(const Tree& tree, std::span<const NodeId> ids, std::size_t cap, bool entries) {
      Found found;
      std::size_t visited = 0;
      bool any = false;
      std::string text;
      // One walk per lower bound among `ids`; the visits are shared, so the whole call reads at most `cap` nodes.
      for (const auto id : ids) {
        if (!hasNode(tree, id) || measureState(tree.nodes[id]) != MeasureState::LowerBound) {
          continue;
        }
        any = true;
        if (std::ranges::contains(tree.ancestors, id)) {
          // A folder above the open one is measured only up to a limit, so what it was cut by is not in its flags.
          text = i18n::tr("workbench.not-counted.above");
          any = false;
          break;
        }
        walk(tree, id, cap, visited, found);
        if (found.capped) {
          break;
        }
      }
      if (any) {
        text = sentence(found);
      }
      // A sentence that names a mount point already says it; the one about another filesystem inside would repeat it.
      const bool named = any && !found.capped && !found.mounts.empty();
      if (!named && std::ranges::any_of(ids, [&](NodeId id) {
            return hasNode(tree, id) && tree.nodes[id].otherFilesystemBelow;
          })) {
        text += (text.empty() ? "" : " ")
            + i18n::tr(
                    entries ? "workbench.not-counted.entries-include-other-filesystem"
                            : "workbench.not-counted.other-filesystem-inside"
            );
      }
      return text;
    }
  } // namespace

  std::string notCountedText(const Tree& tree, NodeId id, std::size_t cap) {
    // A folder remainder stands for the folders folded into it.
    const bool remainder = hasNode(tree, id) && tree.nodes[id].name.empty() && tree.nodes[id].parent != kNoNode;
    return textOf(tree, std::span<const NodeId>(&id, 1), cap, remainder);
  }

  std::string notCountedText(const Tree& tree, std::span<const NodeId> ids, std::size_t cap) {
    return textOf(tree, ids, cap, true);
  }
} // namespace luciole::workbench
