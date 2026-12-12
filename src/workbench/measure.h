#pragma once

#include "model/directory_options.h"
#include "workbench/tree.h"

#include <compare>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace luciole::workbench {
  struct LayoutSettings {
    WorkbenchMeasure sizeBy = WorkbenchMeasure::Bytes;
    WorkbenchColor colorBy = WorkbenchColor::Type;
    double emphasis = 0.5; // exponent applied to every weight, clamped to 0..1; 0 makes all entries equal
    bool showHidden = false;
    bool showBackups = true; // with showHidden, the rules a folder's Items count follows
    bool operator==(const LayoutSettings&) const = default;
  };

  // Visible children of a folder, heaviest first, with their weights and the sum of those weights.
  struct Entries {
    std::vector<NodeId> ids;
    std::vector<double> weights; // aligned with ids
    double total = 0;
  };

  struct EntrySplit {
    std::vector<NodeId> shown;
    std::vector<NodeId> rest;
  };

  // Raw value of a node: bytes, files, items, modified seconds, visits, or 1 for Equal. Non-finite or negative
  // values read as 0 and values above 1e30 as 1e30; an unknown id reads as 0.
  double measureValue(const Tree& tree, NodeId id, WorkbenchMeasure measure);

  // What the layout divides: measureValue, except that a folder's bytes and files leave out what a name outside it
  // owns, so the entries of a folder add up to the folder. The sums of merged pieces use it as well.
  double areaValue(const Tree& tree, NodeId id, WorkbenchMeasure measure);

  // Seconds since the newest change below the node, never negative.
  double age(const Tree& tree, NodeId id);

  // (base + floor) ^ emphasis. Base is the raw value, or 1 / (1 + age / 30 days) for Modified; floors keep
  // empty entries visible. An unknown id weighs 0.
  double weight(const Tree& tree, NodeId id, const LayoutSettings& settings);

  // Orders by weight, then compareNames, then name bytes, then id. The weight follows the area a piece is drawn with,
  // so folders that share hard-linked files can come in another order than the numbers on their labels.
  Entries entries(const Tree& tree, NodeId folder, const LayoutSettings& settings);

  EntrySplit splitEntries(const Tree& tree, NodeId folder, const LayoutSettings& settings, std::size_t maxShown);

  // Weight over the total of the visible siblings: 1 without a parent, 0 for a hidden entry or an unknown id.
  double share(const Tree& tree, NodeId id, const LayoutSettings& settings);

  // share() of every child of `folder`, aligned with children(tree, folder), from one sort of the weights. Empty
  // for an unknown id or a node without children.
  std::vector<double> shares(const Tree& tree, NodeId folder, const LayoutSettings& settings);

  // How far a size or count can be trusted, in order of doubt: finished, a lower bound of a walk that was cut short
  // and is not running, or still being measured.
  enum class MeasureState : std::uint8_t { Done, LowerBound, Measuring };

  // Separates the facts in a label or a tooltip.
  inline constexpr std::string_view kFactsDot = "  ·  ";

  // What a label says of a value of zero that is not final: still being measured, or never measured.
  // Catalog keys of what a label says of a value of zero that is not final.
  inline constexpr std::string_view kMeasuringKey = "workbench.measure.measuring";
  inline constexpr std::string_view kNotMeasuredKey = "workbench.measure.not-measured";
  // The keys of "at least {text}" before a lower bound above zero, and of "≥ {text}" where a label is too tight for
  // it.
  inline constexpr std::string_view kAtLeastKey = "workbench.measure.at-least-text";
  inline constexpr std::string_view kAtLeastShortKey = "workbench.measure.at-least-short-text";
  enum class PrefixForm : std::uint8_t { Long, Short };
  // The key of "about {text}", before a share that is not final.
  inline constexpr std::string_view kAboutKey = "workbench.measure.about-text";

  // Why a folder's entries are not all known.
  enum class FolderReason : std::uint8_t { OtherFilesystem, NotExpanded, Unreadable };
  // The words every tooltip uses for a reason.
  std::string folderReasonText(FolderReason reason);

  // Measuring when the node is partial, else a lower bound when it is one, else done.
  MeasureState measureState(const Node& node);

  // The more doubtful state of two: measuring, then a lower bound, then done. For sums of folders.
  MeasureState worseState(MeasureState left, MeasureState right);

  // What the percentage beside an entry says: the value the entry shows over the total its folder shows, under the
  // chosen measure, and how far it can be trusted. Hard-linked files shared between folders are counted by each, as
  // the sizes shown are, so the percentages of siblings can add up to more than the whole.
  struct ValueShare {
    double share = 0;
    MeasureState state = MeasureState::Done;
  };

  // The percentage of `id`: 1 for the root. None for Modified and Equal, where a total has no meaning, for Visits
  // and Items, which are counted per folder, direct entries only (the ones its listing shows under showHidden and
  // showBackups), and not summed up the tree, for a count a file does
  // not show, and when the folder's total is zero. A hidden entry that is not shown adds nothing, and one alone gets
  // none. The state is the worst of the folder, the entry and its siblings.
  std::optional<ValueShare> valueShare(const Tree& tree, NodeId id, const LayoutSettings& settings);

  // The percentage of a merged piece: the summed size the piece shows, which leaves out what a name outside a folder
  // owns, over the total of the folder that holds `nodes`.
  std::optional<ValueShare>
  mergedShare(const Tree& tree, std::span<const NodeId> nodes, const LayoutSettings& settings);

  // How far a node's share can be trusted: the worst state of the node and of every sibling in the share's total.
  // Done for the root, a hidden entry that is not shown and an unknown id.
  MeasureState shareState(const Tree& tree, NodeId id, const LayoutSettings& settings);

  // `text` with "about " before it unless the state is done; empty text stays empty.
  std::string approximateText(MeasureState state, std::string_view text);

  // `text` as written for a value: unchanged when done or measuring with a value above zero, "measuring…" for a zero
  // still being measured, "not measured" for a zero lower bound, "at least {text}" for a lower bound above zero; the
  // short form writes "≥ {text}" there.
  std::string stateText(MeasureState state, double value, std::string_view text, PrefixForm form = PrefixForm::Long);

  // The reasons a folder's entries or size are not known: another filesystem, not expanded, unreadable, in that
  // order, for the flags the node has. "Not expanded" is left out when the size already reads measuring or not
  // measured, which tells it. Empty for a file and a listed folder; none for an unknown id.
  std::vector<FolderReason> folderReasons(const Tree& tree, NodeId id);

  // "600 B", "5 opens", "2 items", "3 files", "33 min ago"; an en dash for item or file counts of a file. A folder's
  // size, item count or file count goes through stateText with the state of its node, and `form` is passed on.
  std::string measureLabel(const Tree& tree, NodeId id, WorkbenchMeasure measure, PrefixForm form = PrefixForm::Long);

  // "2,000 items" for a folder, as measureLabel writes it for Items.
  std::string itemsLabel(const Tree& tree, NodeId id);

  // Compares digit runs by value, ASCII letters without case, and other characters in the order: controls,
  // space and punctuation, digits, letters, then non-ASCII by code point. Equal names may differ in bytes.
  std::weak_ordering compareNames(std::string_view left, std::string_view right);
} // namespace luciole::workbench
