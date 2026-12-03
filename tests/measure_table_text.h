#pragma once

#include "fs/measure_amend.h"
#include "fs/subtree_measure_walk.h"

#include <algorithm>
#include <cstdint>
#include <format>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

// A MeasureTable as text, one entry per record keyed by its path, so two tables compare without caring how the
// records are numbered.
namespace luciole::test {
  inline std::string measureTotalsText(const MeasureTotals& totals) {
    return std::format(
        "apparent {} allocated {} files {} items {} newest {}", totals.apparentBytes, totals.allocatedBytes,
        totals.files, totals.items, totals.newest
    );
  }

  inline std::string measureFlagsText(const MeasureFlags& flags) {
    return std::format(
        "partial {} unreadable {} otherFs {} fsBelow {} truncated {} notEntered {} omitted {} hidden {}", flags.partial,
        flags.unreadable, flags.otherFilesystem, flags.otherFilesystemBelow, flags.truncated, flags.notEntered,
        flags.foldersOmitted, flags.hidden
    );
  }

  inline std::string measureFilesText(const MeasureRecord& record) {
    if (!record.files) {
      return "files none";
    }
    std::string text = "files";
    for (const auto& file : *record.files) {
      text += std::format(
          " [{} {} {} {} h{} s{} r{} i{}]", file.name, file.apparentBytes, file.allocatedBytes, file.modified,
          file.hidden, file.symlink, file.repeatedLink, file.inode != 0
      );
    }
    return text;
  }

  inline std::string measureFoldedText(const MeasureRecord& record) {
    if (!record.folded) {
      return "folded none";
    }
    std::string text = std::format("folded capped {}", record.folded->capped);
    for (std::size_t i = 0; i < record.folded->entries.size(); ++i) {
      const auto& entry = record.folded->entries[i];
      text += std::format(
          " [{} {} {} {}]", record.folded->nameOf(i), entry.apparentBytes, entry.allocatedBytes, entry.flags
      );
    }
    return text;
  }

  inline std::string measurePathOf(const MeasureTable& table, std::uint32_t index) {
    std::vector<std::string> names;
    for (; index != 0 && index != kNoMeasureRecord; index = table.records[index].parent) {
      names.push_back(table.records[index].name);
    }
    std::ranges::reverse(names);
    std::string path;
    for (const auto& name : names) {
      path += '/' + name;
    }
    return path;
  }

  // Per record: everything it says about its folder. The stamp is included as a pair of numbers.
  inline std::map<std::string, std::string> measureRecordsByPath(const MeasureTable& table) {
    std::map<std::string, std::string> found;
    for (std::uint32_t i = 0; i < table.records.size(); ++i) {
      const auto& record = table.records[i];
      found.emplace(
          measurePathOf(table, i),
          std::format(
              "depth {} children {} | {} | {} | stamp {} {} {} {} | {} | other files {} {} | other dirs {} {} | {}",
              record.depth, record.childCount, measureTotalsText(record.totals), measureFlagsText(record.flags),
              record.stamp.inode, record.stamp.modifiedSeconds, record.stamp.modifiedNanoseconds,
              record.stamp.changedSeconds, measureFilesText(record), record.otherFiles.count,
              measureTotalsText(record.otherFiles.totals), record.otherDirectories.count,
              measureTotalsText(record.otherDirectories.totals), measureFoldedText(record)
          )
      );
    }
    return found;
  }

  // The amendment of the folder `name` that its own table gives.
  inline MeasureAmendment amendment(std::string name, const MeasureTable& table) {
    return {.name = std::move(name), .table = std::make_shared<const MeasureTable>(table)};
  }

  // The amendment of the folder `name` that a table already made gives, without a copy.
  inline MeasureAmendment amendment(std::string name, std::shared_ptr<const MeasureTable> table) {
    return {.name = std::move(name), .table = std::move(table)};
  }

  // `amendment` with the flags of the root of its table changed by `change`.
  inline void changeRootFlags(MeasureAmendment& amendment, const std::function<void(MeasureFlags&)>& change) {
    auto table = std::make_shared<MeasureTable>(*amendment.table);
    change(table->records.at(0).flags);
    amendment.table = std::move(table);
  }

  // What the table says outside its records.
  inline std::string measureTableText(const MeasureTable& table) {
    return std::format(
        "records {} entries {} unreadable {} otherFs {} partial {} truncated {} cancelled {} error {}",
        table.records.size(), table.entries, table.unreadable, table.otherFilesystems, table.partial, table.truncated,
        table.cancelled, table.error.has_value()
    );
  }
} // namespace luciole::test
