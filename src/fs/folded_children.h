#pragma once

#include "fs/measure_kinds.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace luciole {
  // The name and size of every child folder a record folded into its remainder, as the Size column needs them: found by
  // name, with no records below. Names are one string, entries sorted by name, so a child costs 112 bytes and its name.
  struct FoldedChildren {
    static constexpr std::uint8_t kTruncated = 1;  // entered and cut, or never entered: the size is a lower bound
    static constexpr std::uint8_t kNotEntered = 2; // listed, and the walk ended first
    static constexpr std::uint8_t kUnreadable = 4;
    static constexpr std::uint8_t kOtherFilesystem = 8;       // not entered, another filesystem
    static constexpr std::uint8_t kOtherFilesystemBelow = 16; // another filesystem lies inside; not a cut
    static constexpr std::uint8_t kPartial =
        32; // in a table handed out while the walk runs: not finished, or a hard link pending
    // Whether a child with these flags was entered and not counted whole: the folder holding it is a lower bound. A
    // child on another filesystem is never entered by design and cuts nothing.
    static constexpr bool cut(std::uint8_t flags) {
      return (flags & kOtherFilesystem) == 0 && (flags & (kTruncated | kUnreadable)) != 0;
    }

    struct Entry {
      std::uint64_t apparentBytes = 0;
      std::uint64_t allocatedBytes = 0;
      // What the folder owns of its bytes and files: a file with several names counts at one owner only, which the
      // remainder of the record holding the list adds up.
      std::uint64_t ownedBytes = 0;
      std::uint64_t ownedFiles = 0;
      // The part of the size that is files with one name, and their number: the size minus what the folder counts of
      // files with several names, which also count in other folders.
      std::uint64_t singleBytes = 0;
      std::uint64_t singleFiles = 0;
      std::uint64_t files = 0; // every file the folder counts
      MeasureKinds kinds{};    // what lies below the folder, as its own record would say
      // The folder's modification time when it was walked; zero when it was never opened.
      std::int64_t modifiedSeconds = 0;
      std::uint32_t nameEnd = 0;             // where its name ends in `names`
      std::uint32_t modifiedNanoseconds = 0; // within the second
      std::uint8_t flags = 0;
      bool operator==(const Entry&) const = default;
    };

    static_assert(sizeof(Entry) == 112);

    std::string names;          // raw name bytes, one after another in the order of `entries`
    std::vector<Entry> entries; // sorted by name
    bool capped = false;        // more children were folded than MeasureOptions::foldedCap: the smallest are missing

    std::string_view nameOf(std::size_t index) const {
      const std::size_t begin = index == 0 ? 0 : entries[index - 1].nameEnd;
      return std::string_view(names).substr(begin, entries[index].nameEnd - begin);
    }
    const Entry* find(std::string_view name) const {
      std::size_t low = 0;
      std::size_t high = entries.size();
      while (low < high) { // halves the range each time
        const std::size_t middle = low + ((high - low) / 2);
        const auto here = nameOf(middle);
        if (here == name) {
          return &entries[middle];
        }
        if (here < name) {
          low = middle + 1;
        } else {
          high = middle;
        }
      }
      return nullptr;
    }
    bool operator==(const FoldedChildren&) const = default;

    // A child to list: its name must outlive the call.
    struct Source {
      std::string_view name;
      std::uint64_t apparentBytes = 0;
      std::uint64_t allocatedBytes = 0;
      std::uint64_t ownedBytes = 0;
      std::uint64_t ownedFiles = 0;
      std::uint64_t singleBytes = 0;
      std::uint64_t singleFiles = 0;
      std::uint64_t files = 0;
      MeasureKinds kinds{};
      std::int64_t modifiedSeconds = 0;
      std::uint32_t modifiedNanoseconds = 0;
      std::uint8_t flags = 0;
    };
    // The list of `sources` in any order, sorted by name; null for none.
    static std::shared_ptr<const FoldedChildren> make(std::vector<Source> sources, bool capped);

    // What the list holds on the heap.
    std::size_t heapBytes() const { return (entries.capacity() * sizeof(Entry)) + names.capacity(); }
  };
} // namespace luciole
