#include "fs/measure_amend_links.h"

#include "fs/measure_totals.h"

#include <algorithm>
#include <tuple>
#include <unordered_map>

namespace {
  using luciole::HardLinkEntry;
  using luciole::MeasureFile;
  using luciole::MeasureRecord;
  using luciole::measure_totals::minus;

  bool larger(const MeasureFile& a, const MeasureFile& b) {
    return a.apparentBytes != b.apparentBytes ? a.apparentBytes > b.apparentBytes : a.name < b.name;
  }

  // The file lists of records that stop showing a file as owned, each copied once.
  class Takes {
  public:
    explicit Takes(luciole::MeasureTable& table) : m_table(table) {}

    // Takes the file off `at` and every record above it but the root: they own it no more. The owning name's own entry
    // follows when it is in the folder of `at` or in one folded into its remainder, and `exact` says `at` is that
    // record.
    void take(std::uint32_t at, bool exact, const HardLinkEntry& file) {
      auto& records = m_table.records;
      // The parents have lower numbers, so the climb ends at the root.
      for (auto record = at; record != 0 && record != luciole::kNoMeasureRecord; record = records[record].parent) {
        records[record].owned.apparentBytes = minus(records[record].owned.apparentBytes, file.apparentBytes);
        records[record].owned.files = minus(records[record].owned.files, 1);
      }
      if (!exact) {
        return;
      }
      auto& record = records[at];
      if (file.folded) {
        record.otherDirectories.totals.apparentBytes =
            minus(record.otherDirectories.totals.apparentBytes, file.apparentBytes);
        record.otherDirectories.totals.files = minus(record.otherDirectories.totals.files, 1);
      } else if (file.direct && !markName(at, file)) {
        record.otherFiles.totals.apparentBytes = minus(record.otherFiles.totals.apparentBytes, file.apparentBytes);
        record.otherFiles.totals.allocatedBytes = minus(record.otherFiles.totals.allocatedBytes, file.allocatedBytes);
        record.otherFiles.totals.files = minus(record.otherFiles.totals.files, 1);
      }
    }

    // Puts the changed lists, sorted, into their records.
    void finish() {
      for (auto& [record, list] : m_lists) {
        std::ranges::sort(*list, larger);
        m_table.records[record].files = std::move(list);
      }
    }

  private:
    // Makes the owning name of `file` in the list of `at` one that does not own it; false when the list does not hold
    // it.
    bool markName(std::uint32_t at, const HardLinkEntry& file) {
      auto& list = m_lists[at];
      if (!list && m_table.records[at].files) {
        list = std::make_shared<std::vector<MeasureFile>>(*m_table.records[at].files);
      }
      if (!list) {
        return false;
      }
      const auto name = std::ranges::find_if(*list, [&](const MeasureFile& entry) {
        return entry.inode == file.inode && !entry.repeatedLink;
      });
      if (name == list->end()) {
        return false;
      }
      name->apparentBytes = 0;
      name->allocatedBytes = 0;
      name->repeatedLink = true;
      return true;
    }

    luciole::MeasureTable& m_table;
    std::unordered_map<std::uint32_t, std::shared_ptr<std::vector<MeasureFile>>> m_lists;
  };

  // How an owner ranks: a name in a folder only the root's list names last, then by record number, then a name in the
  // record's own folder first.
  using Rank = std::tuple<int, std::uint32_t, bool>;
} // namespace

luciole::CountedAgain luciole::AmendLinks::claim(std::uint32_t target, const MeasureAmendment& amendment) {
  CountedAgain again;
  if (!amendment.table || !amendment.table->hardLinks) {
    return again;
  }
  const auto source = static_cast<std::uint32_t>(m_sources.size());
  m_sources.push_back(amendment.table);
  const auto before =
      m_table.hardLinks ? std::span<const HardLinkEntry>(m_table.hardLinks->entries) : std::span<const HardLinkEntry>();
  for (const auto& entry : amendment.table->hardLinks->entries) {
    m_claims.push_back({.target = target, .source = source, .entry = entry});
    const auto known = std::ranges::lower_bound(before, entry.inode, {}, &HardLinkEntry::inode);
    if ((known != before.end() && known->inode == entry.inode) || !m_counted.insert(entry.inode).second) {
      auto& totals = again.totals;
      totals.apparentBytes = measure_totals::add(totals.apparentBytes, entry.apparentBytes);
      totals.allocatedBytes = measure_totals::add(totals.allocatedBytes, entry.allocatedBytes);
      totals.files = measure_totals::add(totals.files, 1);
      again.kinds.links = measure_totals::add(again.kinds.links, entry.kind == LinkKind::Symlink ? 1 : 0);
      again.kinds.special = measure_totals::add(again.kinds.special, entry.kind == LinkKind::Special ? 1 : 0);
    }
  }
  return again;
}

