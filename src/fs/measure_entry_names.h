#pragma once

#include "fs/folder_item_count.h"

#include <cstdint>
#include <limits>
#include <optional>

namespace luciole {
  // Of the names directly in a folder, how many its listing hides, how many are editor backups, and how many are both,
  // so the folder's `items` can be given under any rule of FolderItemRules. A counter stops at its largest value.
  struct MeasureNames {
    std::uint32_t hidden = 0;
    std::uint32_t backups = 0;
    std::uint32_t hiddenBackups = 0;
    bool operator==(const MeasureNames&) const = default;
  };

  inline constexpr std::uint32_t kMeasureNamesFull = std::numeric_limits<std::uint32_t>::max();

  // Sums and differences of counters; a full counter stays full, and a difference stops at 0.
  inline MeasureNames sumNames(const MeasureNames& a, const MeasureNames& b) {
    const auto sum = [](std::uint32_t x, std::uint32_t y) {
      return x > kMeasureNamesFull - y ? kMeasureNamesFull : x + y;
    };
    return {
        .hidden = sum(a.hidden, b.hidden),
        .backups = sum(a.backups, b.backups),
        .hiddenBackups = sum(a.hiddenBackups, b.hiddenBackups)
    };
  }

  inline MeasureNames lessNames(const MeasureNames& a, const MeasureNames& b) {
    const auto less = [](std::uint32_t x, std::uint32_t y) { return x == kMeasureNamesFull ? x : (x > y ? x - y : 0); };
    return {
        .hidden = less(a.hidden, b.hidden),
        .backups = less(a.backups, b.backups),
        .hiddenBackups = less(a.hiddenBackups, b.hiddenBackups)
    };
  }

  // The names a folder's listing shows under `rules`, from all its direct names `items`; the number
  // countFolderItems() gives for the folder. Nothing when a counter is full or the counters do not fit `items`.
  inline std::optional<std::uint64_t>
  directItems(std::uint64_t items, const MeasureNames& names, const FolderItemRules& rules) {
    if (names.hidden == kMeasureNamesFull
        || names.backups == kMeasureNamesFull
        || names.hiddenBackups > names.hidden
        || names.hiddenBackups > names.backups) {
      return std::nullopt;
    }
    std::uint64_t dropped = 0;
    dropped += rules.hidden ? 0 : names.hidden;
    dropped += rules.backups ? 0 : names.backups;
    dropped -= rules.hidden || rules.backups ? 0 : names.hiddenBackups; // dropped twice above
    return dropped > items ? std::nullopt : std::optional<std::uint64_t>(items - dropped);
  }
} // namespace luciole
