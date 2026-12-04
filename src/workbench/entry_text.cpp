#include "workbench/entry_text.h"

#include "i18n/i18n.h"
#include "workbench/color.h"
#include "workbench/format.h"
#include "workbench/not_counted.h"

#include <algorithm>
#include <format>
#include <ranges>
#include <span>
#include <utility>

namespace luciole::workbench {
  namespace {
    std::string typeOf(const std::string& name) {
      auto type = fileExtension(name);
      std::ranges::transform(type, type.begin(), [](char c) { return c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c; });
      return type.empty() ? i18n::tr("workbench.entry-text.file") : type;
    }

    // A folded piece holds many entries, so the time it tells is the newest of them.
    std::string modifiedText(const Tree& tree, NodeId id) {
      const auto& node = tree.nodes[id];
      // A time of zero is a folder that was never read: no time is told rather than one of 1970.
      if (node.modified == 0) {
        return {};
      }
      return i18n::tr(
          isRemainder(node) ? "workbench.entry-text.newest-modified-ago" : "workbench.entry-text.modified-ago", "ago",
          agoText(age(tree, id))
      );
    }

    bool tellsState(std::string_view text) {
      return text == i18n::tr(kMeasuringKey) || text == i18n::tr(kNotMeasuredKey);
    }
  } // namespace

  std::string entryName(const Node& node) {
    if (isFileRemainder(node)) {
      return countedText(node.items, "workbench.entry-text.more-files", "workbench.entry-text.more-files-plural");
    }
    if (isFolderRemainder(node)) {
      return countedText(node.items, "workbench.entry-text.more-folders", "workbench.entry-text.more-folders-plural");
    }
    return node.name.empty() ? std::string("/") : node.name;
  }

  std::string drawnName(const Node& node) { return isRemainder(node) ? entryName(node) : node.name; }

  EntryFacts entryFacts(const Tree& tree, NodeId id, const LayoutSettings* settings) {
    if (!hasNode(tree, id)) {
      return {};
    }
    const auto& node = tree.nodes[id];
    EntryFacts facts{
        .name = entryName(node),
        .size = measureLabel(tree, id, WorkbenchMeasure::Bytes),
        .items = node.folder && !isRemainder(node) ? measureLabel(tree, id, WorkbenchMeasure::Items) : std::string{},
        .files = node.folder ? measureLabel(tree, id, WorkbenchMeasure::Files) : std::string{},
        .type = node.folder || isRemainder(node) ? std::string{} : typeOf(node.name),
        .modified = modifiedText(tree, id),
        .opens = measureValue(tree, id, WorkbenchMeasure::Visits) > 0 ? measureLabel(tree, id, WorkbenchMeasure::Visits)
                                                                      : std::string{},
        .share = {},
        .reasons = folderReasons(tree, id),
        .hidden = node.hidden,
        .notCounted = notCountedText(tree, id),
    };
    // Siblings of a folder above the open one are only listed, so a share among them says nothing.
    if (settings != nullptr && !std::ranges::contains(tree.ancestors, id)) {
      if (const auto shown = valueShare(tree, id, *settings)) {
        facts.share = approximateText(shown->state, shareText(shown->share));
      }
    }
    // The sentence names the folders on another filesystem and the unreadable ones, so their tags would repeat it.
    if (!facts.notCounted.empty()) {
      std::erase_if(facts.reasons, [](FolderReason reason) {
        return reason == FolderReason::OtherFilesystem || reason == FolderReason::Unreadable;
      });
    }
    return facts;
  }

  std::string entryText(const EntryFacts& facts) {
    if (facts.name.empty()) {
      return {};
    }
    std::string line = facts.size;
    // "measuring…" and "not measured" are told once.
    bool stateSaid = tellsState(line);
    const auto add = [&](std::string_view fact) {
      if (fact.empty() || (tellsState(fact) && std::exchange(stateSaid, true))) {
        return;
      }
      line += kFactsDot;
      line += fact;
    };
    add(facts.share);
    add(facts.items);
    add(facts.files);
    add(facts.type);
    add(facts.modified);
    add(facts.opens);
    for (const auto reason : facts.reasons) {
      add(folderReasonText(reason));
    }
    if (facts.hidden) {
      add(i18n::tr("workbench.entry-text.hidden"));
    }
    std::string text = facts.name + "\n" + line;
    if (!facts.notCounted.empty()) {
      text += "\n" + facts.notCounted;
    }
    return text;
  }

  namespace {
    // The summed items or files of the folders and remainders in `nodes` under Size by Items or Files, as the
    // percentage counts them; empty under any other measure and when no member shows a count.
    std::string countedPart(const Tree& tree, std::span<const NodeId> nodes, const LayoutSettings& settings) {
      const auto measure = settings.sizeBy;
      if (measure != WorkbenchMeasure::Items && measure != WorkbenchMeasure::Files) {
        return {};
      }
      double count = 0;
      bool shown = false;
      auto state = MeasureState::Done;
      for (const auto id : nodes) {
        if (hasNode(tree, id) && (tree.nodes[id].folder || isRemainder(tree.nodes[id]))) {
          count += areaValue(tree, id, measure);
          state = worseState(state, measureState(tree.nodes[id]));
          shown = true;
        }
      }
      if (!shown) {
        return {};
      }
      return stateText(
          state, count,
          measure == WorkbenchMeasure::Items
              ? itemsText(count)
              : countedText(count, "workbench.measure.count-file", "workbench.measure.count-files")
      );
    }
  } // namespace

  std::string mergedText(const Tree& tree, std::span<const NodeId> nodes, const LayoutSettings* settings) {
    double bytes = 0;
    auto state = MeasureState::Done;
    std::size_t held = 0;
    for (const auto id : nodes) {
      if (!hasNode(tree, id)) {
        continue;
      }
      ++held;
      bytes += areaValue(tree, id, WorkbenchMeasure::Bytes);
      state = worseState(state, measureState(tree.nodes[id]));
    }
    if (held == 0) {
      return {};
    }
    // A piece of one entry is that entry.
    if (held == 1) {
      const auto only = std::ranges::find_if(nodes, [&](NodeId id) { return hasNode(tree, id); });
      return entryText(entryFacts(tree, *only, settings));
    }
    auto line = stateText(state, bytes, sizeText(bytes));
    if (settings != nullptr) {
      // Under a count the percentage is of that count, so the piece tells the count it is a share of.
      if (const auto counted = countedPart(tree, nodes, *settings);
          !counted.empty() && !(tellsState(counted) && tellsState(line))) {
        line += kFactsDot;
        line += counted;
      }
      if (const auto shown = mergedShare(tree, nodes, *settings)) {
        line += kFactsDot;
        line += approximateText(shown->state, shareText(shown->share));
      }
    }
    auto text =
        i18n::tr("workbench.entry-text.more-entries", "count", countText(static_cast<double>(held))) + "\n" + line;
    // Entries still being measured need no other reason, unless another filesystem lies inside one of them.
    const bool mounted =
        std::ranges::any_of(nodes, [&](NodeId id) { return hasNode(tree, id) && tree.nodes[id].otherFilesystemBelow; });
    if (const auto why = state == MeasureState::Measuring && !mounted ? std::string{} : notCountedText(tree, nodes);
        !why.empty()) {
      text += "\n" + why;
    }
    return text;
  }
} // namespace luciole::workbench
