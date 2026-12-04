#pragma once

#include "fs/subtree_measure.h"

#include <algorithm>
#include <cstdint>
#include <limits>

// The sums a subtree walk makes of sizes and counts: saturating, so no total wraps around.
namespace luciole::measure_totals {
  inline std::uint64_t add(std::uint64_t a, std::uint64_t b) {
    return a > std::numeric_limits<std::uint64_t>::max() - b ? std::numeric_limits<std::uint64_t>::max() : a + b;
  }

  // `a` less `b`, stopping at zero.
  inline std::uint64_t minus(std::uint64_t a, std::uint64_t b) { return b > a ? 0 : a - b; }

  inline std::uint64_t blockBytes(std::uint64_t blocks) {
    constexpr std::uint64_t kBlock = 512;
    return blocks > std::numeric_limits<std::uint64_t>::max() / kBlock ? std::numeric_limits<std::uint64_t>::max()
                                                                       : blocks * kBlock;
  }

  // Adds what lies below; direct items stay with their own directory.
  inline void addBelow(luciole::MeasureTotals& into, const luciole::MeasureTotals& from) {
    into.apparentBytes = add(into.apparentBytes, from.apparentBytes);
    into.allocatedBytes = add(into.allocatedBytes, from.allocatedBytes);
    into.files = add(into.files, from.files);
    into.newest = std::max(into.newest, from.newest);
  }

  // Adds the kinds below a folder to those of the folder above.
  inline void addKinds(luciole::MeasureKinds& into, const luciole::MeasureKinds& from) {
    into.folders = add(into.folders, from.folders);
    into.links = add(into.links, from.links);
    into.special = add(into.special, from.special);
    into.unreadable = add(into.unreadable, from.unreadable);
  }

  // What a file adds to the totals of the folders above it.
  inline luciole::MeasureTotals totalsOf(const luciole::MeasureFile& file) {
    return {
        .apparentBytes = file.apparentBytes,
        .allocatedBytes = file.allocatedBytes,
        .files = file.repeatedLink ? 0U : 1U,
        .newest = file.modified
    };
  }

  // More bytes first, then by name.
  inline bool larger(const luciole::MeasureFile& a, const luciole::MeasureFile& b) {
    return a.apparentBytes != b.apparentBytes ? a.apparentBytes > b.apparentBytes : a.name < b.name;
  }
} // namespace luciole::measure_totals
