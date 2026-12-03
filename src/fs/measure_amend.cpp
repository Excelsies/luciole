#include "fs/measure_amend.h"

#include "fs/measure_splice.h"
#include "fs/measure_totals.h"

#include <algorithm>
#include <numeric>
#include <optional>
#include <unordered_map>
#include <unordered_set>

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
} // namespace

namespace {
  // What the walk of a folder alone counted, from the root of its table.
  struct Own {
    MeasureTotals totals;
    luciole::MeasureLinked linked; // the part of `totals` that is files with several names
    luciole::MeasureFlags flags;   // truncated, unreadable, otherFilesystem and otherFilesystemBelow as that walk ended
    std::shared_ptr<const std::vector<luciole::MeasureFile>> files;
    luciole::MeasureRemainder otherFiles;
    bool hasFolders = false;                             // folders lie inside
    std::shared_ptr<const luciole::HardLinks> hardLinks; // the files it counted that have more than one name
    const luciole::MeasureRecord* root = nullptr;        // null when the folder could not be measured
  };

  Own ownOf(const MeasureAmendment& amendment) {
    Own own;
    const auto& table = amendment.table;
    if (!table || table->error || table->records.empty()) {
      own.flags.truncated = true;
      own.flags.unreadable = true;
      return own;
    }
    const auto& root = table->records[0];
    own.totals = root.totals;
    own.linked = root.linked;
    own.flags.truncated = root.flags.truncated;
    own.flags.unreadable = root.flags.unreadable;
    own.flags.otherFilesystem = root.flags.otherFilesystem;
    own.flags.otherFilesystemBelow = root.flags.otherFilesystemBelow;
    own.files = root.files;
    own.otherFiles = root.otherFiles;
    own.hardLinks = table->hardLinks;
    own.hasFolders = root.childCount > 0 || root.otherDirectories.count > 0;
    own.root = &root;
    return own;
  }
} // namespace

namespace {
  bool larger(const luciole::MeasureFile& a, const luciole::MeasureFile& b) {
    return a.apparentBytes != b.apparentBytes ? a.apparentBytes > b.apparentBytes : a.name < b.name;
  }

  // The files counted for the root so far: the inodes seen, and the entries kept.
  struct Counted {
    explicit Counted(const luciole::MeasureTable& table) {
      if (table.hardLinks) {
        kept = table.hardLinks->entries;
      }
      for (const auto& entry : kept) {
        seen.insert(entry.inode);
      }
    }
    std::unordered_set<std::uint64_t> seen;
    std::vector<luciole::HardLinkEntry> kept;
  };

  // Adds to `counted` the files of the amendment it does not have, and returns the ones it has already, which the
  // folder shows and the table above must not count twice. The folder's own list keeps those names with no bytes,
  // as a name that does not own its file shows in one walk.
  MeasureTotals leaveOutCounted(Own& amendment, std::optional<Counted>& made, const luciole::MeasureTable& table) {
    MeasureTotals again;
    if (!amendment.hardLinks || amendment.hardLinks->entries.empty()) {
      return again; // most batches name no linked file: the set is built when one does
    }
    auto& counted = made ? *made : made.emplace(table);
    std::shared_ptr<std::vector<luciole::MeasureFile>> files;
    for (auto entry : amendment.hardLinks->entries) {
      if (!counted.seen.contains(entry.inode)) {
        counted.seen.insert(entry.inode);
        entry.direct = false;
        counted.kept.push_back(entry);
        continue;
      }
      again.apparentBytes = plus(again.apparentBytes, entry.apparentBytes);
      again.allocatedBytes = plus(again.allocatedBytes, entry.allocatedBytes);
      again.files = plus(again.files, 1);
      if (!entry.direct) {
        continue;
      }
      if (!files && amendment.files) {
        files = std::make_shared<std::vector<luciole::MeasureFile>>(*amendment.files);
      }
      const auto listed = files ? std::ranges::find(*files, entry.inode, &luciole::MeasureFile::inode)
                                : std::vector<luciole::MeasureFile>::iterator{};
      if (files && listed != files->end()) {
        listed->apparentBytes = 0;
        listed->allocatedBytes = 0;
        listed->repeatedLink = true;
      } else {
        auto& rest = amendment.otherFiles.totals;
        rest.apparentBytes = minus(rest.apparentBytes, entry.apparentBytes);
        rest.allocatedBytes = minus(rest.allocatedBytes, entry.allocatedBytes);
        rest.files = minus(rest.files, 1);
      }
    }
    if (files) {
      std::ranges::sort(*files, larger);
      amendment.files = std::move(files);
    }
    return again;
  }