std::shared_ptr<const luciole::HardLinks> luciole::AmendLinks::settle(MeasureTable& table, const SpliceMap& map) {
  if (!m_table.hardLinks && m_claims.empty()) {
    return nullptr;
  }
  const auto before =
      m_table.hardLinks ? std::span<const HardLinkEntry>(m_table.hardLinks->entries) : std::span<const HardLinkEntry>();
  std::ranges::stable_sort(m_claims, {}, [](const Claim& claim) { return claim.entry.inode; });
  Takes takes(table);
  std::vector<HardLinkEntry> kept;
  kept.reserve(before.size() + m_claims.size());
  std::vector<bool> lost(before.size(), false);
  const auto placeOf = [&](const Claim& claim) {
    return claim.target == kNoMeasureRecord ? SpliceMap::Place{.record = 0, .exact = false}
                                            : map.placeOf(claim.target, *m_sources[claim.source], claim.entry.record);
  };
  const auto rankOf = [&](const Claim& claim) {
    return Rank{claim.target == kNoMeasureRecord ? 1 : 0, placeOf(claim).record, !claim.entry.direct};
  };
  // Each pass takes the claims on one file and moves past them, so the passes are bounded by the claims.
  for (std::size_t first = 0; first < m_claims.size();) {
    std::size_t last = first + 1;
    while (last < m_claims.size() && m_claims[last].entry.inode == m_claims[first].entry.inode) {
      ++last;
    }
    const auto inode = m_claims[first].entry.inode;
    std::size_t best = first;
    for (auto at = first + 1; at < last; ++at) {
      best = rankOf(m_claims[at]) < rankOf(m_claims[best]) ? at : best;
    }
    const auto known = std::ranges::lower_bound(before, inode, {}, &HardLinkEntry::inode);
    bool owned = true; // the best claim owns the file
    if (known != before.end() && known->inode == inode) {
      const auto index = static_cast<std::size_t>(known - before.begin());
      const Rank earlier{0, map.numberOf(known->record), !known->direct};
      // A walk's owner, or an earlier call's, stays unless a lower record has a name; one in a folded folder stays.
      owned = !known->folded && rankOf(m_claims[best]) < earlier && m_claims[best].target != kNoMeasureRecord;
      if (owned) {
        takes.take(map.numberOf(known->record), true, *known);
        lost[index] = true;
      }
    }
    for (auto at = first; at < last; ++at) {
      const auto& claim = m_claims[at];
      const auto place = placeOf(claim);
      if (owned && at == best) {
        kept.push_back(
            {.inode = inode,
             .apparentBytes = claim.entry.apparentBytes,
             .allocatedBytes = claim.entry.allocatedBytes,
             .record = place.record,
             .direct = claim.entry.direct && place.exact,
             .folded = claim.target == kNoMeasureRecord || (claim.entry.folded && place.exact),
             .kind = claim.entry.kind}
        );
      } else if (claim.target != kNoMeasureRecord) {
        takes.take(place.record, place.exact, claim.entry);
      }
    }
    first = last;
  }
  takes.finish();
  for (std::size_t i = 0; i < before.size(); ++i) {
    if (!lost[i]) {
      kept.push_back(before[i]);
      kept.back().record = map.numberOf(before[i].record);
    }
  }
  std::ranges::sort(kept, {}, &HardLinkEntry::inode);
  return std::make_shared<const HardLinks>(HardLinks{.entries = std::move(kept)});
}
