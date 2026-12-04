#pragma once

#include <cstdint>
#include <vector>

namespace luciole {
  // What a name of a file with several names is; every name of one file is the same.
  enum class LinkKind : std::uint8_t { Regular, Symlink, Special };

  // A hard-linked file a walk counted, at its owning name.
  struct HardLinkEntry {
    std::uint64_t inode = 0;
    std::uint64_t apparentBytes = 0;
    std::uint64_t allocatedBytes = 0;
    // The record of the table the set belongs to that holds the owning name: the record of its folder, or the nearest
    // one above it when the folder has no record, a folder below the detail depth or one folded away.
    std::uint32_t record = 0;
    bool direct = false; // the owning name is in the folder of `record` itself
    bool folded = false; // the owning name is in a folder folded into the remainder of `record`
    LinkKind kind = LinkKind::Regular;
  };
  static_assert(sizeof(HardLinkEntry) == 32);

  // The counted hard-linked files of a finished walk, sorted by inode.
  struct HardLinks {
    std::vector<HardLinkEntry> entries;
  };
} // namespace luciole