  // The order the amendments apply in, whatever order they arrive: the never-entered records by record number, then
  // the folded folders by name, so a shared file always goes to the same owner. Names that match nothing come last
  // and are ignored.
  std::vector<std::size_t> applyOrder(
      std::span<const MeasureAmendment> amendments, const std::unordered_map<std::string_view, std::uint32_t>& never
  ) {
    std::vector<std::size_t> order(amendments.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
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

std::shared_ptr<const luciole::MeasureTable>
luciole::amendedTable(const MeasureTable& table, std::span<const MeasureAmendment> amendments) {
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
  bool changed = false;
  std::optional<Counted> counted;
  for (const auto at : applyOrder(amendments, never)) {
    const auto& name = amendments[at].name;
    auto amendment = ownOf(amendments[at]);
    if (const auto found = never.find(name); found != never.end()) {
      const auto again = leaveOutCounted(amendment, counted, table);
      auto& record = out->records[found->second];
      // The folder shows everything it counts; the table above and its pictures take what they did not have.
      const auto added = without(amendment.totals, again);
      const MeasureOwned owns{.apparentBytes = added.apparentBytes, .files = added.files};
      replace(root.totals, record.totals, added);
      replaceOwned(root.owned, record.owned, owns);
      addLinked(root.linked, amendment.linked, again);
      record.totals = amendment.totals;
      record.linked = amendment.linked;
      record.owned = owns;
      record.stamp = amendment.root ? amendment.root->stamp : DirectoryStamp{};
      record.flags.notEntered = false;
      record.flags.partial = false;
      record.flags.truncated = amendment.flags.truncated;
      record.flags.unreadable = amendment.flags.unreadable;
      record.flags.otherFilesystem = amendment.flags.otherFilesystem;
      record.flags.otherFilesystemBelow = amendment.flags.otherFilesystemBelow;
      record.flags.foldersOmitted = amendment.hasFolders;
      record.files = amendment.files;
      record.otherFiles = amendment.otherFiles;
      // A folder that counted nothing the table had counted gives its records, which then count as they did there.
      if (amendment.root && again.files == 0 && record.depth < out->detailDepth && record.childCount == 0) {
        record.flags.foldersOmitted = amendment.root->flags.foldersOmitted;
        record.otherDirectories = amendment.root->otherDirectories;
        record.folded = amendment.root->folded;
        splices.push_back({.target = found->second, .source = amendments[at].table});
      }
      root.flags.otherFilesystemBelow = root.flags.otherFilesystemBelow || amendment.flags.otherFilesystemBelow;
      never.erase(found);
      changed = true;
    } else if (root.folded) {
      list = list ? list : std::make_shared<FoldedChildren>(*root.folded);
      const auto* shown = list->find(name);
      if (shown == nullptr || (shown->flags & FoldedChildren::kNotEntered) == 0) {
        continue;
      }
      const auto again = leaveOutCounted(amendment, counted, table);
      auto& entry = list->entries[static_cast<std::size_t>(shown - list->entries.data())];
      // What the entry counted before, a folder held by the walk with the files it had counted.
      const MeasureTotals was{
          .apparentBytes = entry.apparentBytes, .allocatedBytes = entry.allocatedBytes, .files = entry.ownedFiles
      };
      const MeasureOwned wasOwned{.apparentBytes = entry.ownedBytes, .files = entry.ownedFiles};
      const MeasureTotals piece{
          .apparentBytes = entry.ownedBytes, .allocatedBytes = entry.allocatedBytes, .files = entry.ownedFiles
      };
      const auto added = without(amendment.totals, again);
      replace(root.totals, was, added);
      replaceOwned(root.owned, wasOwned, {.apparentBytes = added.apparentBytes, .files = added.files});
      replace(root.otherDirectories.totals, piece, added);
      entry.apparentBytes = amendment.totals.apparentBytes;
      entry.allocatedBytes = amendment.totals.allocatedBytes;
      entry.ownedBytes = added.apparentBytes;
      entry.ownedFiles = added.files;
      entry.singleBytes = minus(amendment.totals.apparentBytes, amendment.linked.apparentBytes);
      entry.singleFiles = minus(amendment.totals.files, amendment.linked.files);
      addLinked(root.linked, amendment.linked, again);
      MeasureFlags flags;
      flags.truncated = amendment.flags.truncated;
      flags.unreadable = amendment.flags.unreadable;
      flags.otherFilesystem = amendment.flags.otherFilesystem;
      flags.otherFilesystemBelow = amendment.flags.otherFilesystemBelow;
      entry.flags = foldedFlagsOf(flags);
      root.flags.otherFilesystemBelow = root.flags.otherFilesystemBelow || amendment.flags.otherFilesystemBelow;
      changed = true;
    }
  }
  if (!changed) {
    return nullptr;
  }
  // The records of the folders amended take their place in the numbering; the root stays record 0.
  if (!splices.empty()) {
    spliceRecords(*out, splices);
  }
  auto& top = out->records[0];
  if (list) {
    top.folded = std::move(list);
  }
  // The files counted stay: the table may be the amendment of a folder in a table that counted some of them already.
  if (counted) {
    std::ranges::sort(counted->kept, {}, &HardLinkEntry::inode);
    out->hardLinks = std::make_shared<const HardLinks>(HardLinks{.entries = std::move(counted->kept)});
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
  top.flags.truncated = cut;
  return out;
}
