#pragma once

#include "fs/location.h"
#include "fs/subtree_measure.h"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>

// How the measure cache finds a folder's record among its tables and what a table costs against its budget.
namespace luciole::measure_cache {
  inline constexpr std::size_t kSearchLevels = 8;

  // The record reached from `record` by following child names; kNoMeasureRecord when one is missing.
  std::uint32_t descend(const MeasureTable& table, std::uint32_t record, const std::deque<std::string>& names);

  struct Located {
    std::string uri;
    std::uint32_t record = kNoMeasureRecord;
  };

  // The nearest of the folder and up to kSearchLevels ancestors whose table records the folder: that table's key and
  // the folder's record in it; `ownTable` false leaves the folder's own table out. `tableOf(uri)` gives the table kept
  // under a key, or null.
  std::optional<Located> locate(const Location& folder, const auto& tableOf, bool ownTable = true) {
    std::deque<std::string> names;
    std::optional<Location> level = folder;
    for (std::size_t up = 0; level && up <= kSearchLevels; ++up) {
      if (const MeasureTable* table = up > 0 || ownTable ? tableOf(level->uri()) : nullptr) {
        const auto record = table->records.empty() ? kNoMeasureRecord : descend(*table, 0, names);
        if (record != kNoMeasureRecord) {
          return Located{.uri = level->uri(), .record = record};
        }
      }
      const auto name = level->basename();
      if (!name) {
        break;
      }
      names.push_front(*name);
      level = level->parent();
    }
    return std::nullopt;
  }

  // What a table costs against the record budget: a table without records, or none, counts as one, and the compact
  // lists of folded children and the hard-linked files count at their size in records.
  std::size_t cost(const MeasureTable* table);
} // namespace luciole::measure_cache
