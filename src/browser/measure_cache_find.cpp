#include "browser/measure_cache_find.h"

#include <algorithm>

std::uint32_t
luciole::measure_cache::descend(const MeasureTable& table, std::uint32_t record, const std::deque<std::string>& names) {
  for (const auto& name : names) {
    const auto& parent = table.records[record];
    record = kNoMeasureRecord;
    for (std::uint32_t i = 0; i < parent.childCount; ++i) {
      if (table.records[parent.firstChild + i].name == name) {
        record = parent.firstChild + i;
        break;
      }
    }
    if (record == kNoMeasureRecord) {
      break;
    }
  }
  return record;
}

std::size_t luciole::measure_cache::cost(const MeasureTable* table) {
  if (table == nullptr) {
    return 1;
  }
  std::size_t listBytes = 0;
  for (const auto& record : table->records) {
    listBytes += record.folded ? record.folded->heapBytes() : 0;
  }
  if (table->hardLinks) {
    listBytes += table->hardLinks->entries.capacity() * sizeof(HardLinkEntry);
  }
  constexpr auto kRecordBytes = sizeof(MeasureRecord);
  return std::max<std::size_t>(1, table->records.size()) + ((listBytes + kRecordBytes - 1) / kRecordBytes);
}
