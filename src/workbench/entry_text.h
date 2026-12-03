#pragma once

#include "workbench/measure.h"
#include "workbench/tree.h"

#include <span>
#include <string>
#include <string_view>
#include <vector>

// What a tooltip says of an entry, written once for every view: the facts, and the text they make.
namespace luciole::workbench {
  // The facts of an entry in the words every tooltip uses. A size or count that is not final carries its state
  // ("at least 3.0 GiB", "measuring…").
  struct EntryFacts {
    std::string name;                  // "/" for an unnamed top
    std::string size;                  // bytes
    std::string items;                 // a folder's item count; empty for a file or a folded piece
    std::string files;                 // a folder's file count; empty for a file
    std::string type;                  // a file's extension in capitals, or "file"; empty for a folder
    std::string modified;              // "modified 3 h ago"; "newest modified 3 h ago" for folded entries
    std::string opens;                 // "5 opens"; empty when never opened
    std::string share;                 // of its siblings, "about " before it when not final; empty if not asked
    std::vector<FolderReason> reasons; // folderReasons
    bool hidden = false;
    std::string notCounted; // notCountedText: why the size is a lower bound, and that another filesystem is inside
  };

  // What views call an entry: its name, "/" for an unnamed top, and "37 more files" or "37 more folders" for the
  // piece that stands for the entries the measure folded into one node.
  std::string entryName(const Node& node);

  // The name a picture draws for an entry: its own name, and "37 more files" or "12 more folders" for a piece the
  // measure folded, which has none. An unnamed top stays empty.
  std::string drawnName(const Node& node);

  // The facts of `id`, with its share among its siblings when `settings` is given. Empty facts for an unknown id.
  EntryFacts entryFacts(const Tree& tree, NodeId id, const LayoutSettings* settings = nullptr);

  // The tooltip text: the name, a line of facts joined by kFactsDot, and the sentence of notCounted on a line of its
  // own. "measuring…" and "not measured" are said once. Empty for facts without a name.
  std::string entryText(const EntryFacts& facts);

  // The tooltip text of a merged piece that stands for `nodes`: "N more entries" and a line with their summed size,
  // and with their summed share among their siblings when `settings` is given, then the sentence of notCounted on a
  // line of its own when that size is a lower bound or an entry has another filesystem below it. Empty for no known
  // entry; for one entry, what entryText says of it.
  std::string mergedText(const Tree& tree, std::span<const NodeId> nodes, const LayoutSettings* settings = nullptr);
} // namespace luciole::workbench
