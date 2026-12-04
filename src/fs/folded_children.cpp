#include "fs/folded_children.h"

#include "fs/measure_totals.h"
#include "fs/subtree_measure_walk.h"

#include <algorithm>

std::shared_ptr<const luciole::FoldedChildren> luciole::FoldedChildren::make(std::vector<Source> sources, bool capped) {
  std::ranges::sort(sources, {}, &Source::name);
  auto list = std::make_shared<FoldedChildren>();
  list->capped = capped;
  list->entries.reserve(sources.size());
  for (const auto& source : sources) {
    list->names += source.name;
    list->entries.push_back(
        {.apparentBytes = source.apparentBytes,
         .allocatedBytes = source.allocatedBytes,
         .ownedBytes = source.ownedBytes,
         .ownedFiles = source.ownedFiles,
         .singleBytes = source.singleBytes,
         .singleFiles = source.singleFiles,
         .files = source.files,
         .kinds = source.kinds,
         .modifiedSeconds = source.modifiedSeconds,
         .nameEnd = static_cast<std::uint32_t>(list->names.size()),
         .modifiedNanoseconds = source.modifiedNanoseconds,
         .flags = source.flags}
    );
  }
  list->names.shrink_to_fit();
  return list;
}

std::uint8_t luciole::foldedFlagsOf(const MeasureFlags& flags) {
  using F = FoldedChildren;
  return static_cast<std::uint8_t>(
      (flags.truncated ? F::kTruncated : 0)
      | (flags.notEntered ? F::kNotEntered : 0)
      | (flags.unreadable ? F::kUnreadable : 0)
      | (flags.otherFilesystem ? F::kOtherFilesystem : 0)
      | (flags.otherFilesystemBelow ? F::kOtherFilesystemBelow : 0)
      | (flags.partial ? F::kPartial : 0)
  );
}

std::shared_ptr<const luciole::FoldedChildren> luciole::foldedChildren(
    const std::vector<MeasureRecord>& records, const std::vector<std::uint32_t>& indexes, bool capped
) {
  using F = FoldedChildren;
  std::vector<F::Source> sources;
  sources.reserve(indexes.size());
  for (const auto index : indexes) {
    const auto& record = records[index];
    sources.push_back(
        {.name = record.name,
         .apparentBytes = record.totals.apparentBytes,
         .allocatedBytes = record.totals.allocatedBytes,
         .ownedBytes = record.owned.apparentBytes,
         .ownedFiles = record.owned.files,
         .singleBytes = measure_totals::minus(record.totals.apparentBytes, record.linked.apparentBytes),
         .singleFiles = measure_totals::minus(record.totals.files, record.linked.files),
         .files = record.totals.files,
         .kinds = record.kinds,
         .modifiedSeconds = record.stamp.modifiedSeconds,
         .modifiedNanoseconds = static_cast<std::uint32_t>(record.stamp.modifiedNanoseconds),
         .flags = foldedFlagsOf(record.flags)}
    );
  }
  return F::make(std::move(sources), capped);
}
