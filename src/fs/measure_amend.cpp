#include "fs/measure_amend.h"

#include "fs/measure_amend_links.h"
#include "fs/measure_splice.h"
#include "fs/measure_totals.h"

#include <algorithm>
#include <numeric>
#include <unordered_map>

namespace {
  using luciole::FoldedChildren;
  using luciole::MeasureAmendment;
  using luciole::MeasureOwned;
  using luciole::MeasureTotals;
  using luciole::measure_totals::minus;

  std::uint64_t plus(std::uint64_t a, std::uint64_t b) { return b > UINT64_MAX - a ? UINT64_MAX : a + b; }

  // `total` with a child's measure `was` replaced by `now`: what lies below the child, not its direct entries.
  void replace(MeasureTotals& total, const MeasureTotals& was, const MeasureTotals& now) {
    total.apparentBytes = plus(minus(total.apparentBytes, was.apparentBytes), now.apparentBytes);
    total.allocatedBytes = plus(minus(total.allocatedBytes, was.allocatedBytes), now.allocatedBytes);
    total.files = plus(minus(total.files, was.files), now.files);
    total.newest = std::max(total.newest, now.newest);
  }

  // `owned` with a child's `was` replaced by `now`.
  void replaceOwned(luciole::MeasureOwned& owned, const luciole::MeasureOwned& was, const luciole::MeasureOwned& now) {
    owned.apparentBytes = plus(minus(owned.apparentBytes, was.apparentBytes), now.apparentBytes);
    owned.files = plus(minus(owned.files, was.files), now.files);
  }

  // `linked` with the files with several names a folder walked alone counts that the table did not have already.
  void addLinked(luciole::MeasureLinked& linked, const luciole::MeasureLinked& child, const MeasureTotals& again) {
    linked.apparentBytes = plus(linked.apparentBytes, minus(child.apparentBytes, again.apparentBytes));
    linked.allocatedBytes = plus(linked.allocatedBytes, minus(child.allocatedBytes, again.allocatedBytes));
    linked.files = plus(linked.files, minus(child.files, again.files));
  }

  // What a folder walked alone counts that the table it joins did not count already.
  MeasureTotals without(MeasureTotals totals, const MeasureTotals& counted) {
    totals.apparentBytes = minus(totals.apparentBytes, counted.apparentBytes);
    totals.allocatedBytes = minus(totals.allocatedBytes, counted.allocatedBytes);
    totals.files = minus(totals.files, counted.files);
    return totals;
  }

  // The kinds a folder walked alone counts that the table it joins did not count already: the files with several
  // names it has are in `again`; its folders and unreadable folders are its own.
  luciole::MeasureKinds without(luciole::MeasureKinds kinds, const luciole::MeasureKinds& again) {
    kinds.links = minus(kinds.links, again.links);
    kinds.special = minus(kinds.special, again.special);
    return kinds;
  }

  // `total` with a child's kinds `was` replaced by `now`.
  void replaceKinds(luciole::MeasureKinds& total, const luciole::MeasureKinds& was, const luciole::MeasureKinds& now) {
    total.folders = plus(minus(total.folders, was.folders), now.folders);
    total.links = plus(minus(total.links, was.links), now.links);
    total.special = plus(minus(total.special, was.special), now.special);
    total.unreadable = plus(minus(total.unreadable, was.unreadable), now.unreadable);
  }
} // namespace

namespace {
  // What the walk of a folder alone counted, from the root of its table.
  struct Own {
    MeasureTotals totals;
    luciole::MeasureLinked linked; // the part of `totals` that is files with several names
    luciole::MeasureKinds kinds;
    luciole::MeasureFlags flags; // truncated, unreadable, otherFilesystem and otherFilesystemBelow as that walk ended
    std::shared_ptr<const std::vector<luciole::MeasureFile>> files;
    luciole::MeasureRemainder otherFiles;
    bool hasFolders = false;                      // folders lie inside
    const luciole::MeasureRecord* root = nullptr; // null when the folder could not be measured
  };

  Own ownOf(const MeasureAmendment& amendment) {
    Own own;
    const auto& table = amendment.table;
    if (!table || table->error || table->records.empty()) {
      own.flags.truncated = true;
      own.flags.unreadable = true;
      own.kinds.unreadable = 1;
      return own;
    }
    const auto& root = table->records[0];
    own.totals = root.totals;
    own.linked = root.linked;
    own.kinds = root.kinds;
    own.flags.truncated = root.flags.truncated;
    own.flags.unreadable = root.flags.unreadable;
    own.flags.otherFilesystem = root.flags.otherFilesystem;
    own.flags.otherFilesystemBelow = root.flags.otherFilesystemBelow;
    own.files = root.files;
    own.otherFiles = root.otherFiles;
    own.hasFolders = root.childCount > 0 || root.otherDirectories.count > 0;
    own.root = &root;
    return own;
  }
} // namespace

namespace {
  // The order the amendments apply in, whatever order they arrive: the never-entered records by record number, then
  // the folded folders by name, so a shared file always goes to the same owner. Names that match nothing come last
  // and are ignored.
  std::vector<std::size_t> applyOrder(
      std::span<const MeasureAmendment> amendments, const std::unordered_map<std::string_view, std::uint32_t>& never
  ) {
    std::vector<std::size_t> order(amendments.size());
    std::ranges::iota(order, std::size_t{0});
    const auto rank = [&](std::size_t at) -> std::uint64_t {
      const auto found = never.find(amendments[at].name);
      return found != never.end() ? found->second : std::uint64_t{UINT32_MAX} + 1;
    };
    std::ranges::stable_sort(order, [&](std::size_t a, std::size_t b) {
      const auto ra = rank(a);
      const auto rb = rank(b);
      return ra != rb ? ra < rb : amendments[a].name < amendments[b].name;
    });
    return order;
  }
} // namespace

std::shared_ptr<const luciole::MeasureTable> luciole::amendedTable(
    const MeasureTable& table, std::span<const MeasureAmendment> amendments, std::size_t recordLimit
) {
  if (table.records.empty() || amendments.empty()) {
    return nullptr;
  }
  auto out = std::make_shared<MeasureTable>(table);
  auto& root = out->records[0];
  std::unordered_map<std::string_view, std::uint32_t> never; // the root's never-entered child records, by name
  for (auto c = root.firstChild; c < root.firstChild + root.childCount && c < out->records.size(); ++c) {
    if (out->records[c].flags.notEntered) {
      never.emplace(out->records[c].name, c);
    }
  }
  std::shared_ptr<FoldedChildren> list; // a copy, made at the first folded child amended
  std::vector<MeasureSplice> splices;
  std::size_t spliced = 0; // records the splices add
  bool changed = false;
  AmendLinks links(table);
  for (const auto at : applyOrder(amendments, never)) {
    const auto& name = amendments[at].name;
    auto amendment = ownOf(amendments[at]);
    if (const auto found = never.find(name); found != never.end()) {
      const auto again = links.claim(found->second, amendments[at]);
      auto& record = out->records[found->second];
      // The folder shows everything it counts; the table above and its pictures take what they did not have.
      const auto added = without(amendment.totals, again.totals);
      replaceKinds(root.kinds, record.kinds, without(amendment.kinds, again.kinds));
      const MeasureOwned owns{.apparentBytes = added.apparentBytes, .files = added.files};
      replace(root.totals, record.totals, added);
      replaceOwned(root.owned, record.owned, owns);
      addLinked(root.linked, amendment.linked, again.totals);
      record.totals = amendment.totals;
      record.linked = amendment.linked;
      record.kinds = amendment.kinds;
      record.names = amendment.root ? amendment.root->names : MeasureNames{};
      // All the folder counted; the claims then take off what the table counted at another owner.
      record.owned = {.apparentBytes = amendment.totals.apparentBytes, .files = amendment.totals.files};
      record.stamp = amendment.root ? amendment.root->stamp : MeasureStamp{};
      record.flags.notEntered = false;
      record.flags.partial = false;
      record.flags.truncated = amendment.flags.truncated;
      record.flags.unreadable = amendment.flags.unreadable;
      record.flags.otherFilesystem = amendment.flags.otherFilesystem;
      record.flags.otherFilesystemBelow = amendment.flags.otherFilesystemBelow;
      record.flags.foldersOmitted = amendment.hasFolders;
      record.files = amendment.files;
      record.otherFiles = amendment.otherFiles;
      // The folder gives its records, which count as they did in its own table; files the table counted elsewhere are
      // taken off them when the owners are settled.
      const auto extra = amendment.root ? amendments[at].table->records.size() - 1 : 0;
      if (amendment.root
          && record.depth < out->detailDepth
          && record.childCount == 0
          && out->records.size() + spliced + extra <= recordLimit) {
        record.flags.foldersOmitted = amendment.root->flags.foldersOmitted;
        record.otherDirectories = amendment.root->otherDirectories;
        record.folded = amendment.root->folded;
        splices.push_back({.target = found->second, .source = amendments[at].table});
        spliced += extra;
      }
      root.flags.otherFilesystemBelow = root.flags.otherFilesystemBelow || amendment.flags.otherFilesystemBelow;
      never.erase(found);
      out->entries += amendments[at].table ? amendments[at].table->entries : 0;
      changed = true;
    } else if (root.folded) {
      list = list ? list : std::make_shared<FoldedChildren>(*root.folded);
      const auto* shown = list->find(name);
      if (shown == nullptr || (shown->flags & FoldedChildren::kNotEntered) == 0) {
        continue;
      }
      const auto again = links.claim(kNoMeasureRecord, amendments[at]);
      auto& entry = list->entries[static_cast<std::size_t>(shown - list->entries.data())];
      // What the entry counted before, a folder held by the walk with the files it had counted.
      const MeasureTotals was{
          .apparentBytes = entry.apparentBytes, .allocatedBytes = entry.allocatedBytes, .files = entry.ownedFiles
      };
      const MeasureOwned wasOwned{.apparentBytes = entry.ownedBytes, .files = entry.ownedFiles};
      const MeasureTotals piece{
          .apparentBytes = entry.ownedBytes, .allocatedBytes = entry.allocatedBytes, .files = entry.ownedFiles
      };
      const auto added = without(amendment.totals, again.totals);
      replaceKinds(root.kinds, entry.kinds, without(amendment.kinds, again.kinds));
      replace(root.totals, was, added);
      replaceOwned(root.owned, wasOwned, {.apparentBytes = added.apparentBytes, .files = added.files});
      replace(root.otherDirectories.totals, piece, added);
      entry.apparentBytes = amendment.totals.apparentBytes;
      entry.allocatedBytes = amendment.totals.allocatedBytes;
      entry.ownedBytes = added.apparentBytes;
      entry.ownedFiles = added.files;
      entry.singleBytes = minus(amendment.totals.apparentBytes, amendment.linked.apparentBytes);
      entry.singleFiles = minus(amendment.totals.files, amendment.linked.files);
      addLinked(root.linked, amendment.linked, again.totals);
      entry.files = amendment.totals.files;
      entry.kinds = amendment.kinds;
      entry.modifiedSeconds = amendment.root ? amendment.root->stamp.modifiedSeconds : 0;
      entry.modifiedNanoseconds =
          amendment.root ? static_cast<std::uint32_t>(amendment.root->stamp.modifiedNanoseconds) : 0;
      MeasureFlags flags;
      flags.truncated = amendment.flags.truncated;
      flags.unreadable = amendment.flags.unreadable;
      flags.otherFilesystem = amendment.flags.otherFilesystem;
      flags.otherFilesystemBelow = amendment.flags.otherFilesystemBelow;
      entry.flags = foldedFlagsOf(flags);
      root.flags.otherFilesystemBelow = root.flags.otherFilesystemBelow || amendment.flags.otherFilesystemBelow;
      out->entries += amendments[at].table ? amendments[at].table->entries : 0;
      changed = true;
    }
  }
  if (!changed) {
    return nullptr;
  }
  // The records of the folders amended take their place in the numbering; the root stays record 0.
  SpliceMap map;
  if (!splices.empty()) {
    map = spliceRecords(*out, splices);
  }
  auto& top = out->records[0];
  if (list) {
    top.folded = std::move(list);
  }
  // The files counted stay, with their records: the table may be the amendment of a folder in a table that counted some
  // of them already.
  if (auto settled = links.settle(*out, map)) {
    out->hardLinks = std::move(settled);
  }
  // The root is a lower bound while any child, kept or folded, still is; a folder on another filesystem is not counted
  // by design and cuts nothing.
  bool cut = top.flags.unreadable || top.flags.entriesCut;
  for (auto c = top.firstChild; c < top.firstChild + top.childCount && !cut; ++c) {
    cut = out->records[c].flags.truncated && !out->records[c].flags.otherFilesystem;
  }
  if (top.folded) {
    cut = cut || std::ranges::any_of(top.folded->entries, [](const FoldedChildren::Entry& entry) {
            return FoldedChildren::cut(entry.flags);
          });
  }
  // Folders past the walk's cap of named folded folders have no entry to amend: while the walk was cut, they stay a
  // lower bound however many named ones are measured.
  cut = cut || (top.folded && top.folded->capped && table.records[0].flags.truncated);
  top.flags.truncated = cut;
  return out;
}
